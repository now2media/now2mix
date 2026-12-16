#include "ChannelStrip.h"

#include "LAudioFilter.h"
#include "LAudioSource.h"
#include "LCharacter.h"
#include "LColor.h"
#include "LFile.h"
#include "LLive.h"
#include "LMixer.h"
#include "LPlaylist.h"
#include "LReader.h"
#include "LSink.h"
#include "LStreamPlay.h"

#define NOW2SDK_H
#include "LSignal.h"
#undef NOW2SDK_H

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <queue>
#include <thread>

namespace {

struct BgWorkerPool {
  std::mutex mtx;
  std::condition_variable cv;
  std::queue<std::function<void()>> tasks;
  bool stopping = false;
  std::vector<std::thread> workers;

  BgWorkerPool() {
    for (int i = 0; i < 4; ++i) {
      workers.emplace_back([this]() {
        while (true) {
          std::function<void()> job;
          {
            std::unique_lock<std::mutex> lk(mtx);
            cv.wait(lk, [this]() { return stopping || !tasks.empty(); });
            if (stopping && tasks.empty())
              return;
            job = std::move(tasks.front());
            tasks.pop();
          }
          if (job)
            job();
        }
      });
    }
  }

  void shutdown() {
    std::vector<std::thread> toJoin;
    {
      std::lock_guard<std::mutex> lk(mtx);
      if (stopping && workers.empty())
        return;
      stopping = true;
      toJoin.swap(workers);
    }
    cv.notify_all();
    for (auto &w : toJoin) {
      if (w.joinable())
        w.join();
    }
  }

  ~BgWorkerPool() { shutdown(); }
};

BgWorkerPool &bgPool() {
  static BgWorkerPool s_pool;
  return s_pool;
}

void enqueueChannelBackgroundTask(std::function<void()> fn) {
  BgWorkerPool &pool = bgPool();
  {
    std::lock_guard<std::mutex> lk(pool.mtx);
    if (pool.stopping)
      return;
    pool.tasks.push(std::move(fn));
  }
  pool.cv.notify_one();
}

videoFormatProps clampCgVideoFormat(const videoFormatProps &masterVf) {
  videoFormatProps cgVf = masterVf;
  const videoProps vp = getVideoProps(masterVf.setVideoFormat);
  const int w = masterVf.width > 0 ? masterVf.width : vp.width;
  const int h = masterVf.height > 0 ? masterVf.height : vp.height;
  if (w > 1920 || h > 1080) {
    cgVf.setVideoFormat = vF::Custom;
    cgVf.width = 1920;
    cgVf.height = 1080;
    if (cgVf.fps <= 0.0 && vp.fps > 0.0) {
      cgVf.fps = vp.fps;
    }
  }
  return cgVf;
}

} // namespace

void ChannelStrip::shutdownBackgroundWorkerPool() {
  bgPool().shutdown();
}

static bool probeImageSize(const QString &filePath, int &outW, int &outH) {
  outW = 0;
  outH = 0;
  if (filePath.isEmpty())
    return false;

  QSize imgSize;
  {
    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    imgSize = reader.size();
  }
  if (imgSize.isEmpty()) {
    const QImage fallbackImg(filePath);
    imgSize = fallbackImg.size();
  }
  if (imgSize.width() <= 0 || imgSize.height() <= 0)
    return false;

  outW = imgSize.width();
  outH = imgSize.height();
  return true;
}

static videoFormatProps makeImageSignalFormat(const QString &filePath,
                                              const videoFormatProps &masterVf,
                                              int scaleMode) {
  const videoProps vp = getVideoProps(masterVf.setVideoFormat);
  const int cw = vp.width > 0 ? vp.width : 1920;
  const int ch = vp.height > 0 ? vp.height : 1080;

  int outW = cw;
  int outH = ch;
  int imgW = 0;
  int imgH = 0;
  if (scaleMode != 0 && probeImageSize(filePath, imgW, imgH)) {
    if (scaleMode == 3) {
      outW = std::clamp(imgW, 2, 3840);
      outH = std::clamp(imgH, 2, 2160);
    } else {
      const double scale =
          (scaleMode == 2)
              ? std::max(static_cast<double>(cw) / imgW,
                         static_cast<double>(ch) / imgH)
              : std::min(static_cast<double>(cw) / imgW,
                         static_cast<double>(ch) / imgH);
      outW = std::clamp(static_cast<int>(std::lround(imgW * scale)), 2, 3840);
      outH = std::clamp(static_cast<int>(std::lround(imgH * scale)), 2, 2160);
    }
  }

  // Planar YUV420P chroma requires even width and height
  outW = std::max(2, outW & ~1);
  outH = std::max(2, outH & ~1);

  videoFormatProps sigVf{};
  sigVf.setVideoFormat = vF::Custom;
  sigVf.width = outW;
  sigVf.height = outH;
  sigVf.fps = 5.0;
  sigVf.colorSpace = cS::fcc_YUVA420P;
  return sigVf;
}

static QString formatSecondsMmSs(double sec) {
  if (sec < 0.0 || !std::isfinite(sec))
    sec = 0.0;
  const int total = static_cast<int>(std::round(sec));
  const int mins = total / 60;
  const int secs = total % 60;
  return QString("%1:%2")
      .arg(mins, 2, 10, QLatin1Char('0'))
      .arg(secs, 2, 10, QLatin1Char('0'));
}

static bool defaultPairZeroLinkedForSpec(const InputCreationSpec &spec) {
  return spec.type != InputType::Camera || spec.audioChannels > 0;
}

static int normalizeSupportedChannelCount(int rawCh) {
  if (rawCh <= 2)
    return 2;
  if (rawCh <= 4)
    return 4;
  if (rawCh <= 6)
    return 6;
  if (rawCh <= 8)
    return 8;
  return 16;
}

static int detectLFileTotalChannels(LFile *f) {
  if (!f)
    return 0;
  int total = 0;
  const int nTracks = f->getAudioTrackCount();
  for (int t = 0; t < nTracks; ++t) {
    total += std::max(0, f->getAudioChannelCount(t));
  }
  return total > 0 ? normalizeSupportedChannelCount(total) : 0;
}

static int probeFileAudioChannels(const QString &filePath) {
  if (filePath.isEmpty())
    return 0;
  LReader reader;
  if (!reader.open(filePath.toStdString()))
    return 0;
  const int ch = reader.getAudioChannels();
  reader.close();
  return ch > 0 ? normalizeSupportedChannelCount(ch) : 0;
}

static bool fileNeeds8BitConversion(const QString &filePath) {
  if (filePath.isEmpty())
    return false;
  LReader reader;
  if (!reader.open(filePath.toStdString()))
    return false;
  const int depth = reader.getBitDepth();
  const std::string sub = reader.getChromaSubsampling();
  reader.close();
  if (depth > 8)
    return true;
  if (sub == "4:4:4")
    return true;
  return false;
}

static bool isPlaceholderLiveChannelName(const QString &name) {
  return name.isEmpty() ||
         name.startsWith(QStringLiteral("No NDI Source"), Qt::CaseInsensitive) ||
         name.startsWith(QStringLiteral("No VTP Source"), Qt::CaseInsensitive) ||
         name.startsWith(QStringLiteral("No URL"), Qt::CaseInsensitive);
}

static int resolveLiveDeviceIndex(LLive *live, const QString &preferredName,
                                  int fallbackIndex) {
  int devCount = 0;
  live->DeviceGetCount(devCount);
  if (devCount <= 0)
    return -1;
  if (!preferredName.isEmpty()) {
    for (int i = 0; i < devCount; ++i) {
      std::string n, d;
      live->DeviceGetByIndex(i, n, d);
      if (QString::fromStdString(n).compare(preferredName, Qt::CaseInsensitive) ==
          0) {
        return i;
      }
    }
  }
  return std::clamp(fallbackIndex, 0, devCount - 1);
}

static int resolveLiveChannelIndex(LLive *live, int devIdx,
                                   const QString &preferredChannel,
                                   int fallbackIndex, bool isNetworkDiscovery,
                                   bool *outMatched) {
  if (outMatched)
    *outMatched = false;
  int chCount = 0;
  live->DeviceChannelGetCount(devIdx, chCount);
  if (chCount <= 0)
    return -1;

  const QString target = preferredChannel.trimmed();
  const int parenPos = target.indexOf(QStringLiteral(" ("));
  const QString targetPrefix =
      (parenPos > 0) ? target.left(parenPos).trimmed() : QString();

  int firstValidIdx = -1;
  int prefixMatchIdx = -1;
  for (int c = 0; c < chCount; ++c) {
    std::string cn, cd;
    live->DeviceChannelGetByIndex(devIdx, c, cn, cd);
    const QString qcn = QString::fromStdString(cn);
    if (isPlaceholderLiveChannelName(qcn))
      continue;
    if (firstValidIdx < 0)
      firstValidIdx = c;
    if (!target.isEmpty() && !isPlaceholderLiveChannelName(target)) {
      if (qcn.compare(target, Qt::CaseInsensitive) == 0) {
        if (outMatched)
          *outMatched = true;
        return c;
      }
      if (prefixMatchIdx < 0 && !targetPrefix.isEmpty() &&
          qcn.startsWith(targetPrefix + QStringLiteral(" ("),
                         Qt::CaseInsensitive)) {
        prefixMatchIdx = c;
      }
    }
  }

  if (prefixMatchIdx >= 0) {
    if (outMatched)
      *outMatched = true;
    return prefixMatchIdx;
  }

  if (isNetworkDiscovery) {
    if (target.isEmpty() || isPlaceholderLiveChannelName(target)) {
      if (firstValidIdx >= 0) {
        if (outMatched)
          *outMatched = true;
        return firstValidIdx;
      }
    }
    return -1;
  }

  if (outMatched)
    *outMatched = true;
  return std::clamp(fallbackIndex, 0, chCount - 1);
}

static std::string buildEffectiveStreamUrl(const InputCreationSpec &spec) {
  QString url = spec.streamUrl.trimmed();
  if (!url.isEmpty() && !spec.srtStreamId.trimmed().isEmpty() &&
      url.startsWith(QStringLiteral("srt://"), Qt::CaseInsensitive) &&
      !url.contains(QStringLiteral("streamid="), Qt::CaseInsensitive)) {
    url += url.contains(QLatin1Char('?')) ? QLatin1Char('&') : QLatin1Char('?');
    url += QStringLiteral("streamid=") + spec.srtStreamId.trimmed();
  }
  return url.toStdString();
}

aF_Type ChannelStrip::audioFormatForChannels(int chCount) {
  switch (chCount) {
  case 0:
    return aF::Disabled;
  case 4:
    return aF::_16B_48K_4CH;
  case 6:
    return aF::_16B_48K_6CH;
  case 8:
    return aF::_16B_48K_8CH;
  case 16:
    return aF::_16B_48K_16CH;
  default:
    return aF::_16B_48K_2CH;
  }
}

audioFormatProps ChannelStrip::makeAudioFormatProps(aF_Type fmt) {
  audioFormatProps p;
  const audioProps ap = getAudioProps(fmt);
  p.setAudioFormat = fmt;
  p.bitsPerSample = ap.bitsPerSample != 0 ? ap.bitsPerSample : 16;
  p.sampleRate = ap.sampleRate > 0 ? ap.sampleRate : 48000;
  p.channels = ap.channels > 0 ? ap.channels : 2;
  return p;
}

class FirstFrameCueSink final : public LSink {
public:
  explicit FirstFrameCueSink(ChannelStrip *owner) : m_owner(owner) {}
  void detachOwner() {
    std::lock_guard<std::mutex> lk(m_mutex);
    m_owner = nullptr;
  }
  void pushVideoFrame(AVFrame *) override {
    std::lock_guard<std::mutex> lk(m_mutex);
    if (m_owner) {
      m_owner->onFirstCueFrameDelivered();
    }
  }
  void pushAudioFrame(AVFrame *) override {}

private:
  std::mutex m_mutex;
  ChannelStrip *m_owner = nullptr;
};

ChannelStrip::ChannelStrip(const QString &id, const InputCreationSpec &spec,
                           const videoFormatProps &masterVf,
                           const audioFormatProps &masterAf)
    : m_id(id), m_spec(spec), m_masterVf(masterVf), m_masterAf(masterAf),
      m_cueSink(std::make_shared<FirstFrameCueSink>(this)),
      m_audioFilter(std::make_shared<LAudioFilter>()),
      m_audioChannels(std::clamp(spec.audioChannels, 0, 16)),
      m_audioMode(spec.type == InputType::AudioInput ? AudioActiveMode::On
                                                     : AudioActiveMode::Apv) {
  m_chGains.fill(100);
  m_chMutes.fill(false);
  m_pairLinked.fill(false);
  m_pairLinked[0] = defaultPairZeroLinkedForSpec(m_spec);
  const int masterCh = masterAf.channels > 0
                           ? masterAf.channels
                           : getAudioProps(masterAf.setAudioFormat).channels;
  resetDefaultAudioRoutes(masterCh > 0 ? masterCh : 2);
  initializeSource();
}

ChannelStrip::~ChannelStrip() {
  clearColorReference();
  std::unique_ptr<LColor> detachedColor;
  if (m_color) {
    m_color->setSource(nullptr);
    detachedColor = std::move(m_color);
  }
  std::shared_ptr<LAudioFilter> detachedAudioFilter;
  if (m_audioFilter) {
    m_audioFilter->setSource(nullptr);
    detachedAudioFilter = std::move(m_audioFilter);
  }
  m_sceneMixer.reset();
  stopAndDestroySource(std::move(detachedColor), std::move(detachedAudioFilter));
}

void ChannelStrip::changeSource(const InputCreationSpec &newSpec) {
  const QString keepName =
      newSpec.name.trimmed().isEmpty() ? m_spec.name : newSpec.name;
  m_spec = newSpec;
  m_spec.name = keepName;
  if (newSpec.audioChannels > 0 || newSpec.type == InputType::Camera) {
    m_audioChannels = newSpec.audioChannels;
  }
  if (m_spec.type == InputType::AudioInput &&
      m_audioMode == AudioActiveMode::Apv) {
    m_audioMode = AudioActiveMode::On;
  }

  std::unique_ptr<LColor> detachedColor;
  if (m_color) {
    m_color->setSource(nullptr);
    if (!supportsColorAndKey()) {
      clearColorReference();
      detachedColor = std::move(m_color);
      m_colorGradingEnabled = false;
    }
  }
  std::shared_ptr<LAudioFilter> detachedAudioFilter;
  if (m_audioFilter) {
    m_audioFilter->setSource(nullptr);
    detachedAudioFilter = std::move(m_audioFilter);
  }
  m_audioFilter = std::make_shared<LAudioFilter>();
  if (!isScene()) {
    m_sceneMixer.reset();
    m_subLayers.clear();
    m_sceneLayerImagePaths.clear();
  }
  stopAndDestroySource(std::move(detachedColor), std::move(detachedAudioFilter));
  initializeSource();
  setMirrored(m_mirrorHoriz);
  setDeinterlace(m_spec.deinterlace);
}

void ChannelStrip::onFirstCueFrameDelivered() {
  if (m_cueFramesRemaining.load() <= 0)
    return;
  if (m_file && !m_file->isRunning())
    return;
  if (m_playlist) {
    int st = 0;
    double rem = 0.0;
    m_playlist->fileStateGet(st, rem);
    if (st != 1)
      return;
  }
  int prev = m_cueFramesRemaining.load();
  while (prev > 0) {
    if (m_cueFramesRemaining.compare_exchange_weak(prev, prev - 1)) {
      if (prev - 1 == 0) {
        if (m_file) {
          m_file->pause();
          m_file->setProps("audio_gain", "100");
          m_file->resetAudioPeak();
        } else if (m_playlist) {
          m_playlist->pause();
          m_playlist->resetAudioPeak();
        }
        if (m_color) {
          static_cast<LSink *>(m_color.get())->setPaused(true);
        }
      }
      return;
    }
  }
}

void ChannelStrip::refreshPausedPreviewFrame() {
  const auto gate = m_sourceGate;
  std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
  if (!lk.owns_lock())
    return;
  if (m_file) {
    if (!m_file->isRunning()) {
      if (m_color)
        static_cast<LSink *>(m_color.get())->setPaused(true);
      return;
    }
    if (m_file->isPaused()) {
      m_file->setSinksPaused(true);
      if (m_color)
        static_cast<LSink *>(m_color.get())->setPaused(true);
    }
  } else if (m_playlist) {
    if (!isMediaPlaying()) {
      if (isMediaPaused())
        m_playlist->setSinksPaused(true);
      if (m_color)
        static_cast<LSink *>(m_color.get())->setPaused(true);
    }
  }
}

void ChannelStrip::initializeSource() {
  m_cueFramesRemaining.store(0);
  *m_liveNeedsDiscoveryBind = false;
  const auto gate = m_sourceGate;
  const auto alive = m_sourceAlive;
  const auto liveNeedsBind = m_liveNeedsDiscoveryBind;
  const audioFormatProps srcAudio =
      (m_audioChannels <= 0)
          ? audioFormatProps{aF::Disabled, 0, 0, 0}
          : makeAudioFormatProps(audioFormatForChannels(m_audioChannels));

  switch (m_spec.type) {
  case InputType::Video: {
    m_file = new LFile();
    m_file->setAudioFormat(srcAudio);
    m_file->setProps("loop", m_spec.loop ? "true" : "false");
    m_file->setProps("last_frame", "true");
    m_file->setProps("deinterlace", m_spec.deinterlace);
    m_file->setProps("hflip", m_mirrorHoriz);
    if (m_spec.audioTrackIndex > 0) {
      m_file->setProps("audio_track", std::to_string(m_spec.audioTrackIndex));
    }
    if (m_cueSink) {
      m_file->addSink(m_cueSink.get());
    }
    m_rawSource = m_file;
    if (supportsColorAndKey()) {
      if (LColor *c = ensureColorProcessor()) {
        c->setSource(m_rawSource);
        static_cast<LSink *>(c)->setPaused(true);
      }
    }
    if (!m_spec.filePath.isEmpty()) {
      LFile *filePtr = m_file;
      const QString filePath = m_spec.filePath;
      const int initAudioCh = m_audioChannels;
      enqueueChannelBackgroundTask([gate, alive, filePtr, filePath, initAudioCh]() {
        std::lock_guard<std::mutex> lk(*gate);
        if (!*alive)
          return;
        if (fileNeeds8BitConversion(filePath)) {
          videoFormatProps compatVf{};
          compatVf.setVideoFormat = vF::Disabled;
          compatVf.colorSpace = cS::fcc_I420;
          filePtr->setVideoFormat(compatVf);
        }
        if (!*alive)
          return;
        filePtr->fileNameSet(filePath.toStdString());
        if (initAudioCh > 0 && *alive) {
          int realCh = detectLFileTotalChannels(filePtr);
          if (realCh <= 0)
            realCh = probeFileAudioChannels(filePath);
          if (realCh > initAudioCh) {
            filePtr->setAudioFormat(ChannelStrip::makeAudioFormatProps(
                ChannelStrip::audioFormatForChannels(realCh)));
          }
        }
      });
    }
    m_rawSource = m_file;
    break;
  }
  case InputType::List: {
    m_playlist = new LPlaylist();
    m_playlist->setAudioFormat(srcAudio);
    m_playlist->setProps("loop", m_spec.loop ? "true" : "false");
    m_rawSource = m_playlist;
    if (supportsColorAndKey()) {
      if (LColor *c = ensureColorProcessor()) {
        c->setSource(m_rawSource);
        static_cast<LSink *>(c)->setPaused(true);
      }
    }
    if (!m_spec.playlistFiles.isEmpty()) {
      LPlaylist *plPtr = m_playlist;
      const QStringList files = m_spec.playlistFiles;
      const int initAudioCh = m_audioChannels;
      enqueueChannelBackgroundTask([gate, alive, plPtr, files, initAudioCh]() {
        std::lock_guard<std::mutex> lk(*gate);
        if (!*alive)
          return;
        int maxListCh = initAudioCh;
        for (const QString &path : files) {
          if (!*alive)
            return;
          if (!path.isEmpty()) {
            maxListCh = std::max(maxListCh, probeFileAudioChannels(path));
            LItem *item = nullptr;
            plPtr->playlistAdd(nullptr, path.toStdString(), "", -1, &item);
          }
        }
        if (initAudioCh > 0 && maxListCh > initAudioCh && *alive) {
          plPtr->setAudioFormat(ChannelStrip::makeAudioFormatProps(
              ChannelStrip::audioFormatForChannels(maxListCh)));
        }
      });
    }
    m_rawSource = m_playlist;
    break;
  }
  case InputType::Camera:
  case InputType::NetworkCapture: {
    m_live = new LLive();
    const bool isNet = (m_spec.type == InputType::NetworkCapture);
    const bool isVtp = isNet && (m_spec.networkSubMode == 0);
    const bool isNdi = isNet && (m_spec.networkSubMode == 1);
    const bool isDesktop = isNet && (m_spec.networkSubMode == 2);

    m_live->setProps("decklink", !isNet ? "true" : "false");
    m_live->setProps("usb", !isNet ? "true" : "false");
    m_live->setProps("vtp", isVtp ? "true" : "false");
    m_live->setProps("ndi", isNdi ? "true" : "false");
    m_live->setProps("desktop", isDesktop ? "true" : "false");
    m_live->setProps("test", "false");

    if (!isNet) {
      m_live->setProps("gpu", "true");
    }
    m_live->setProps("timecode", "true");
    m_live->setProps("timecodeSource", "0");
    m_live->setProps("deinterlace", m_spec.deinterlace);
    m_live->setProps("hflip", m_mirrorHoriz);
    m_live->setAudioFormat(srcAudio);
    if (isVtp) {
      m_live->setProps("vtp_tier", m_spec.vtpTier.toStdString());
      m_live->setProps("vtp_transport", m_spec.vtpTransport.toStdString());
      m_live->setProps("vtp_auto_reconnect",
                       m_spec.vtpAutoReconnect ? "true" : "false");
    } else if (isNdi) {
      m_live->setProps("ndi_bandwidth",
                       m_spec.ndiLowBandwidth ? "lowest" : "highest");
    }

    LLive *livePtr = m_live;
    const InputCreationSpec specCopy = m_spec;
    enqueueChannelBackgroundTask(
        [gate, alive, liveNeedsBind, livePtr, specCopy, isNet, isVtp, isNdi]() {
          std::lock_guard<std::mutex> lk(*gate);
          if (!*alive)
            return;

          const int devIdx = resolveLiveDeviceIndex(
              livePtr, specCopy.deviceName, specCopy.deviceIndex);
          int chIdx = -1;
          int fmtCount = 0;
          if (devIdx >= 0 && *alive) {
            livePtr->DeviceSet(devIdx);
            bool matchedCh = false;
            chIdx = resolveLiveChannelIndex(
                livePtr, devIdx, specCopy.channelName, specCopy.channelIndex,
                isVtp || isNdi, &matchedCh);
            if (chIdx >= 0 && *alive) {
              livePtr->DeviceChannelSet(chIdx);
              if (!isVtp && !isNdi) {
                livePtr->DeviceFormatVideoGetCount(devIdx, chIdx, fmtCount);
                if (fmtCount > 0) {
                  const int fmtIdx =
                      std::clamp(specCopy.formatIndex, 0, fmtCount - 1);
                  livePtr->DeviceFormatVideoSet(fmtIdx);
                }
                int refreshChCount = 0;
                livePtr->DeviceChannelGetCount(devIdx, refreshChCount);
              }
            }
            if ((isVtp || isNdi) && !matchedCh) {
              *liveNeedsBind = true;
            }
          }
          if (!*alive)
            return;

          bool started = livePtr->Start();
          if (!started && !isNet && devIdx >= 0 && chIdx >= 0 && fmtCount > 1 &&
              *alive) {
            std::vector<int> candidates;
            static const char *kPrefModes[] = {"1080p50", "1080i50", "1080p25",
                                               "720p50", "625i50", "PAL"};
            for (const char *pat : kPrefModes) {
              for (int f = 1; f < fmtCount; ++f) {
                std::string fn;
                videoFormatProps vf;
                livePtr->DeviceFormatVideoGetByIndex(devIdx, chIdx, f, fn, vf);
                if (QString::fromStdString(fn).contains(QLatin1String(pat),
                                                        Qt::CaseInsensitive) &&
                    std::find(candidates.begin(), candidates.end(), f) ==
                        candidates.end()) {
                  candidates.push_back(f);
                }
              }
            }
            for (int f = 1; f < fmtCount; ++f) {
              if (std::find(candidates.begin(), candidates.end(), f) ==
                  candidates.end()) {
                candidates.push_back(f);
              }
            }
            for (int candFmt : candidates) {
              if (!*alive)
                return;
              livePtr->DeviceFormatVideoSet(candFmt);
              int refreshChCount = 0;
              livePtr->DeviceChannelGetCount(devIdx, refreshChCount);
              if (livePtr->Start()) {
                started = true;
                break;
              }
            }
          }
        });
    m_rawSource = m_live;
    break;
  }
  case InputType::Stream: {
    m_streamPlay = new LStreamPlay();
    m_streamPlay->setAudioFormat(srcAudio);
    m_streamPlay->setBufferMb(std::max(1, m_spec.bufferMb));
    const std::string streamUrl = buildEffectiveStreamUrl(m_spec);
    const QString urlCheck = QString::fromStdString(streamUrl);
    const bool isRtmp =
        urlCheck.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive) ||
        urlCheck.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive) ||
        urlCheck.startsWith(QStringLiteral("rtmpt://"), Qt::CaseInsensitive) ||
        urlCheck.startsWith(QStringLiteral("rtmpe://"), Qt::CaseInsensitive) ||
        m_spec.streamProtocol.compare(QStringLiteral("rtmp"), Qt::CaseInsensitive) == 0 ||
        m_spec.streamProtocol.compare(QStringLiteral("rtmps"), Qt::CaseInsensitive) == 0;
    if (isRtmp) {
      m_spec.lowLatency = false;
    }
    const bool isHttpOrHls =
        urlCheck.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
        urlCheck.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive) ||
        urlCheck.contains(QStringLiteral(".m3u8"), Qt::CaseInsensitive);
    m_streamPlay->setProps("low_latency",
                           (!isRtmp && !isHttpOrHls && m_spec.lowLatency) ? "true" : "false");
    m_streamPlay->setProps("srt_latency", std::to_string(m_spec.srtLatencyMs));
    if (!m_spec.srtPassphrase.isEmpty()) {
      m_streamPlay->setProps("passphrase", m_spec.srtPassphrase.toStdString());
    }
    m_streamPlay->setProps("rtsp_transport",
                           m_spec.rtspTransport.toStdString());
    if (!streamUrl.empty()) {
      LStreamPlay *spPtr = m_streamPlay;
      enqueueChannelBackgroundTask([gate, alive, spPtr, streamUrl]() {
        std::lock_guard<std::mutex> lk(*gate);
        if (!*alive)
          return;
        spPtr->streamUrlSet(streamUrl);
        if (*alive)
          spPtr->play();
      });
    }
    m_rawSource = m_streamPlay;
    break;
  }
  case InputType::Image: {
    m_signal = new LSignal();
    m_signal->setVideoFormat(m_masterVf);
    m_rawSource = m_signal;
    if (supportsColorAndKey()) {
      if (LColor *c = ensureColorProcessor()) {
        c->setSource(m_rawSource);
        static_cast<LSink *>(c)->setPaused(true);
      }
    }
    LSignal *sigPtr = m_signal;
    const QString imgPath = m_spec.filePath;
    const videoFormatProps masterVf = m_masterVf;
    const int scaleMode = std::clamp(m_spec.imageScaleMode, 0, 3);
    enqueueChannelBackgroundTask([gate, alive, sigPtr, imgPath, masterVf, scaleMode]() {
      std::lock_guard<std::mutex> lk(*gate);
      if (!*alive)
        return;
      sigPtr->setVideoFormat(makeImageSignalFormat(imgPath, masterVf, scaleMode));
      if (!imgPath.isEmpty() && *alive) {
        sigPtr->setImage(imgPath.toStdString());
      }
      if (*alive) {
        sigPtr->Start();
      }
    });
    m_rawSource = m_signal;
    break;
  }
  case InputType::AudioInput: {
    videoFormatProps disabledVf{};
    disabledVf.setVideoFormat = vF::Disabled;
    if (m_spec.audioInputSubMode == 1) {
      m_file = new LFile();
      m_file->setVideoFormat(disabledVf);
      m_file->setAudioFormat(srcAudio);
      m_file->setProps("loop", m_spec.loop ? "true" : "false");
      if (!m_spec.filePath.isEmpty()) {
        LFile *filePtr = m_file;
        const QString filePath = m_spec.filePath;
        const int initAudioCh = m_audioChannels;
        enqueueChannelBackgroundTask([gate, alive, filePtr, filePath, initAudioCh]() {
          std::lock_guard<std::mutex> lk(*gate);
          if (!*alive)
            return;
          filePtr->fileNameSet(filePath.toStdString());
          if (initAudioCh > 0 && *alive) {
            int realCh = detectLFileTotalChannels(filePtr);
            if (realCh <= 0)
              realCh = probeFileAudioChannels(filePath);
            if (realCh > initAudioCh) {
              filePtr->setAudioFormat(ChannelStrip::makeAudioFormatProps(
                  ChannelStrip::audioFormatForChannels(realCh)));
            }
          }
        });
      }
      m_rawSource = m_file;
    } else if (m_spec.audioInputSubMode == 2) {
      m_audioSource = new LAudioSource();
      m_audioSource->setAudioFormat(srcAudio);

      LAudioSource *audPtr = m_audioSource;
      const InputCreationSpec specCopy = m_spec;
      enqueueChannelBackgroundTask([gate, alive, audPtr, specCopy]() {
        std::lock_guard<std::mutex> lk(*gate);
        if (!*alive)
          return;
        if (!audPtr->DeviceSetByName(specCopy.deviceName.toStdString())) {
          audPtr->DeviceSet(specCopy.deviceIndex);
        }
        if (*alive) {
          audPtr->Start();
        }
      });
      m_rawSource = m_audioSource;
    } else {
      m_live = new LLive();
      m_live->setProps("decklink", "true");
      m_live->setProps("usb", "true");
      m_live->setProps("ndi", "true");
      m_live->setProps("vtp", "true");
      m_live->setProps("desktop", "false");
      m_live->setProps("test", "false");
      m_live->setVideoFormat(disabledVf);
      m_live->setAudioFormat(srcAudio);

      LLive *livePtr = m_live;
      const InputCreationSpec specCopy = m_spec;
      enqueueChannelBackgroundTask(
          [gate, alive, liveNeedsBind, livePtr, specCopy]() {
            std::lock_guard<std::mutex> lk(*gate);
            if (!*alive)
              return;
            const int devIdx = resolveLiveDeviceIndex(
                livePtr, specCopy.deviceName, specCopy.deviceIndex);
            if (devIdx >= 0 && *alive) {
              livePtr->DeviceSet(devIdx);
              std::string devNameStd, devDescStd;
              livePtr->DeviceGetByIndex(devIdx, devNameStd, devDescStd);
              const QString resolvedDevName = QString::fromStdString(devNameStd);
              const bool isNetAud =
                  resolvedDevName.contains(QStringLiteral("NDI"),
                                           Qt::CaseInsensitive) ||
                  resolvedDevName.contains(QStringLiteral("VTP"),
                                           Qt::CaseInsensitive);
              bool matchedCh = false;
              const int chIdx = resolveLiveChannelIndex(
                  livePtr, devIdx, specCopy.channelName, specCopy.channelIndex,
                  isNetAud, &matchedCh);
              if (chIdx >= 0 && *alive) {
                livePtr->DeviceChannelSet(chIdx);
              }
              if (isNetAud && !matchedCh) {
                *liveNeedsBind = true;
              }
            }
            if (*alive) {
              livePtr->Start();
            }
          });
      m_rawSource = m_live;
    }
    break;
  }
  case InputType::Gfx: {
    const videoFormatProps cgVf = clampCgVideoFormat(m_masterVf);
    m_character = new LCharacter();
    m_character->setVideoFormat(cgVf);
    if (!m_spec.emptyGfx && !m_spec.filePath.isEmpty()) {
      m_gfxData.loadFromFile(m_spec.filePath);
    }
    m_gfxData.applyToCharacter(m_character, cgVf, false);
    if (!m_character->isPlaying()) {
      m_character->startPlayback();
    }
    m_rawSource = m_character;
    break;
  }
  case InputType::Cg: {
    const videoFormatProps cgVf = clampCgVideoFormat(m_masterVf);
    m_character = new LCharacter();
    m_character->setVideoFormat(cgVf);
    const videoProps vp = getVideoProps(m_masterVf.setVideoFormat);
    const int cw = m_masterVf.width > 0 ? m_masterVf.width : (vp.width > 0 ? vp.width : 1920);
    const int ch = m_masterVf.height > 0 ? m_masterVf.height : (vp.height > 0 ? vp.height : 1080);

    bool loadedPkg = false;
    if (!m_spec.filePath.isEmpty() && QFileInfo::exists(m_spec.filePath)) {
      loadedPkg = m_cgData.loadFromPackage(m_spec.filePath);
    }
    if (!loadedPkg) {
      const auto preset = static_cast<CgStarterPreset>(std::clamp(m_spec.cgPresetIndex, 0, 4));
      m_cgData.loadStarterPreset(preset, cw, ch);
      if (!m_spec.name.trimmed().isEmpty()) {
        m_cgData.setName(m_spec.name.trimmed());
      }
    }
    m_cgTimerRunning = false;
    m_cgTimerBaseSec = m_cgData.primaryTimerInitialSeconds();
    m_lastCgDynamicStrings.clear();
    m_cgData.applyToCharacter(m_character, cgVf, m_cgTimerBaseSec, false, false);
    m_character->startPlayback();
    m_rawSource = m_character;
    break;
  }
  case InputType::MixerScene: {
    if (!m_sceneMixer) {
      m_sceneMixer = std::make_unique<LMixer>();
      m_sceneMixer->setProps("bg.alpha", "false");
      m_sceneMixer->setProps("scale_mode", "canvas");
      m_sceneMixer->setProps("pull_render", "false");
      m_sceneLayerImagePaths.clear();
    }
    videoFormatProps sceneVf = m_masterVf;
    sceneVf.colorSpace = cS::fcc_YUVA420P;
    m_sceneMixer->setVideoFormat(sceneVf);
    m_sceneMixer->setAudioFormat(m_masterAf);
    m_rawSource = m_sceneMixer.get();
    break;
  }
  case InputType::MatteBars: {
    if (m_spec.matteBarsMode == 0) {
      m_signal = new LSignal();
      m_signal->setVideoFormat(m_masterVf);
      m_signal->setColor(m_spec.solidColorHex.isEmpty()
                             ? "#000000"
                             : m_spec.solidColorHex.toStdString());
      m_signal->Start();
      m_rawSource = m_signal;
    } else {
      m_live = new LLive();
      m_live->setProps("decklink", "false");
      m_live->setProps("usb", "false");
      m_live->setProps("ndi", "false");
      m_live->setProps("vtp", "false");
      m_live->setProps("desktop", "false");
      m_live->setProps("test", "true");
      int devCount = 0;
      m_live->DeviceGetCount(devCount);
      if (devCount > 0) {
        m_live->DeviceSet(0);
        m_live->DeviceChannelSet(0);
      }
      m_live->setVideoFormat(m_masterVf);
      m_live->setAudioFormat(srcAudio);
      m_live->Start();
      m_rawSource = m_live;
    }
    break;
  }
  }

  if (supportsColorAndKey()) {
    ensureColorProcessor();
  }
  if (m_color) {
    m_color->setSource(m_rawSource);
    syncColorMasterEnable();
  }
  if (m_audioFilter && hasAudio() && m_rawSource) {
    m_audioFilter->setSource(m_rawSource);
    rebuildAudioFilter();
  }
}

void ChannelStrip::clearColorReference() {
  m_colorMatchRefChannelId.clear();
  if (m_color) {
    m_color->setReferenceSource(nullptr, false);
  }
}

void ChannelStrip::stopAndDestroySource(
    std::unique_ptr<LColor> detachedColor,
    std::shared_ptr<LAudioFilter> detachedAudioFilter) {
  m_cueFramesRemaining.store(0);
  if (m_sourceAlive) {
    *m_sourceAlive = false;
  }
  const auto oldGate = m_sourceGate;
  m_sourceGate = std::make_shared<std::mutex>();
  m_sourceAlive = std::make_shared<std::atomic<bool>>(true);
  m_liveNeedsDiscoveryBind = std::make_shared<std::atomic<bool>>(false);
  m_discoveryTaskBusy = std::make_shared<std::atomic<bool>>(false);

  if (m_cueSink) {
    m_cueSink->detachOwner();
  }
  if (m_audioFilter) {
    m_audioFilter->setSource(nullptr);
  }
  std::shared_ptr<FirstFrameCueSink> oldCueSink = std::move(m_cueSink);
  std::shared_ptr<LAudioFilter> oldAudioFilter = std::move(detachedAudioFilter);
  m_cueSink = std::make_shared<FirstFrameCueSink>(this);

  std::shared_ptr<LColor> oldColor;
  if (detachedColor) {
    oldColor = std::shared_ptr<LColor>(std::move(detachedColor));
  }

  LLive *oldLive = std::exchange(m_live, nullptr);
  LAudioSource *oldAudioSrc = std::exchange(m_audioSource, nullptr);
  LFile *oldFile = std::exchange(m_file, nullptr);
  LPlaylist *oldPlaylist = std::exchange(m_playlist, nullptr);
  LStreamPlay *oldStream = std::exchange(m_streamPlay, nullptr);
  LCharacter *oldChar = std::exchange(m_character, nullptr);
  LSignal *oldSig = std::exchange(m_signal, nullptr);

  if (!isScene()) {
    m_rawSource = nullptr;
  }

  if (oldLive || oldAudioSrc || oldFile || oldPlaylist || oldStream || oldChar ||
      oldSig) {
    enqueueChannelBackgroundTask(
        [oldGate, oldLive, oldAudioSrc, oldFile, oldPlaylist, oldStream, oldChar,
         oldSig, oldCueSink, oldAudioFilter, oldColor]() mutable {
          {
            std::unique_lock<std::mutex> lk;
            if (oldGate) {
              lk = std::unique_lock<std::mutex>(*oldGate);
            }
            if (oldLive) {
              oldLive->Stop();
              delete oldLive;
            }
            if (oldAudioSrc) {
              oldAudioSrc->Stop();
              delete oldAudioSrc;
            }
            if (oldFile) {
              oldFile->stop();
              if (oldCueSink)
                oldFile->removeSink(oldCueSink.get());
              delete oldFile;
            }
            if (oldPlaylist) {
              oldPlaylist->stop();
              if (oldCueSink)
                oldPlaylist->removeSink(oldCueSink.get());
              delete oldPlaylist;
            }
            if (oldStream) {
              oldStream->stop();
              delete oldStream;
            }
            if (oldChar) {
              oldChar->shutdownPlayback();
              delete oldChar;
            }
            if (oldSig) {
              oldSig->Stop();
              delete oldSig;
            }
          }
          oldColor.reset();
          oldCueSink.reset();
          oldAudioFilter.reset();
        });
  }
}

LColor *ChannelStrip::ensureColorProcessor() {
  if (!supportsColorAndKey())
    return nullptr;
  if (!m_color) {
    m_color = std::make_unique<LColor>();
    m_color->setEnabled(false);
    m_color->setProps("grading", m_colorGradingEnabled);
    if (m_rawSource) {
      m_color->setSource(m_rawSource);
    }
  }
  return m_color.get();
}

void ChannelStrip::setColorGradingEnabled(bool on) {
  m_colorGradingEnabled = on;
  if (on) {
    ensureColorProcessor();
  }
  syncColorMasterEnable();
}

void ChannelStrip::syncColorMasterEnable() {
  if (!m_color)
    return;
  if (m_color->getSource() != m_rawSource) {
    m_color->setSource(m_rawSource);
  }
  if (m_spec.type == InputType::Video || m_spec.type == InputType::List) {
    static_cast<LSink *>(m_color.get())->setPaused(!isMediaPlaying());
  } else if (m_spec.type == InputType::Image) {
    static_cast<LSink *>(m_color.get())->setPaused(true);
  }
  m_color->setProps("grading", m_colorGradingEnabled);
  const bool needGpuShader = m_colorGradingEnabled ||
                             m_color->isChromaKeyEnabled() ||
                             m_color->isLumaKeyEnabled();
  m_color->setEnabled(needGpuShader);
}

void ChannelStrip::setSolidColor(const QString &hex) {
  m_spec.solidColorHex = hex;
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (m_signal) {
    m_signal->setColor(hex.isEmpty() ? "#000000" : hex.toStdString());
  }
}

void ChannelStrip::setMirrored(bool mirror) {
  m_mirrorHoriz = mirror;
  if (m_file) {
    m_file->setProps("hflip", mirror);
  }
  if (m_live) {
    m_live->setProps("hflip", mirror);
  }
}

void ChannelStrip::setDeinterlace(bool deinterlace) {
  m_spec.deinterlace = deinterlace;
  if (m_file) {
    m_file->setProps("deinterlace", deinterlace);
  }
  if (m_live) {
    m_live->setProps("deinterlace", deinterlace);
  }
}

bool ChannelStrip::loadGfxFile(const QString &gfxsPath) {
  if (m_spec.type != InputType::Gfx || !m_character)
    return false;
  if (!m_gfxData.loadFromFile(gfxsPath))
    return false;
  m_spec.emptyGfx = false;
  m_spec.filePath = m_gfxData.filePath();
  m_gfxData.applyToCharacter(m_character, m_masterVf, false);
  return true;
}

void ChannelStrip::playGfxIn() {
  if (!m_character)
    return;
  if (m_spec.type == InputType::Gfx && !m_gfxData.isLoaded())
    return;
  if (m_spec.type == InputType::Cg && m_cgData.items().empty())
    return;
  if (m_spec.type != InputType::Gfx && m_spec.type != InputType::Cg)
    return;

  m_character->seekPlayback(0);
  m_character->startPlayback();
  m_character->forceUpdate();
}

void ChannelStrip::playGfxOut() {
  if (!m_character)
    return;
  if (m_spec.type == InputType::Gfx && !m_gfxData.isLoaded())
    return;
  if (m_spec.type == InputType::Cg && m_cgData.items().empty())
    return;
  if (m_spec.type != InputType::Gfx && m_spec.type != InputType::Cg)
    return;

  m_character->stopPlayback();
  m_character->forceUpdate();
}

bool ChannelStrip::hasGfxInAnimation() const {
  if (!m_character)
    return false;
  if (m_spec.type == InputType::Gfx) {
    return m_gfxData.isLoaded() &&
           m_gfxData.totalFrames() > 1 &&
           m_gfxData.inStopFrame() > 0;
  }
  if (m_spec.type == InputType::Cg) {
    return !m_cgData.items().empty() &&
           m_cgData.animPreset() != CgAnimPreset::None;
  }
  return false;
}

bool ChannelStrip::hasGfxOutAnimation() const {
  if (!m_character)
    return false;
  if (m_spec.type == InputType::Gfx) {
    return m_gfxData.isLoaded() &&
           m_gfxData.outStartFrame() > 0 &&
           m_gfxData.outStartFrame() < m_gfxData.totalFrames();
  }
  if (m_spec.type == InputType::Cg) {
    return !m_cgData.items().empty() &&
           m_cgData.animPreset() != CgAnimPreset::None;
  }
  return false;
}

int ChannelStrip::graphicOutDurationMs(double masterFps) const {
  const double effMaster = masterFps > 0.0 ? masterFps : 50.0;
  if (m_spec.type == InputType::Gfx && m_gfxData.isLoaded()) {
    const int outFrames = std::max(1, m_gfxData.totalFrames() - m_gfxData.outStartFrame());
    const double effFps = std::max(10.0, std::min(m_gfxData.fps(), effMaster));
    return static_cast<int>((outFrames * 1000.0) / effFps) + 500;
  }
  if (m_spec.type == InputType::Cg) {
    return std::max(150, m_cgData.animDurationMs()) + 400;
  }
  return 500;
}

bool ChannelStrip::isGfxPlaybackFinished() const {
  return !m_character || m_character->isPlaybackFinished();
}

void ChannelStrip::parkGfxPreview() {
  if (!m_character)
    return;
  if (m_spec.type == InputType::Gfx && m_gfxData.isLoaded()) {
    const int parkFrame = (m_gfxData.inStopFrame() > 0 &&
                           m_gfxData.inStopFrame() < m_gfxData.totalFrames())
                              ? m_gfxData.inStopFrame()
                              : 0;
    m_character->seekPlayback(parkFrame);
  } else if (m_spec.type == InputType::Cg && !m_cgData.items().empty()) {
    const double fps = m_masterVf.fps > 0.0 ? m_masterVf.fps : 50.0;
    m_character->seekPlayback(m_cgData.bakedInStopFrame(fps));
  }
}

bool ChannelStrip::loadCgPackage(const QString &packagePath) {
  if (m_spec.type != InputType::Cg || !m_character)
    return false;
  if (!m_cgData.loadFromPackage(packagePath))
    return false;
  m_spec.filePath = m_cgData.packagePath();
  m_cgTimerRunning = false;
  m_cgTimerBaseSec = m_cgData.primaryTimerInitialSeconds();
  m_lastCgDynamicStrings.clear();
  m_cgData.applyToCharacter(m_character, clampCgVideoFormat(m_masterVf), m_cgTimerBaseSec, false, false);
  return true;
}

bool ChannelStrip::saveCgPackage(const QString &packagePath, const QImage &previewImg) {
  if (m_spec.type != InputType::Cg)
    return false;
  if (!m_cgData.saveToPackage(packagePath, previewImg))
    return false;
  m_spec.filePath = m_cgData.packagePath();
  return true;
}

void ChannelStrip::applyCgData(const CgProjectData &data, bool preservePlayhead) {
  if (m_spec.type != InputType::Cg)
    return;
  const int prevInit = m_cgData.primaryTimerInitialSeconds();
  m_cgData = data;
  if (!m_cgData.packagePath().isEmpty()) {
    m_spec.filePath = m_cgData.packagePath();
  }
  const int nextInit = m_cgData.primaryTimerInitialSeconds();
  if (!m_cgTimerRunning && prevInit != nextInit) {
    m_cgTimerBaseSec = nextInit;
  }
  m_lastCgDynamicStrings.clear();
  if (m_character) {
    m_cgData.applyToCharacter(m_character, clampCgVideoFormat(m_masterVf), currentCgTimerSeconds(), false, preservePlayhead);
  }
}

bool ChannelStrip::applyGfxFromCgData(const CgProjectData &data, bool preservePlayhead, bool saveToFile, const QImage &previewImg) {
  if (m_spec.type != InputType::Gfx || !m_character)
    return false;
  const QString keepPath = m_gfxData.filePath();
  const QJsonObject gfxJson = data.toGfxSequenceJson();
  if (!m_gfxData.loadFromJson(gfxJson, keepPath))
    return false;
  m_spec.emptyGfx = false;
  m_gfxData.applyToCharacter(m_character, m_masterVf, preservePlayhead);
  if (saveToFile && !keepPath.isEmpty()) {
    QSaveFile sf(keepPath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return false;
    const QByteArray bytes = QJsonDocument(gfxJson).toJson(QJsonDocument::Indented);
    if (sf.write(bytes) != bytes.size() || !sf.commit())
      return false;
    if (!previewImg.isNull()) {
      const QFileInfo fi(keepPath);
      const QString pngPath = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".png"));
      previewImg.save(pngPath, "PNG");
    }
  }
  return true;
}

int ChannelStrip::currentCgTimerSeconds() const {
  const CgLayerItem *primaryTimer = nullptr;
  for (const auto &it : m_cgData.items()) {
    if (it.type == CgItemType::Timer) {
      primaryTimer = &it;
      break;
    }
  }
  if (!primaryTimer)
    return 0;

  int sec = m_cgTimerBaseSec;
  if (m_cgTimerRunning) {
    const auto now = std::chrono::steady_clock::now();
    const int elapsed = static_cast<int>(
        std::chrono::duration_cast<std::chrono::seconds>(now - m_cgTimerStartPoint).count());
    if (primaryTimer->timerMode == 0) {
      // CountDown
      sec = std::max(0, m_cgTimerBaseSec - elapsed);
      if (sec <= 0) {
        m_cgTimerBaseSec = 0;
        m_cgTimerRunning = false;
      }
    } else {
      // CountUp
      sec = m_cgTimerBaseSec + elapsed;
      if (primaryTimer->timerTargetSec > 0 && sec >= primaryTimer->timerTargetSec) {
        sec = primaryTimer->timerTargetSec;
        m_cgTimerBaseSec = sec;
        m_cgTimerRunning = false;
      }
    }
  }
  return std::max(0, sec);
}

void ChannelStrip::startCgTimer() {
  if (!hasCgTimer() || m_cgTimerRunning)
    return;
  m_cgTimerStartPoint = std::chrono::steady_clock::now();
  m_cgTimerRunning = true;
  tickDynamicCg();
}

void ChannelStrip::pauseCgTimer() {
  if (!m_cgTimerRunning)
    return;
  m_cgTimerBaseSec = currentCgTimerSeconds();
  m_cgTimerRunning = false;
  tickDynamicCg();
}

void ChannelStrip::toggleCgTimer() {
  if (m_cgTimerRunning)
    pauseCgTimer();
  else
    startCgTimer();
}

void ChannelStrip::resetCgTimer() {
  m_cgTimerRunning = false;
  m_cgTimerBaseSec = m_cgData.primaryTimerInitialSeconds();
  m_lastCgDynamicStrings.clear();
  tickDynamicCg();
}

QString ChannelStrip::cgTimerStatusText() const {
  for (const auto &it : m_cgData.items()) {
    if (it.type == CgItemType::Timer) {
      return CgProjectData::formatTimerSeconds(currentCgTimerSeconds(), it.timerFormat);
    }
  }
  return QString();
}

void ChannelStrip::tickDynamicCg() {
  if (m_spec.type != InputType::Cg || !m_character || !m_cgData.hasDynamicTimeItems())
    return;

  const int curTimerSec = currentCgTimerSeconds();
  for (const auto &it : m_cgData.items()) {
    if (!it.visible)
      continue;
    if (it.type == CgItemType::DateTime) {
      const QString txt = CgProjectData::formatDateTimeItem(it);
      if (m_lastCgDynamicStrings.value(it.id) != txt) {
        m_lastCgDynamicStrings.insert(it.id, txt);
        m_cgData.updateLiveTextInCharacter(m_character, it.id, txt);
      }
    } else if (it.type == CgItemType::Timer) {
      const QString txt = CgProjectData::formatTimerSeconds(curTimerSec, it.timerFormat);
      if (m_lastCgDynamicStrings.value(it.id) != txt) {
        m_lastCgDynamicStrings.insert(it.id, txt);
        m_cgData.updateLiveTextInCharacter(m_character, it.id, txt);
      }
    }
  }
}

bool ChannelStrip::updateGfxText(const QString &itemId,
                                 const QString &newText) {
  return m_gfxData.updateItemTextLive(m_character, itemId, newText);
}

bool ChannelStrip::updateGfxImage(const QString &itemId,
                                  const QString &newImagePath) {
  return m_gfxData.updateItemImageLive(m_character, itemId, newImagePath);
}

QString ChannelStrip::typeBadgeText() const {
  switch (m_spec.type) {
  case InputType::Video:
    return QStringLiteral("VIDEO");
  case InputType::List:
    return QStringLiteral("LIST");
  case InputType::Camera:
    return QStringLiteral("CAM");
  case InputType::NetworkCapture:
    if (m_spec.networkSubMode == 0)
      return QStringLiteral("VTP");
    if (m_spec.networkSubMode == 1)
      return QStringLiteral("NDI");
    return QStringLiteral("DESK");
  case InputType::Stream:
    return m_spec.streamProtocol.toUpper();
  case InputType::Image:
    return QStringLiteral("IMAGE");
  case InputType::AudioInput:
    return QStringLiteral("AUDIO");
  case InputType::Gfx:
    return QStringLiteral("GFX");
  case InputType::Cg:
    return QStringLiteral("CG");
  case InputType::MixerScene:
    return QStringLiteral("MIXER");
  case InputType::MatteBars:
    return (m_spec.matteBarsMode == 0) ? QStringLiteral("MATTE")
                                       : QStringLiteral("BARS");
  }
  return QStringLiteral("INPUT");
}

QString ChannelStrip::sourceSummaryText() const {
  switch (m_spec.type) {
  case InputType::Video:
  case InputType::Image:
    return m_spec.filePath.isEmpty() ? QStringLiteral("No file")
                                     : QFileInfo(m_spec.filePath).fileName();
  case InputType::List:
    return QString("%1 clip(s)").arg(m_spec.playlistFiles.size());
  case InputType::Camera:
  case InputType::NetworkCapture:
    return !m_spec.channelName.isEmpty() ? m_spec.channelName
                                         : m_spec.deviceName;
  case InputType::Stream:
    return m_spec.streamUrl;
  case InputType::AudioInput:
    return m_spec.audioInputSubMode == 1 ? QFileInfo(m_spec.filePath).fileName()
                                         : m_spec.deviceName;
  case InputType::Gfx:
    return m_gfxData.isLoaded() ? QFileInfo(m_gfxData.filePath()).fileName()
                                : QStringLiteral("Empty GFX");
  case InputType::Cg:
    return m_cgData.items().empty()
               ? QStringLiteral("Empty CG")
               : QStringLiteral("%1 (%2 items)").arg(m_cgData.name()).arg(m_cgData.items().size());
  case InputType::MixerScene:
    return QString("Mixer / Overlay Scene (%1 layers)").arg(m_subLayers.size());
  case InputType::MatteBars:
    return (m_spec.matteBarsMode == 0)
               ? QString("Matte %1").arg(m_spec.solidColorHex)
               : QStringLiteral("SMPTE Color Bars");
  }
  return QString();
}

bool ChannelStrip::hasAudio() const {
  if (m_audioChannels <= 0)
    return false;
  return m_spec.type == InputType::Video || m_spec.type == InputType::List ||
         m_spec.type == InputType::Camera ||
         m_spec.type == InputType::NetworkCapture ||
         m_spec.type == InputType::Stream ||
         m_spec.type == InputType::AudioInput;
}

bool ChannelStrip::isMediaControllable() const {
  return m_spec.type == InputType::Video || m_spec.type == InputType::List ||
         (m_spec.type == InputType::AudioInput &&
          m_spec.audioInputSubMode == 1);
}

LObject *ChannelStrip::audioSource() const {
  return m_audioFilter ? static_cast<LObject *>(m_audioFilter.get()) : m_rawSource;
}

LObject *ChannelStrip::outputObject() const {
  if (m_color) {
    return m_color.get();
  }
  return m_rawSource;
}

void ChannelStrip::updateMasterFormat(const videoFormatProps &vf,
                                      const audioFormatProps &af) {
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  m_masterVf = vf;
  m_masterAf = af;
  if (m_character) {
    const videoFormatProps cgVf = clampCgVideoFormat(vf);
    m_character->setVideoFormat(cgVf);
    if (m_spec.type == InputType::Gfx) {
      m_gfxData.applyToCharacter(m_character, cgVf, true);
    } else if (m_spec.type == InputType::Cg) {
      m_cgData.applyToCharacter(m_character, cgVf, currentCgTimerSeconds(), false, true);
    }
  }
  if (m_signal) {
    if (m_spec.type == InputType::Image) {
      m_signal->setVideoFormat(makeImageSignalFormat(
          m_spec.filePath, vf, std::clamp(m_spec.imageScaleMode, 0, 3)));
    } else {
      m_signal->setVideoFormat(vf);
    }
  }
  if (m_live && m_spec.type == InputType::MatteBars &&
      m_spec.matteBarsMode == 1) {
    m_live->Stop();
    m_live->setVideoFormat(vf);
    m_live->Start();
  }
  if (m_sceneMixer) {
    videoFormatProps sceneVf = vf;
    sceneVf.colorSpace = cS::fcc_YUVA420P;
    m_sceneMixer->setVideoFormat(sceneVf);
    m_sceneMixer->setAudioFormat(af);
  }
}

void ChannelStrip::playMedia() {
  m_cueFramesRemaining.store(0);
  if (m_color && (m_spec.type == InputType::Video || m_spec.type == InputType::List)) {
    static_cast<LSink *>(m_color.get())->setPaused(false);
  }
  if (m_file) {
    LFile *filePtr = m_file;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    auto runPlay = [filePtr]() {
      filePtr->setProps("audio_gain", "100");
      if (filePtr->isPaused())
        filePtr->resume();
      else if (filePtr->isRunning() && filePtr->isEOF())
        filePtr->setPos(0.0);
      else
        filePtr->play();
    };
    std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
    if (lk.owns_lock()) {
      runPlay();
    } else {
      enqueueChannelBackgroundTask([gate, alive, runPlay]() {
        std::lock_guard<std::mutex> blk(*gate);
        if (*alive)
          runPlay();
      });
    }
  } else if (m_playlist) {
    LPlaylist *plPtr = m_playlist;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
    if (lk.owns_lock()) {
      plPtr->play();
    } else {
      enqueueChannelBackgroundTask([gate, alive, plPtr]() {
        std::lock_guard<std::mutex> blk(*gate);
        if (*alive)
          plPtr->play();
      });
    }
  } else if (m_spec.type == InputType::Gfx || m_spec.type == InputType::Cg) {
    playGfxIn();
  }
}

void ChannelStrip::restartMedia() {
  m_cueFramesRemaining.store(0);
  if (m_color && (m_spec.type == InputType::Video || m_spec.type == InputType::List)) {
    static_cast<LSink *>(m_color.get())->setPaused(false);
  }
  if (m_file) {
    LFile *filePtr = m_file;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    auto runRestart = [filePtr]() {
      filePtr->setProps("audio_gain", "100");
      if (!filePtr->isRunning()) {
        filePtr->play();
      } else {
        filePtr->setPos(0.0);
        if (filePtr->isPaused())
          filePtr->resume();
      }
    };
    std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
    if (lk.owns_lock()) {
      runRestart();
    } else {
      enqueueChannelBackgroundTask([gate, alive, runRestart]() {
        std::lock_guard<std::mutex> blk(*gate);
        if (*alive)
          runRestart();
      });
    }
  } else if (m_playlist) {
    LPlaylist *plPtr = m_playlist;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
    if (lk.owns_lock()) {
      plPtr->playlistPosSet(0, 0.0, 0.0);
      plPtr->play();
    } else {
      enqueueChannelBackgroundTask([gate, alive, plPtr]() {
        std::lock_guard<std::mutex> blk(*gate);
        if (*alive) {
          plPtr->playlistPosSet(0, 0.0, 0.0);
          plPtr->play();
        }
      });
    }
  } else if (m_spec.type == InputType::Gfx || m_spec.type == InputType::Cg) {
    playGfxIn();
  }
}

void ChannelStrip::pauseMedia() {
  m_cueFramesRemaining.store(0);
  if (m_color && (m_spec.type == InputType::Video || m_spec.type == InputType::List)) {
    static_cast<LSink *>(m_color.get())->setPaused(true);
  }
  if (m_file) {
    LFile *filePtr = m_file;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
    if (lk.owns_lock()) {
      filePtr->pause();
    } else {
      enqueueChannelBackgroundTask([gate, alive, filePtr]() {
        std::lock_guard<std::mutex> blk(*gate);
        if (*alive)
          filePtr->pause();
      });
    }
  } else if (m_playlist) {
    LPlaylist *plPtr = m_playlist;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
    if (lk.owns_lock()) {
      plPtr->pause();
    } else {
      enqueueChannelBackgroundTask([gate, alive, plPtr]() {
        std::lock_guard<std::mutex> blk(*gate);
        if (*alive)
          plPtr->pause();
      });
    }
  }
}

void ChannelStrip::stopMedia() {
  m_cueFramesRemaining.store(0);
  if (m_color && (m_spec.type == InputType::Video || m_spec.type == InputType::List)) {
    static_cast<LSink *>(m_color.get())->setPaused(true);
  }
  if (m_file) {
    LFile *filePtr = m_file;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    enqueueChannelBackgroundTask([gate, alive, filePtr]() {
      std::lock_guard<std::mutex> blk(*gate);
      if (*alive)
        filePtr->stop();
    });
  } else if (m_playlist) {
    LPlaylist *plPtr = m_playlist;
    const auto gate = m_sourceGate;
    const auto alive = m_sourceAlive;
    enqueueChannelBackgroundTask([gate, alive, plPtr]() {
      std::lock_guard<std::mutex> blk(*gate);
      if (*alive)
        plPtr->stop();
    });
  } else if (m_spec.type == InputType::Gfx || m_spec.type == InputType::Cg) {
    playGfxOut();
  }
}

bool ChannelStrip::isMediaPlaying() const {
  if (m_cueFramesRemaining.load() > 0)
    return false;
  if (m_file) {
    return m_file->isRunning() && !m_file->isPaused() && !m_file->isEOF();
  }
  if (m_playlist) {
    int st = 0;
    double rem = 0.0;
    m_playlist->fileStateGet(st, rem);
    return st == 1;
  }
  return false;
}

bool ChannelStrip::isMediaPaused() const {
  if (m_cueFramesRemaining.load() > 0)
    return true;
  if (m_file) {
    return m_file->isRunning() && m_file->isPaused();
  }
  if (m_playlist) {
    int st = 0;
    double rem = 0.0;
    m_playlist->fileStateGet(st, rem);
    return st == 2;
  }
  return false;
}

bool ChannelStrip::isMediaStopped() const {
  if (m_file) {
    return !m_file->isRunning() || (!m_spec.loop && m_file->isEOF());
  }
  if (m_playlist) {
    int st = 0;
    double rem = 0.0;
    m_playlist->fileStateGet(st, rem);
    return st == 0;
  }
  return false;
}

void ChannelStrip::setMediaLoop(bool loop) {
  m_spec.loop = loop;
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (m_file) {
    m_file->setProps("loop", loop ? "true" : "false");
  } else if (m_playlist) {
    m_playlist->setProps("loop", loop ? "true" : "false");
  }
}

QString ChannelStrip::mediaTimeStatus() const {
  const auto gate = m_sourceGate;
  std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
  if (!lk.owns_lock())
    return QString();
  if (m_file) {
    const bool stopped = isMediaStopped();
    const double posSec = !m_file->isRunning() ? 0.0 : (m_file->getPos() / 1000.0);
    const double durSec = m_file->getDurationMs() / 1000.0;
    const QString prefix = isMediaPaused() ? QStringLiteral("⏸ ")
                                           : (stopped ? QStringLiteral("⏹ ") : QString());
    return QString("%1%2 / %3").arg(prefix, formatSecondsMmSs(posSec),
                                    formatSecondsMmSs(durSec));
  }
  if (m_playlist) {
    int idx = 0;
    int nextIdx = 0;
    double filePosSec = 0.0;
    double listPosSec = 0.0;
    m_playlist->playlistPosGet(idx, nextIdx, filePosSec, listPosSec);
    const int count = std::max(1, static_cast<int>(m_spec.playlistFiles.size()));
    const QString prefix = isMediaPaused() ? QStringLiteral("⏸ ")
                                           : (isMediaStopped() ? QStringLiteral("⏹ ") : QString());
    return QString("%1#%2/%3  %4")
        .arg(prefix)
        .arg(std::max(0, idx) + 1)
        .arg(count)
        .arg(formatSecondsMmSs(filePosSec));
  }
  return QString();
}

void ChannelStrip::nextPlaylistItem() {
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (!m_playlist)
    return;
  int count = 0;
  double totalDur = 0.0;
  m_playlist->playlistGetCount(count, totalDur);
  if (count <= 0)
    return;
  int curIdx = 0, nextIdx = 0;
  double filePos = 0.0, listPos = 0.0;
  m_playlist->playlistPosGet(curIdx, nextIdx, filePos, listPos);
  const int target = (std::max(0, curIdx) + 1) % count;
  m_playlist->playlistPosSet(target, 0.0, 0.0);
  int st = 0;
  double rem = 0.0;
  m_playlist->fileStateGet(st, rem);
  if (st == 0) {
    if (m_color)
      static_cast<LSink *>(m_color.get())->setPaused(false);
    m_playlist->play();
  }
}

void ChannelStrip::prevPlaylistItem() {
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (!m_playlist)
    return;
  int count = 0;
  double totalDur = 0.0;
  m_playlist->playlistGetCount(count, totalDur);
  if (count <= 0)
    return;
  int curIdx = 0, nextIdx = 0;
  double filePos = 0.0, listPos = 0.0;
  m_playlist->playlistPosGet(curIdx, nextIdx, filePos, listPos);
  const int target = (std::max(0, curIdx) - 1 + count) % count;
  m_playlist->playlistPosSet(target, 0.0, 0.0);
  int st = 0;
  double rem = 0.0;
  m_playlist->fileStateGet(st, rem);
  if (st == 0) {
    if (m_color)
      static_cast<LSink *>(m_color.get())->setPaused(false);
    m_playlist->play();
  }
}

void ChannelStrip::jumpToPlaylistItem(int index) {
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (!m_playlist || index < 0)
    return;
  int count = 0;
  double totalDur = 0.0;
  m_playlist->playlistGetCount(count, totalDur);
  if (index >= count)
    return;
  m_cueFramesRemaining.store(0);
  if (m_color)
    static_cast<LSink *>(m_color.get())->setPaused(false);
  m_playlist->playlistPosSet(index, 0.0, 0.0);
  int st = 0;
  double rem = 0.0;
  m_playlist->fileStateGet(st, rem);
  if (st == 2)
    m_playlist->resume();
  else if (st == 0)
    m_playlist->play();
}

int ChannelStrip::currentPlaylistIndex() const {
  const auto gate = m_sourceGate;
  std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
  if (!lk.owns_lock())
    return -1;
  if (!m_playlist)
    return -1;
  int curIdx = -1, nextIdx = -1;
  double filePos = 0.0, listPos = 0.0;
  m_playlist->playlistPosGet(curIdx, nextIdx, filePos, listPos);
  return curIdx;
}

void ChannelStrip::addPlaylistFiles(const QStringList &paths) {
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (!m_playlist || paths.isEmpty())
    return;
  for (const QString &p : paths) {
    if (p.isEmpty())
      continue;
    LItem *item = nullptr;
    m_playlist->playlistAdd(nullptr, p.toStdString(), "", -1, &item);
    m_spec.playlistFiles.append(p);
  }
}

void ChannelStrip::removePlaylistItem(int index) {
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (!m_playlist || index < 0 || index >= m_spec.playlistFiles.size())
    return;
  m_playlist->playlistRemoveByIndex(index, 1);
  m_spec.playlistFiles.removeAt(index);
}

void ChannelStrip::movePlaylistItem(int fromIndex, int delta) {
  const int toIndex = fromIndex + delta;
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (!m_playlist || fromIndex < 0 || fromIndex >= m_spec.playlistFiles.size() ||
      toIndex < 0 || toIndex >= m_spec.playlistFiles.size() || delta == 0)
    return;
  m_playlist->playlistReorder(fromIndex, delta);
  m_spec.playlistFiles.move(fromIndex, toIndex);
}

void ChannelStrip::updateTally(bool onProgram, bool onPreview) {
  if (m_spec.type != InputType::NetworkCapture || m_spec.networkSubMode != 0)
    return;
  const auto gate = m_sourceGate;
  const auto alive = m_sourceAlive;
  std::unique_lock<std::mutex> lk(*gate, std::try_to_lock);
  if (lk.owns_lock()) {
    if (m_live) {
      m_live->setTally(onProgram, onPreview);
    }
    return;
  }
  LLive *livePtr = m_live;
  if (!livePtr)
    return;
  enqueueChannelBackgroundTask([gate, alive, livePtr, onProgram, onPreview]() {
    std::lock_guard<std::mutex> taskLk(*gate);
    if (alive && !alive->load())
      return;
    livePtr->setTally(onProgram, onPreview);
  });
}

void ChannelStrip::setVtpStreamTier(const QString &tier) {
  m_spec.vtpTier = tier;
  const auto gate = m_sourceGate;
  std::lock_guard<std::mutex> lk(*gate);
  if (m_live) {
    m_live->setProps("vtp_tier", tier.toStdString());
  }
}

void ChannelStrip::pollLiveDiscovery() {
  if (!m_live || !m_liveNeedsDiscoveryBind || !m_liveNeedsDiscoveryBind->load())
    return;

  // Throttle network discovery rebind checks to once per second (~10 x 100ms)
  // and run the network-only LLive probe + rebind on the background pool so
  // network mDNS discovery or Stop()/Start() never stalls the UI thread.
  if (++m_liveDiscoveryPollTick < 10)
    return;
  m_liveDiscoveryPollTick = 0;

  if (!m_discoveryTaskBusy || m_discoveryTaskBusy->exchange(true))
    return;

  const bool isNetCap = (m_spec.type == InputType::NetworkCapture);
  const bool wantVtp =
      (isNetCap && m_spec.networkSubMode == 0) ||
      (!isNetCap &&
       m_spec.deviceName.contains(QStringLiteral("VTP"), Qt::CaseInsensitive));
  const bool wantNdi =
      (isNetCap && m_spec.networkSubMode == 1) ||
      (!isNetCap &&
       m_spec.deviceName.contains(QStringLiteral("NDI"), Qt::CaseInsensitive));
  if (!wantVtp && !wantNdi) {
    *m_liveNeedsDiscoveryBind = false;
    *m_discoveryTaskBusy = false;
    return;
  }

  const auto gate = m_sourceGate;
  const auto alive = m_sourceAlive;
  const auto liveNeedsBind = m_liveNeedsDiscoveryBind;
  const auto busy = m_discoveryTaskBusy;
  LLive *livePtr = m_live;
  const InputCreationSpec specCopy = m_spec;

  enqueueChannelBackgroundTask(
      [gate, alive, liveNeedsBind, busy, livePtr, specCopy, wantVtp, wantNdi]() {
        struct BusyReset {
          std::shared_ptr<std::atomic<bool>> flag;
          ~BusyReset() {
            if (flag)
              *flag = false;
          }
        } reset{busy};

        if (!*alive || !liveNeedsBind->load())
          return;

        LLive probe;
        probe.setProps("decklink", "false");
        probe.setProps("usb", "false");
        probe.setProps("desktop", "false");
        probe.setProps("test", "false");
        probe.setProps("vtp", wantVtp ? "true" : "false");
        probe.setProps("ndi", wantNdi ? "true" : "false");

        const int probeDevIdx =
            resolveLiveDeviceIndex(&probe, specCopy.deviceName, 0);
        if (probeDevIdx < 0 || !*alive)
          return;

        bool matched = false;
        const int probeChIdx = resolveLiveChannelIndex(
            &probe, probeDevIdx, specCopy.channelName, specCopy.channelIndex,
            true, &matched);
        if (!matched || probeChIdx < 0 || !*alive)
          return;

        std::lock_guard<std::mutex> lk(*gate);
        if (!*alive || !liveNeedsBind->load())
          return;

        *liveNeedsBind = false;
        livePtr->Stop();
        if (!*alive)
          return;
        const int liveDevIdx = resolveLiveDeviceIndex(
            livePtr, specCopy.deviceName, specCopy.deviceIndex);
        if (liveDevIdx >= 0 && *alive) {
          livePtr->DeviceSet(liveDevIdx);
          bool liveMatched = false;
          const int liveChIdx =
              resolveLiveChannelIndex(livePtr, liveDevIdx, specCopy.channelName,
                                      probeChIdx, true, &liveMatched);
          if (liveChIdx >= 0 && *alive) {
            livePtr->DeviceChannelSet(liveChIdx);
          }
        }
        if (*alive) {
          livePtr->Start();
        }
      });
}

bool ChannelStrip::hasActiveAudioDsp() const {
  return m_audioDsp.nrEnabled || m_audioDsp.gateEnabled ||
         m_audioDsp.compEnabled ||
         (m_audioDsp.eqEnabled &&
          (m_audioDsp.highpassHz > 0 || m_audioDsp.bassDb != 0 ||
           m_audioDsp.midDb != 0 || m_audioDsp.trebleDb != 0));
}

void ChannelStrip::setAudioChannelCount(int chCount) {
  if (m_audioChannels == chCount)
    return;

  m_audioChannels = chCount;
  m_spec.audioChannels = chCount;
  const audioFormatProps af =
      (chCount <= 0) ? audioFormatProps{aF::Disabled, 0, 0, 0}
                     : makeAudioFormatProps(audioFormatForChannels(chCount));

  bool needsFilterRebuild = false;
  {
    const auto gate = m_sourceGate;
    std::lock_guard<std::mutex> lk(*gate);
    if (m_live) {
      m_live->setAudioFormat(af);
    }
    if (m_audioSource) {
      m_audioSource->setAudioFormat(af);
    }
    if (m_file) {
      m_file->setAudioFormat(af);
    }
    if (m_playlist) {
      m_playlist->setAudioFormat(af);
    }
    if (m_streamPlay) {
      m_streamPlay->setAudioFormat(af);
    }
    if (m_audioFilter) {
      if (chCount > 0 && m_rawSource) {
        if (m_audioFilter->getSource() != m_rawSource) {
          m_audioFilter->setSource(m_rawSource);
          needsFilterRebuild = true;
        }
      } else if (chCount <= 0) {
        m_audioFilter->setSource(nullptr);
      }
    }
  }
  if (needsFilterRebuild) {
    rebuildAudioFilter();
  }
}

void ChannelStrip::setPairLinked(int pairIdx, bool linked) {
  if (pairIdx < 0 || pairIdx >= 8)
    return;
  m_pairLinked[pairIdx] = linked;
  if (linked) {
    const int chA = 2 * pairIdx;
    const int chB = 2 * pairIdx + 1;
    m_chGains[chB] = m_chGains[chA];
    m_chMutes[chB] = m_chMutes[chA];
    if (m_chMainSend[chA] || m_chMainSend[chB]) {
      setChannelMainSend(chA, true);
      setChannelMainSend(chB, true);
    }
  }
}

void ChannelStrip::setChannelMainSend(int srcCh, bool enabled) {
  if (srcCh < 0 || srcCh >= 16)
    return;
  m_chMainSend[srcCh] = enabled;
  if (enabled) {
    // Engaging M clears all individual 1..16 (0..15) routes on this channel
    m_audioRoutes.erase(
        std::remove_if(m_audioRoutes.begin(), m_audioRoutes.end(),
                       [srcCh](const std::pair<int, int> &r) {
                         return r.first == srcCh;
                       }),
        m_audioRoutes.end());
  }
}

bool ChannelStrip::hasAudioRoute(int srcCh, int dstCh) const {
  return std::find(m_audioRoutes.begin(), m_audioRoutes.end(),
                   std::make_pair(srcCh, dstCh)) != m_audioRoutes.end();
}

bool ChannelStrip::hasEffectiveAudioRoute(int srcCh, int dstCh,
                                          int masterChannels) const {
  if (srcCh >= 0 && srcCh < 16 && m_chMainSend[srcCh]) {
    const int dstMax = std::clamp(masterChannels > 0 ? masterChannels : 2, 1, 16);
    const int mainTarget = ((srcCh % 2) == 0) ? 0 : std::min(1, dstMax - 1);
    if (dstCh == mainTarget)
      return true;
  }
  return hasAudioRoute(srcCh, dstCh);
}

bool ChannelStrip::hasAnyRouteForSource(int srcCh, int masterChannels) const {
  if (srcCh >= 0 && srcCh < 16 && m_chMainSend[srcCh])
    return true;
  const int dstMax = std::clamp(masterChannels > 0 ? masterChannels : 2, 2, 16);
  for (const auto &rt : m_audioRoutes) {
    if (rt.first == srcCh && rt.second >= 0 && rt.second < dstMax)
      return true;
  }
  return false;
}

QString ChannelStrip::routeSummaryForSource(int srcCh,
                                            int masterChannels) const {
  const int dstMax = std::clamp(masterChannels > 0 ? masterChannels : 2, 2, 16);
  std::vector<int> dsts;
  for (const auto &rt : m_audioRoutes) {
    if (rt.first == srcCh && rt.second >= 0 && rt.second < dstMax) {
      if (std::find(dsts.begin(), dsts.end(), rt.second + 1) == dsts.end())
        dsts.push_back(rt.second + 1);
    }
  }
  if (dsts.empty())
    return QStringLiteral("--");
  std::sort(dsts.begin(), dsts.end());
  if (dsts.size() == 1)
    return QString::number(dsts[0]);
  if (dsts.size() == 2)
    return QString("%1,%2").arg(dsts[0]).arg(dsts[1]);
  // Check if contiguous range (e.g. 1-4)
  if (dsts.back() - dsts.front() == static_cast<int>(dsts.size()) - 1)
    return QString("%1-%2").arg(dsts.front()).arg(dsts.back());
  return QString("%1,%2+").arg(dsts[0]).arg(dsts[1]);
}

void ChannelStrip::setAudioRoute(int srcCh, int dstCh, bool enabled) {
  if (enabled && srcCh >= 0 && srcCh < 16) {
    // Selecting any individual output 1..16 disengages M on this channel
    m_chMainSend[srcCh] = false;
  }
  const auto pair = std::make_pair(srcCh, dstCh);
  auto it = std::find(m_audioRoutes.begin(), m_audioRoutes.end(), pair);
  if (enabled && it == m_audioRoutes.end()) {
    m_audioRoutes.push_back(pair);
  } else if (!enabled && it != m_audioRoutes.end()) {
    m_audioRoutes.erase(it);
  }
}

void ChannelStrip::clearAudioRoutes() {
  m_chMainSend.fill(false);
  m_audioRoutes.clear();
}

void ChannelStrip::clearAudioRoutesForSource(int srcCh) {
  if (srcCh >= 0 && srcCh < 16)
    m_chMainSend[srcCh] = false;
  m_audioRoutes.erase(std::remove_if(m_audioRoutes.begin(), m_audioRoutes.end(),
                                     [srcCh](const std::pair<int, int> &r) {
                                       return r.first == srcCh;
                                     }),
                      m_audioRoutes.end());
}

void ChannelStrip::resetDefaultAudioRoutes(int masterChannels) {
  Q_UNUSED(masterChannels);
  m_audioRoutes.clear();
  m_chMainSend.fill(false);
  const int srcMax =
      std::clamp(m_audioChannels > 0 ? m_audioChannels : 2, 2, 16);

  // Default: ch 1-2 routed to MAIN, ch 3-16 unrouted
  m_chMainSend[0] = true;
  if (srcMax >= 2) {
    m_chMainSend[1] = true;
  }
}

void ChannelStrip::setAudioDsp(const AudioDspConfig &dsp) {
  m_audioDsp = dsp;
  rebuildAudioFilter();
}

void ChannelStrip::rebuildAudioFilter() {
  if (!m_audioFilter)
    return;

  LNoiseReductionProps nrProps;
  nrProps.amountDb = static_cast<float>(std::clamp(m_audioDsp.nrAmountDb, 1, 97));
  nrProps.noiseFloorDb =
      static_cast<float>(std::clamp(m_audioDsp.nrFloorDb, -80, -20));
  m_audioFilter->updateFilter(nrProps);
  m_audioFilter->setProps("noise_reduction", m_audioDsp.nrEnabled);

  const int closeDb = std::clamp(m_audioDsp.gateThresholdDb, -80, -5);
  const int openDb = std::clamp(m_audioDsp.gateOpenThresholdDb, closeDb, 0);
  const int holdMs = std::clamp(m_audioDsp.gateHoldMs, 0, 1000);
  LNoiseGateProps gateProps;
  gateProps.thresholdDb = static_cast<float>(closeDb);
  gateProps.openThresholdDb = static_cast<float>(openDb);
  gateProps.rangeDb = (openDb > closeDb) ? -96.0f : -60.0f;
  gateProps.holdMs = static_cast<float>(holdMs);
  m_audioFilter->updateFilter(gateProps);
  m_audioFilter->setProps("noise_gate", m_audioDsp.gateEnabled);

  LCompressorProps compProps;
  compProps.thresholdDb = static_cast<float>(m_audioDsp.compThresholdDb);
  compProps.ratio = static_cast<float>(std::max(1, m_audioDsp.compRatio));
  m_audioFilter->updateFilter(compProps);
  m_audioFilter->setProps("compressor", m_audioDsp.compEnabled);

  LEqProps eqProps;
  eqProps.highpassHz = static_cast<float>(std::max(0, m_audioDsp.highpassHz));
  eqProps.lowDb = static_cast<float>(m_audioDsp.bassDb);
  eqProps.midDb = static_cast<float>(m_audioDsp.midDb);
  eqProps.highDb = static_cast<float>(m_audioDsp.trebleDb);
  m_audioFilter->updateFilter(eqProps);
  m_audioFilter->setProps("eq", m_audioDsp.eqEnabled);
}

void ChannelStrip::setSubLayers(
    const std::vector<SceneSubLayer> &layers,
    const std::vector<ResolvedSceneSource> &resolvedSources,
    int animateDurationMs) {
  if (!isScene())
    return;
  m_subLayers = layers;
  rebuildSceneComposition(resolvedSources, animateDurationMs);
}

void ChannelStrip::rebuildSceneComposition(
    const std::vector<ResolvedSceneSource> &resolvedSources,
    int animateDurationMs) {
  if (!isScene() || !m_sceneMixer)
    return;

  const videoProps vp = getVideoProps(m_masterVf.setVideoFormat);
  const float baseW = vp.width > 0 ? static_cast<float>(vp.width) : 1920.0f;
  const float baseH = vp.height > 0 ? static_cast<float>(vp.height) : 1080.0f;

  std::vector<std::string> keepIds;
  for (size_t i = 0; i < m_subLayers.size(); ++i) {
    const auto &sl = m_subLayers[i];
    keepIds.push_back(sl.layerId.isEmpty() ? ("sub_" + std::to_string(i + 1))
                                           : sl.layerId.toStdString());
  }

  std::vector<std::string> staleIds;
  for (int idx = 0; idx < m_sceneMixer->getLayerCount(); ++idx) {
    if (LLayerItem *it = m_sceneMixer->getLayerByIndex(idx)) {
      if (std::find(keepIds.begin(), keepIds.end(), it->layerID) ==
          keepIds.end()) {
        staleIds.push_back(it->layerID);
      }
    }
  }
  for (const auto &sid : staleIds) {
    m_sceneMixer->removeLayer(sid);
    m_sceneLayerImagePaths.erase(sid);
  }

  auto findResolved = [&](const QString &chId) -> const ResolvedSceneSource * {
    for (const auto &p : resolvedSources) {
      if (p.channelId == chId)
        return &p;
    }
    return nullptr;
  };

  for (size_t i = 0; i < m_subLayers.size(); ++i) {
    const auto &sl = m_subLayers[i];
    const std::string lid = sl.layerId.isEmpty()
                                ? ("sub_" + std::to_string(i + 1))
                                : sl.layerId.toStdString();
    const int zIdx = sl.zIndex > 0 ? sl.zIndex : static_cast<int>(i + 1);
    const ResolvedSceneSource *rs =
        sl.sourceChannelId.isEmpty() ? nullptr : findResolved(sl.sourceChannelId);
    const QString effImagePath =
        !sl.imagePath.isEmpty()
            ? sl.imagePath
            : (rs ? rs->directImagePath : QString());

    if (!effImagePath.isEmpty()) {
      int imgW = 0;
      int imgH = 0;
      probeImageSize(effImagePath, imgW, imgH);
      const float lSrcW = (imgW > 0) ? static_cast<float>(imgW) : baseW;
      const float lSrcH = (imgH > 0) ? static_cast<float>(imgH) : baseH;
      const float cropPxL = std::clamp(sl.cropLeft, 0.0f, 0.9f) * lSrcW;
      const float cropPxR = std::clamp(sl.cropRight, 0.0f, 0.9f) * lSrcW;
      const float cropPxT = std::clamp(sl.cropTop, 0.0f, 0.9f) * lSrcH;
      const float cropPxB = std::clamp(sl.cropBottom, 0.0f, 0.9f) * lSrcH;
      const float mixerPosY = baseH - sl.posY - sl.height;

      LLayerItem *existing = m_sceneMixer->getLayer(lid);
      auto pathIt = m_sceneLayerImagePaths.find(lid);
      const std::string newBorderColor = sl.borderColor.toStdString();
      const bool sameLoadedImage =
          (existing != nullptr && existing->pObj == nullptr &&
           pathIt != m_sceneLayerImagePaths.end() &&
           pathIt->second == effImagePath &&
           existing->borderColor == newBorderColor);

      if (!sameLoadedImage) {
        if (existing) {
          m_sceneMixer->removeLayer(lid);
        }
        LLayerItem *item = m_sceneMixer->addImage(
            lid, effImagePath.toStdString(), zIdx, sl.posX, mixerPosY, sl.alpha,
            sl.width, sl.height, cropPxT, cropPxB, cropPxL, cropPxR,
            sl.borderSize, newBorderColor);
        if (item) {
          item->refCanvasW = static_cast<int>(baseW);
          item->refCanvasH = static_cast<int>(baseH);
        }
        m_sceneMixer->setLayerBorderRadius(lid, sl.borderRadius);
        m_sceneLayerImagePaths[lid] = effImagePath;
      } else {
        existing->zIndex = zIdx;
        existing->borderSize = sl.borderSize;
        existing->refCanvasW = static_cast<int>(baseW);
        existing->refCanvasH = static_cast<int>(baseH);
        m_sceneMixer->setLayerBorderRadius(lid, sl.borderRadius);
        m_sceneMixer->updateLayer(lid, sl.posX, mixerPosY, sl.width, sl.height,
                                  sl.alpha, cropPxT, cropPxB, cropPxL, cropPxR,
                                  std::max(0, animateDurationMs));
      }
      continue;
    }

    m_sceneLayerImagePaths.erase(lid);
    LObject *srcObj = rs ? rs->object : nullptr;
    if (!srcObj) {
      if (m_sceneMixer->getLayer(lid)) {
        m_sceneMixer->removeLayer(lid);
      }
      continue;
    }

    float lSrcW = (srcObj->getWidth() > 0)
                      ? static_cast<float>(srcObj->getWidth())
                      : baseW;
    float lSrcH = (srcObj->getHeight() > 0)
                      ? static_cast<float>(srcObj->getHeight())
                      : baseH;
    if (lSrcW <= 0.0f)
      lSrcW = baseW;
    if (lSrcH <= 0.0f)
      lSrcH = baseH;

    const float cropPxL = std::clamp(sl.cropLeft, 0.0f, 0.9f) * lSrcW;
    const float cropPxR = std::clamp(sl.cropRight, 0.0f, 0.9f) * lSrcW;
    const float cropPxT = std::clamp(sl.cropTop, 0.0f, 0.9f) * lSrcH;
    const float cropPxB = std::clamp(sl.cropBottom, 0.0f, 0.9f) * lSrcH;
    const float mixerPosY = baseH - sl.posY - sl.height;

    const std::string newBorderColor = sl.borderColor.toStdString();
    LLayerItem *existing = m_sceneMixer->getLayer(lid);
    if (existing && (existing->pObj != srcObj || existing->borderColor != newBorderColor)) {
      m_sceneMixer->removeLayer(lid);
      existing = nullptr;
    }
    if (existing && animateDurationMs > 0) {
      existing->zIndex = zIdx;
      existing->borderSize = sl.borderSize;
      m_sceneMixer->setLayerBorderRadius(lid, sl.borderRadius);
      m_sceneMixer->updateLayer(lid, sl.posX, mixerPosY, sl.width, sl.height,
                                sl.alpha, cropPxT, cropPxB, cropPxL, cropPxR,
                                animateDurationMs);
    } else {
      LLayerItem *item = m_sceneMixer->addLayer(
          lid, srcObj, zIdx, sl.posX, mixerPosY, sl.alpha, sl.width, sl.height,
          cropPxT, cropPxB, cropPxL, cropPxR, sl.borderSize,
          newBorderColor, false, 0);
      if (item) {
        item->refCanvasW = static_cast<int>(baseW);
        item->refCanvasH = static_cast<int>(baseH);
      }
      m_sceneMixer->setLayerBorderRadius(lid, sl.borderRadius);
    }
  }
}

void ChannelStrip::clearSubLayers() {
  m_subLayers.clear();
  rebuildSceneComposition({}, 0);
}

QJsonObject ChannelStrip::toJson() const {
  QJsonObject o;
  o["id"] = m_id;
  o["type"] = static_cast<int>(m_spec.type);
  o["name"] = m_spec.name;
  o["device_index"] = m_spec.deviceIndex;
  o["channel_index"] = m_spec.channelIndex;
  o["format_index"] = m_spec.formatIndex;
  o["device_name"] = m_spec.deviceName;
  o["channel_name"] = m_spec.channelName;
  o["network_sub_mode"] = m_spec.networkSubMode;
  o["vtp_tier"] = m_spec.vtpTier;
  o["vtp_transport"] = m_spec.vtpTransport;
  o["vtp_auto_reconnect"] = m_spec.vtpAutoReconnect;
  o["ndi_low_bw"] = m_spec.ndiLowBandwidth;
  o["file_path"] = m_spec.filePath;
  o["loop"] = m_spec.loop;
  o["deinterlace"] = m_spec.deinterlace;
  o["audio_track_index"] = m_spec.audioTrackIndex;
  o["image_scale_mode"] = m_spec.imageScaleMode;

  QJsonArray plArr;
  for (const QString &f : m_spec.playlistFiles)
    plArr.append(f);
  o["playlist_files"] = plArr;

  o["stream_protocol"] = m_spec.streamProtocol;
  o["stream_url"] = m_spec.streamUrl;
  o["low_latency"] = m_spec.lowLatency;
  o["srt_latency_ms"] = m_spec.srtLatencyMs;
  o["srt_passphrase"] = m_spec.srtPassphrase;
  o["srt_stream_id"] = m_spec.srtStreamId;
  o["rtsp_transport"] = m_spec.rtspTransport;
  o["buffer_mb"] = m_spec.bufferMb;

  o["audio_input_sub_mode"] = m_spec.audioInputSubMode;
  o["audio_channels"] = m_audioChannels;
  o["empty_gfx"] = m_spec.emptyGfx;
  o["cg_preset_index"] = m_spec.cgPresetIndex;
  o["matte_bars_mode"] = m_spec.matteBarsMode;
  o["solid_color_hex"] = m_spec.solidColorHex;

  o["auto_play_pgm"] = m_autoPlayOnPgm;
  o["auto_restart_pgm"] = m_autoRestartOnPgm;
  o["auto_pause_off"] = m_autoPauseOffPgm;
  o["mirror"] = m_mirrorHoriz;
  o["card_collapsed"] = m_cardCollapsed;
  o["card_minimized"] = m_cardMinimized;

  if (m_spec.type == InputType::Gfx && m_gfxData.isLoaded()) {
    o["gfx_state"] = m_gfxData.rawJson();
  }
  if (m_spec.type == InputType::Cg) {
    o["cg_bundle_b64"] = QString::fromLatin1(m_cgData.toPackageBytes().toBase64());
    o["cg_timer_sec"] = currentCgTimerSeconds();
  }

  if (isScene()) {
    QJsonArray layersArr;
    for (const auto &sl : m_subLayers) {
      QJsonObject lo;
      lo["layer_id"] = sl.layerId;
      lo["source_id"] = sl.sourceChannelId;
      if (!sl.imagePath.isEmpty())
        lo["image_path"] = sl.imagePath;
      lo["x"] = static_cast<double>(sl.posX);
      lo["y"] = static_cast<double>(sl.posY);
      lo["w"] = static_cast<double>(sl.width);
      lo["h"] = static_cast<double>(sl.height);
      lo["crop_l"] = static_cast<double>(sl.cropLeft);
      lo["crop_r"] = static_cast<double>(sl.cropRight);
      lo["crop_t"] = static_cast<double>(sl.cropTop);
      lo["crop_b"] = static_cast<double>(sl.cropBottom);
      lo["alpha"] = sl.alpha;
      lo["border_size"] = sl.borderSize;
      lo["border_radius"] = sl.borderRadius;
      lo["border_color"] = sl.borderColor;
      lo["z_index"] = sl.zIndex;
      layersArr.append(lo);
    }
    o["sub_layers"] = layersArr;
  }

  if (supportsOverlayTransform()) {
    QJsonObject ot;
    ot["x"] = static_cast<double>(m_overlayTransform.posX);
    ot["y"] = static_cast<double>(m_overlayTransform.posY);
    ot["w"] = static_cast<double>(m_overlayTransform.width);
    ot["h"] = static_cast<double>(m_overlayTransform.height);
    ot["crop_l"] = static_cast<double>(m_overlayTransform.cropLeft);
    ot["crop_t"] = static_cast<double>(m_overlayTransform.cropTop);
    ot["crop_r"] = static_cast<double>(m_overlayTransform.cropRight);
    ot["crop_b"] = static_cast<double>(m_overlayTransform.cropBottom);
    ot["border_size"] = m_overlayTransform.borderSize;
    ot["border_color"] = m_overlayTransform.borderColor;
    ot["border_radius"] = m_overlayTransform.borderRadius;
    o["overlay_transform"] = ot;
  }

  o["audio_mode"] = static_cast<int>(m_audioMode);
  o["gain"] = m_userGain;
  o["delay_ms"] = m_userDelayMs;

  QJsonArray chGainArr, chMuteArr, chMainArr, pairLinkArr;
  for (int i = 0; i < 16; ++i) {
    chGainArr.append(m_chGains[i]);
    chMuteArr.append(m_chMutes[i]);
    chMainArr.append(m_chMainSend[i]);
  }
  for (int p = 0; p < 8; ++p) {
    pairLinkArr.append(m_pairLinked[p]);
  }
  o["ch_gains"] = chGainArr;
  o["ch_mutes"] = chMuteArr;
  o["ch_main_send"] = chMainArr;
  o["pair_linked"] = pairLinkArr;
  o["routes_explicit"] = true;

  QJsonArray routesArr;
  for (const auto &rt : m_audioRoutes) {
    QJsonObject ro;
    ro["src"] = rt.first;
    ro["dst"] = rt.second;
    routesArr.append(ro);
  }
  o["audio_routes"] = routesArr;

  QJsonObject dsp;
  dsp["nr"] = m_audioDsp.nrEnabled;
  dsp["nr_amount_db"] = m_audioDsp.nrAmountDb;
  dsp["nr_floor_db"] = m_audioDsp.nrFloorDb;
  dsp["gate"] = m_audioDsp.gateEnabled;
  dsp["gate_db"] = m_audioDsp.gateThresholdDb;
  dsp["gate_open_db"] = m_audioDsp.gateOpenThresholdDb;
  dsp["gate_hold_ms"] = m_audioDsp.gateHoldMs;
  dsp["comp"] = m_audioDsp.compEnabled;
  dsp["comp_db"] = m_audioDsp.compThresholdDb;
  dsp["comp_ratio"] = m_audioDsp.compRatio;
  dsp["eq"] = m_audioDsp.eqEnabled;
  dsp["hp_hz"] = m_audioDsp.highpassHz;
  dsp["bass_db"] = m_audioDsp.bassDb;
  dsp["mid_db"] = m_audioDsp.midDb;
  dsp["treble_db"] = m_audioDsp.trebleDb;
  o["audio_dsp"] = dsp;

  if (m_color) {
    QJsonObject col;
    col["enabled"] = m_colorGradingEnabled;
    col["brightness"] = static_cast<double>(m_color->getBrightness());
    col["contrast"] = static_cast<double>(m_color->getContrast());
    col["saturation"] = static_cast<double>(m_color->getSaturation());
    col["gamma"] = static_cast<double>(m_color->getGamma());
    col["exposure"] = static_cast<double>(m_color->getExposure());
    col["temperature"] = static_cast<double>(m_color->getTemperature());
    col["tint"] = static_cast<double>(m_color->getTint());
    col["hue"] = static_cast<double>(m_color->getHue());
    col["red"] = static_cast<double>(m_color->getRed());
    col["green"] = static_cast<double>(m_color->getGreen());
    col["blue"] = static_cast<double>(m_color->getBlue());
    float liftR = 0.0f, liftG = 0.0f, liftB = 0.0f;
    m_color->getLift(liftR, liftG, liftB);
    col["lift_r"] = static_cast<double>(liftR);
    col["lift_g"] = static_cast<double>(liftG);
    col["lift_b"] = static_cast<double>(liftB);
    float gmR = 1.0f, gmG = 1.0f, gmB = 1.0f;
    m_color->getGammaRGB(gmR, gmG, gmB);
    col["gamma_r"] = static_cast<double>(gmR);
    col["gamma_g"] = static_cast<double>(gmG);
    col["gamma_b"] = static_cast<double>(gmB);
    col["lut_path"] = QString::fromStdString(m_color->getProps("lut_path"));
    col["lut_mix"] = static_cast<double>(m_color->getLUTMix());
    col["chroma_key"] = m_color->isChromaKeyEnabled();
    float cr = 0.0f, cg = 1.0f, cb = 0.0f;
    m_color->getChromaKeyColor(cr, cg, cb);
    const QColor ckCol(std::clamp(static_cast<int>(std::lround(cr * 255.0f)), 0, 255),
                       std::clamp(static_cast<int>(std::lround(cg * 255.0f)), 0, 255),
                       std::clamp(static_cast<int>(std::lround(cb * 255.0f)), 0, 255));
    col["chroma_color"] = ckCol.name(QColor::HexRgb).toUpper();
    col["chroma_similarity"] =
        static_cast<double>(m_color->getChromaKeySimilarity());
    col["chroma_smoothness"] =
        static_cast<double>(m_color->getChromaKeySmoothness());
    col["chroma_spill"] = static_cast<double>(m_color->getChromaKeySpill());
    col["luma_key"] = m_color->isLumaKeyEnabled();
    float lmin = 0.0f, lmax = 0.1f;
    m_color->getLumaKeyRange(lmin, lmax);
    col["luma_min"] = static_cast<double>(lmin);
    col["luma_max"] = static_cast<double>(lmax);
    col["luma_softness"] = static_cast<double>(m_color->getLumaKeySoftness());
    col["luma_invert"] = m_color->isLumaKeyInvert();
    o["color"] = col;
  }

  return o;
}

InputCreationSpec ChannelStrip::specFromJson(const QJsonObject &o) {
  InputCreationSpec s;
  const int rawType = std::clamp(o.value("type").toInt(0), 0, 10);
  s.type = static_cast<InputType>(rawType);
  if (rawType == 8 && !o.contains("matte_bars_mode") &&
      o.contains("scene_color_mode")) {
    const int legacyScm = o.value("scene_color_mode").toInt(0);
    if (legacyScm == 1 || legacyScm == 2) {
      s.type = InputType::MatteBars;
      s.matteBarsMode = legacyScm - 1;
    }
  }
  s.name = o.value("name").toString("Input");
  s.deviceIndex = o.value("device_index").toInt(0);
  s.channelIndex = o.value("channel_index").toInt(0);
  s.formatIndex = o.value("format_index").toInt(0);
  s.deviceName = o.value("device_name").toString();
  s.channelName = o.value("channel_name").toString();
  s.networkSubMode = o.value("network_sub_mode").toInt(0);
  s.vtpTier = o.value("vtp_tier").toString("full");
  s.vtpTransport = o.value("vtp_transport").toString("tcp");
  s.vtpAutoReconnect = o.value("vtp_auto_reconnect").toBool(true);
  s.ndiLowBandwidth = o.value("ndi_low_bw").toBool(false);
  s.filePath = o.value("file_path").toString();
  s.loop = o.value("loop").toBool(true);
  s.deinterlace = o.value("deinterlace").toBool(true);
  s.audioTrackIndex = o.value("audio_track_index").toInt(0);
  s.imageScaleMode = o.value("image_scale_mode").toInt(1);

  for (const QJsonValue &v : o.value("playlist_files").toArray())
    s.playlistFiles.append(v.toString());

  s.streamProtocol = o.value("stream_protocol").toString("srt");
  s.streamUrl = o.value("stream_url").toString();
  s.lowLatency = o.value("low_latency").toBool(true);
  s.srtLatencyMs = o.value("srt_latency_ms").toInt(200);
  s.srtPassphrase = o.value("srt_passphrase").toString();
  s.srtStreamId = o.value("srt_stream_id").toString();
  s.rtspTransport = o.value("rtsp_transport").toString("tcp");
  s.bufferMb = o.value("buffer_mb").toInt(3);

  s.audioInputSubMode = o.value("audio_input_sub_mode").toInt(0);
  s.audioChannels = o.value("audio_channels").toInt(2);
  s.emptyGfx = o.value("empty_gfx").toBool(false);
  s.cgPresetIndex = std::clamp(o.value("cg_preset_index").toInt(1), 0, 4);
  if (o.contains("matte_bars_mode")) {
    s.matteBarsMode = std::clamp(o.value("matte_bars_mode").toInt(0), 0, 1);
  }
  s.solidColorHex = o.value("solid_color_hex").toString("#000000");
  return s;
}

void ChannelStrip::restoreSettingsFromJson(const QJsonObject &o) {
  m_autoPlayOnPgm = o.value("auto_play_pgm").toBool(true);
  m_autoRestartOnPgm = o.value("auto_restart_pgm").toBool(false);
  m_autoPauseOffPgm = o.value("auto_pause_off").toBool(true);
  m_mirrorHoriz = o.value("mirror").toBool(false);
  m_cardCollapsed = o.value("card_collapsed").toBool(false);
  m_cardMinimized = o.value("card_minimized").toBool(false);
  setMirrored(m_mirrorHoriz);
  setDeinterlace(m_spec.deinterlace);

  if (m_spec.type == InputType::Gfx && o.contains("gfx_state") && m_character) {
    m_gfxData.loadFromJson(o.value("gfx_state").toObject(), m_spec.filePath);
    m_gfxData.applyToCharacter(m_character, m_masterVf, false);
  }
  if (m_spec.type == InputType::Cg && o.contains("cg_bundle_b64") && m_character) {
    const QByteArray pkg = QByteArray::fromBase64(o.value("cg_bundle_b64").toString().toLatin1());
    if (m_cgData.deserializeFromPackageBytes(pkg, m_spec.filePath)) {
      m_cgTimerRunning = false;
      m_cgTimerBaseSec = o.value("cg_timer_sec").toInt(m_cgData.primaryTimerInitialSeconds());
      m_lastCgDynamicStrings.clear();
      m_cgData.applyToCharacter(m_character, clampCgVideoFormat(m_masterVf), m_cgTimerBaseSec, false, false);
      m_character->startPlayback();
    }
  }

  m_subLayers.clear();
  if (isScene()) {
    for (const QJsonValue &lv : o.value("sub_layers").toArray()) {
      const QJsonObject lo = lv.toObject();
      SceneSubLayer sl;
      sl.layerId = lo.value("layer_id").toString();
      sl.sourceChannelId = lo.value("source_id").toString();
      sl.imagePath = lo.value("image_path").toString();
      sl.posX = static_cast<float>(lo.value("x").toDouble(0.0));
      sl.posY = static_cast<float>(lo.value("y").toDouble(0.0));
      sl.width = static_cast<float>(lo.value("w").toDouble(640.0));
      sl.height = static_cast<float>(lo.value("h").toDouble(360.0));
      sl.cropLeft = static_cast<float>(lo.value("crop_l").toDouble(0.0));
      sl.cropRight = static_cast<float>(lo.value("crop_r").toDouble(0.0));
      sl.cropTop = static_cast<float>(lo.value("crop_t").toDouble(0.0));
      sl.cropBottom = static_cast<float>(lo.value("crop_b").toDouble(0.0));
      sl.alpha = lo.value("alpha").toInt(255);
      sl.borderSize = lo.value("border_size").toInt(0);
      sl.borderRadius = lo.value("border_radius").toInt(0);
      sl.borderColor = lo.value("border_color").toString("#FFFFFF");
      sl.zIndex = lo.value("z_index").toInt(1);
      m_subLayers.push_back(sl);
    }
  }

  if (o.contains("overlay_transform") && o.value("overlay_transform").isObject()) {
    const QJsonObject ot = o.value("overlay_transform").toObject();
    m_overlayTransform.posX = std::clamp(static_cast<float>(ot.value("x").toDouble(0.0)), 0.0f, 1.0f);
    m_overlayTransform.posY = std::clamp(static_cast<float>(ot.value("y").toDouble(0.0)), 0.0f, 1.0f);
    m_overlayTransform.width = std::clamp(static_cast<float>(ot.value("w").toDouble(1.0)), 0.02f, 1.0f);
    m_overlayTransform.height = std::clamp(static_cast<float>(ot.value("h").toDouble(1.0)), 0.02f, 1.0f);
    m_overlayTransform.cropLeft = std::clamp(static_cast<float>(ot.value("crop_l").toDouble(0.0)), 0.0f, 0.9f);
    m_overlayTransform.cropTop = std::clamp(static_cast<float>(ot.value("crop_t").toDouble(0.0)), 0.0f, 0.9f);
    m_overlayTransform.cropRight = std::clamp(static_cast<float>(ot.value("crop_r").toDouble(0.0)), 0.0f, 0.9f);
    m_overlayTransform.cropBottom = std::clamp(static_cast<float>(ot.value("crop_b").toDouble(0.0)), 0.0f, 0.9f);
    m_overlayTransform.borderSize = std::clamp(ot.value("border_size").toInt(0), 0, 30);
    m_overlayTransform.borderColor = ot.value("border_color").toString(QStringLiteral("#ffffff"));
    m_overlayTransform.borderRadius = std::clamp(ot.value("border_radius").toInt(0), 0, 50);
  } else {
    m_overlayTransform = OverlayTransform{};
  }

  if (o.contains("audio_mode")) {
    m_audioMode = static_cast<AudioActiveMode>(
        std::clamp(o.value("audio_mode").toInt(0), 0, 2));
  } else if (o.value("muted").toBool(false)) {
    m_audioMode = AudioActiveMode::Off;
  } else if (o.contains("afv") && !o.value("afv").toBool(true)) {
    m_audioMode = AudioActiveMode::On;
  } else {
    m_audioMode = AudioActiveMode::Apv;
  }
  m_userGain = o.value("gain").toInt(100);
  m_userDelayMs = o.value("delay_ms").toInt(0);

  const QJsonArray cg = o.value("ch_gains").toArray();
  for (int i = 0; i < std::min(16, static_cast<int>(cg.size())); ++i)
    m_chGains[i] = cg[i].toInt(100);
  const QJsonArray cm = o.value("ch_mutes").toArray();
  for (int i = 0; i < std::min(16, static_cast<int>(cm.size())); ++i)
    m_chMutes[i] = cm[i].toBool(false);

  if (o.contains("pair_linked")) {
    const QJsonArray pl = o.value("pair_linked").toArray();
    for (int p = 0; p < std::min(8, static_cast<int>(pl.size())); ++p)
      m_pairLinked[p] = pl[p].toBool(false);
  } else {
    m_pairLinked.fill(false);
    m_pairLinked[0] = defaultPairZeroLinkedForSpec(m_spec);
  }

  const int masterCh = m_masterAf.channels > 0
                           ? m_masterAf.channels
                           : getAudioProps(m_masterAf.setAudioFormat).channels;
  const bool hasExplicitRoutes = o.value("routes_explicit").toBool(false) ||
                                 o.value("custom_matrix").toBool(false);
  if (hasExplicitRoutes) {
    m_chMainSend.fill(false);
    if (o.contains("ch_main_send")) {
      const QJsonArray cms = o.value("ch_main_send").toArray();
      for (int i = 0; i < std::min(16, static_cast<int>(cms.size())); ++i)
        m_chMainSend[i] = cms[i].toBool(false);
    }
    m_audioRoutes.clear();
    for (const QJsonValue &rv : o.value("audio_routes").toArray()) {
      const QJsonObject ro = rv.toObject();
      m_audioRoutes.emplace_back(ro.value("src").toInt(0),
                                 ro.value("dst").toInt(0));
    }
  } else {
    resetDefaultAudioRoutes(masterCh > 0 ? masterCh : 2);
  }

  const QJsonObject dsp = o.value("audio_dsp").toObject();
  if (!dsp.isEmpty()) {
    m_audioDsp.nrEnabled = dsp.value("nr").toBool(false);
    m_audioDsp.nrAmountDb = dsp.value("nr_amount_db").toInt(12);
    m_audioDsp.nrFloorDb = dsp.value("nr_floor_db").toInt(-50);
    m_audioDsp.gateEnabled = dsp.value("gate").toBool(false);
    m_audioDsp.gateThresholdDb = dsp.value("gate_db").toInt(-32);
    m_audioDsp.gateOpenThresholdDb =
        dsp.value("gate_open_db").toInt(m_audioDsp.gateThresholdDb);
    m_audioDsp.gateHoldMs = dsp.value("gate_hold_ms").toInt(150);
    m_audioDsp.compEnabled = dsp.value("comp").toBool(false);
    m_audioDsp.compThresholdDb = dsp.value("comp_db").toInt(-18);
    m_audioDsp.compRatio = dsp.value("comp_ratio").toInt(4);
    m_audioDsp.eqEnabled = dsp.value("eq").toBool(false);
    m_audioDsp.highpassHz = dsp.value("hp_hz").toInt(0);
    m_audioDsp.bassDb = dsp.value("bass_db").toInt(0);
    m_audioDsp.midDb = dsp.value("mid_db").toInt(0);
    m_audioDsp.trebleDb = dsp.value("treble_db").toInt(0);
    rebuildAudioFilter();
  }

  const QJsonObject col = o.value("color").toObject();
  if (!col.isEmpty() && supportsColorAndKey()) {
    if (LColor *c = ensureColorProcessor()) {
      m_colorGradingEnabled = col.value("enabled").toBool(false);

      LColorGradingProps gp;
      gp.brightness = static_cast<float>(col.value("brightness").toDouble(0.0));
      gp.contrast = static_cast<float>(col.value("contrast").toDouble(1.0));
      gp.saturation = static_cast<float>(col.value("saturation").toDouble(1.0));
      gp.gamma = static_cast<float>(col.value("gamma").toDouble(1.0));
      gp.exposure = static_cast<float>(col.value("exposure").toDouble(0.0));
      gp.temperature = static_cast<float>(col.value("temperature").toDouble(0.0));
      gp.tint = static_cast<float>(col.value("tint").toDouble(0.0));
      gp.hue = static_cast<float>(col.value("hue").toDouble(0.0));
      gp.liftR = static_cast<float>(col.value("lift_r").toDouble(0.0));
      gp.liftG = static_cast<float>(col.value("lift_g").toDouble(0.0));
      gp.liftB = static_cast<float>(col.value("lift_b").toDouble(0.0));
      gp.gammaR = static_cast<float>(col.value("gamma_r").toDouble(1.0));
      gp.gammaG = static_cast<float>(col.value("gamma_g").toDouble(1.0));
      gp.gammaB = static_cast<float>(col.value("gamma_b").toDouble(1.0));
      gp.gainR = static_cast<float>(col.value("red").toDouble(1.0));
      gp.gainG = static_cast<float>(col.value("green").toDouble(1.0));
      gp.gainB = static_cast<float>(col.value("blue").toDouble(1.0));
      gp.lutMix = static_cast<float>(col.value("lut_mix").toDouble(1.0));
      c->updateProps(gp);

      const QString lutPath = col.value("lut_path").toString();
      if (!lutPath.isEmpty())
        c->loadLUT(lutPath.toStdString());
      else
        c->clearLUT();

      c->setProps("chroma_key", col.value("chroma_key").toBool(false));
      QColor ckCol(col.value("chroma_color").toString(QStringLiteral("#00FF00")).trimmed());
      if (!ckCol.isValid()) {
        ckCol = QColor(0, 255, 0);
      } else {
        ckCol = ckCol.toRgb();
      }
      LChromaKeyProps ck;
      ck.r = static_cast<float>(ckCol.red()) / 255.0f;
      ck.g = static_cast<float>(ckCol.green()) / 255.0f;
      ck.b = static_cast<float>(ckCol.blue()) / 255.0f;
      ck.similarity = static_cast<float>(col.value("chroma_similarity").toDouble(0.35));
      ck.smoothness = static_cast<float>(col.value("chroma_smoothness").toDouble(0.10));
      ck.spill = static_cast<float>(col.value("chroma_spill").toDouble(0.25));
      c->updateProps(ck);

      c->setProps("luma_key", col.value("luma_key").toBool(false));
      LLumaKeyProps lk;
      lk.minLuma = static_cast<float>(col.value("luma_min").toDouble(0.0));
      lk.maxLuma = static_cast<float>(col.value("luma_max").toDouble(0.10));
      lk.softness = static_cast<float>(col.value("luma_softness").toDouble(0.05));
      lk.invert = col.value("luma_invert").toBool(false);
      c->updateProps(lk);

      syncColorMasterEnable();
    }
  }
}
