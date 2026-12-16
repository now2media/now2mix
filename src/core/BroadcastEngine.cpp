#include "BroadcastEngine.h"
#include "DisplayOutputWindow.h"
#include "LAudioMixer.h"
#include "LCharacter.h"
#include "LColor.h"
#include "LObject.h"
#include "LSink.h"
#include "LSwitcher.h"

#include <QApplication>
#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QEasingCurve>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QVariantAnimation>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

namespace {
class OverlayInReadySink final : public LSink {
public:
    OverlayInReadySink(LCharacter *cg, QPointer<BroadcastEngine> engine, std::function<void()> onReady)
        : m_cg(cg), m_engine(std::move(engine)), m_onReady(std::move(onReady)) {}

    void cancel() {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_cancelled = true;
        m_cg = nullptr;
        m_onReady = nullptr;
    }

    void pushVideoFrame(AVFrame *) override {
        bool ready = false;
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_cancelled || !m_cg)
                return;
            ready = (m_cg->getPlaybackFrame() > 0 || !m_cg->isPlaying());
            if (ready && !m_triggered.exchange(true)) {
                cb = m_onReady;
            }
        }
        if (cb && m_engine) {
            QMetaObject::invokeMethod(
                m_engine.data(),
                [eng = m_engine, cb = std::move(cb)]() {
                    if (eng)
                        cb();
                },
                Qt::QueuedConnection);
        }
    }

    void pushAudioFrame(AVFrame *) override {}

private:
    std::mutex m_mutex;
    LCharacter *m_cg = nullptr;
    bool m_cancelled = false;
    std::atomic<bool> m_triggered{false};
    QPointer<BroadcastEngine> m_engine;
    std::function<void()> m_onReady;
};
} // namespace

static bool startStreamWithEventPump(LStream *stream) {
    if (!stream)
        return false;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QEventLoop loop;
    bool ok = false;
    std::thread worker([stream, &ok, &loop]() {
        ok = stream->Start();
        QMetaObject::invokeMethod(&loop, "quit", Qt::QueuedConnection);
    });
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (worker.joinable())
        worker.join();
    QApplication::restoreOverrideCursor();
    return ok;
}

static void computeMultiviewGridDimensions(size_t videoCount,
                                           MultiviewOrientation orientation,
                                           int requestedBaseCount,
                                           int &outBaseCount,
                                           int &outRows,
                                           int &outCols) {
    if (requestedBaseCount >= 1 && requestedBaseCount <= 4) {
        outBaseCount = requestedBaseCount;
    } else if (videoCount <= 8) {
        outBaseCount = 2; // 8 cells (2x4 or 4x2)
    } else if (videoCount <= 18) {
        outBaseCount = 3; // 18 cells (3x6 or 6x3)
    } else {
        outBaseCount = 4; // 32 cells (4x8 or 8x4)
    }
    if (orientation == MultiviewOrientation::TOP ||
        orientation == MultiviewOrientation::BOTTOM) {
        outRows = outBaseCount;
        outCols = outBaseCount * 2;
    } else {
        outCols = outBaseCount;
        outRows = outBaseCount * 2;
    }
}

static QString resolveStingerSequencePath(const QString &rawInputPath) {
    const QString trimmed = rawInputPath.trimmed();
    if (trimmed.isEmpty())
        return QString();

    if (trimmed.contains(QLatin1Char('%')))
        return trimmed;

    QFileInfo fi(trimmed);
    if (!fi.exists())
        return QString();

    QDir seqDir;
    if (fi.isFile()) {
        const QString ext = fi.suffix().toLower();
        if (ext == QLatin1String("mov") || ext == QLatin1String("webm") ||
            ext == QLatin1String("mkv") || ext == QLatin1String("avi") ||
            ext == QLatin1String("mp4")) {
            return fi.absoluteFilePath();
        }
        seqDir = fi.dir();
    } else if (fi.isDir()) {
        seqDir = QDir(fi.absoluteFilePath());
    } else {
        return QString();
    }

    QStringList imgFiles = seqDir.entryList(
        {QStringLiteral("*.png"), QStringLiteral("*.webp"), QStringLiteral("*.tga"),
         QStringLiteral("*.bmp"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg")},
        QDir::Files | QDir::Readable, QDir::NoSort);

    if (!imgFiles.isEmpty()) {
        QCollator collator;
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::sort(imgFiles.begin(), imgFiles.end(),
                  [&collator](const QString &a, const QString &b) {
                      return collator.compare(a, b) < 0;
                  });

        // Filter to the dominant extension (prefer PNG if present)
        QString targetExt = QFileInfo(imgFiles.first()).suffix();
        for (const QString &fn : imgFiles) {
            if (QFileInfo(fn).suffix().compare(QStringLiteral("png"), Qt::CaseInsensitive) == 0) {
                targetExt = QFileInfo(fn).suffix();
                break;
            }
        }
        QStringList filtered;
        filtered.reserve(imgFiles.size());
        for (const QString &fn : imgFiles) {
            if (QFileInfo(fn).suffix().compare(targetExt, Qt::CaseInsensitive) == 0) {
                filtered.append(fn);
            }
        }
        if (!filtered.isEmpty())
            imgFiles = filtered;

        // Check if files already match a direct FFmpeg image2 pattern starting at 0..4
        static const QRegularExpression rxNum(QStringLiteral("^(.*?)(\\d+)(\\.[^.]+)$"));
        const QRegularExpressionMatch firstMatch = rxNum.match(imgFiles.first());
        if (firstMatch.hasMatch()) {
            const QString prefix = firstMatch.captured(1);
            const QString numStr = firstMatch.captured(2);
            const QString dotExt = firstMatch.captured(3);
            bool ok = false;
            const int startNum = numStr.toInt(&ok);
            if (ok && startNum >= 0 && startNum <= 4) {
                const int padWidth = numStr.length();
                auto matchesPattern = [&](bool zeroPadded) -> bool {
                    for (int i = 0; i < imgFiles.size(); ++i) {
                        const int expectedIdx = startNum + i;
                        const QString expectedNum = zeroPadded
                                                        ? QString("%1").arg(expectedIdx, padWidth, 10, QLatin1Char('0'))
                                                        : QString::number(expectedIdx);
                        if (imgFiles[i] != prefix + expectedNum + dotExt)
                            return false;
                    }
                    return true;
                };

                if (padWidth > 1 && matchesPattern(true)) {
                    return seqDir.filePath(prefix + QStringLiteral("%0") + QString::number(padWidth) + QLatin1Char('d') + dotExt);
                }
                if (matchesPattern(false)) {
                    return seqDir.filePath(prefix + QStringLiteral("%d") + dotExt);
                }
            }
        }

        // Stage 0-based links/copies when filenames do not match image2 numbering
        const QString cachePath = QStandardPaths::writableLocation(QStandardPaths::TempLocation) +
                                  QStringLiteral("/now2mix_stinger_seq");
        QDir cacheDir(cachePath);
        if (cacheDir.exists()) {
            const QStringList oldEntries = cacheDir.entryList(QDir::Files | QDir::System | QDir::Hidden);
            for (const QString &oldFn : oldEntries) {
                QFile::remove(cacheDir.filePath(oldFn));
            }
        } else {
            QDir().mkpath(cachePath);
        }

        const QString normExt = targetExt.toLower();
        int stagedCount = 0;
        for (int i = 0; i < imgFiles.size(); ++i) {
            const QString srcAbs = seqDir.absoluteFilePath(imgFiles[i]);
            const QString dstAbs = cacheDir.filePath(
                QString("frame_%1.%2").arg(i, 5, 10, QLatin1Char('0')).arg(normExt));
            if (QFile::link(srcAbs, dstAbs) || QFile::copy(srcAbs, dstAbs)) {
                ++stagedCount;
            }
        }
        if (stagedCount > 0) {
            return cacheDir.filePath(QStringLiteral("frame_%05d.") + normExt);
        }
    }

    const QStringList vidFiles = seqDir.entryList(
        {QStringLiteral("*.mov"), QStringLiteral("*.webm"), QStringLiteral("*.mkv"),
         QStringLiteral("*.avi"), QStringLiteral("*.mp4")},
        QDir::Files | QDir::Readable, QDir::Name);
    if (!vidFiles.isEmpty()) {
        return seqDir.absoluteFilePath(vidFiles.first());
    }

    return QString();
}

BroadcastEngine::BroadcastEngine(QObject *parent)
    : QObject(parent),
      m_stingerAnim(new QVariantAnimation(this)),
      m_autoTransAnim(new QVariantAnimation(this)),
      m_audioXfadeAnim(new QVariantAnimation(this)),
      m_switcher(std::make_unique<LSwitcher>()),
      m_mainAudioMixer(std::make_unique<LAudioMixer>()),
      m_overlayAnimTimer(new QTimer(this)),
      m_extProbe(std::make_unique<LOutput>()) {
    m_videoFormat.setVideoFormat = vF::HD1080_50p;
    m_audioFormat = ChannelStrip::makeAudioFormatProps(aF::_16B_48K_2CH);

    m_overlayAnimTimer->setTimerType(Qt::PreciseTimer);
    connect(m_overlayAnimTimer, &QTimer::timeout, this, &BroadcastEngine::onOverlayAnimTick);

    m_autoTransAnim->setEasingCurve(QEasingCurve::InOutSine);
    connect(m_autoTransAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &val) {
        if (!m_switcher || !m_autoTransitionPending)
            return;
        const float p = std::clamp(val.toFloat(), 0.0f, 1.0f);
        m_switcher->setTransition(p);
        if (m_transitionAudioActive) {
            m_transitionProgress = p;
            applyTransitionAudioCrossfade();
        }
    });
    connect(m_autoTransAnim, &QVariantAnimation::finished, this, [this]() {
        if (m_transitionToken != m_autoTransActiveToken || !m_switcher)
            return;
        m_switcher->setCutTransition();
        m_switcher->setTransition(0.0f);
        m_autoTransitionPending = false;
        const QString oldPgm = m_programChannelId;
        std::swap(m_programChannelId, m_previewChannelId);
        if (ChannelStrip *leaving = findChannel(oldPgm)) {
            if (leaving->autoPauseOffProgram() && oldPgm != m_programChannelId) {
                if (leaving->isAnimatedGraphic())
                    leaving->playGfxOut();
                else
                    leaving->pauseMedia();
            }
        }
        resetTransitionAudioState();
        updateTallyAndAfv();
    });

    m_audioXfadeAnim->setEasingCurve(QEasingCurve::Linear);
    connect(m_audioXfadeAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &val) {
        if (!m_transitionAudioActive)
            return;
        m_transitionProgress = std::clamp(val.toFloat(), 0.0f, 1.0f);
        applyTransitionAudioCrossfade();
    });
    connect(m_audioXfadeAnim, &QVariantAnimation::finished, this, [this]() {
        if (!m_transitionAudioActive)
            return;
        m_transitionProgress = 1.0f;
        applyTransitionAudioCrossfade();
    });

    connect(m_stingerAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &val) {
        if (!m_switcher)
            return;
        const float p = std::clamp(val.toFloat(), 0.0f, 1.0f);
        m_switcher->setTransition(p);
        if (m_transitionAudioActive) {
            m_transitionProgress = p;
            applyTransitionAudioCrossfade();
        }
        if (!m_stingerMidpointSwapped && p >= 0.5f) {
            m_stingerMidpointSwapped = true;
            const QString oldPgm = m_programChannelId;
            std::swap(m_programChannelId, m_previewChannelId);
            if (ChannelStrip *leaving = findChannel(oldPgm)) {
                if (leaving->autoPauseOffProgram() && oldPgm != m_programChannelId) {
                    if (leaving->isGfx())
                        leaving->playGfxOut();
                    else
                        leaving->pauseMedia();
                }
            }
            updateTallyAndAfv();
        }
    });
    connect(m_stingerAnim, &QVariantAnimation::finished, this, [this]() {
        if (!m_switcher)
            return;
        m_switcher->setCutTransition();
        m_switcher->setTransition(0.0f);
        if (!m_stingerMidpointSwapped) {
            m_stingerMidpointSwapped = true;
            const QString oldPgm = m_programChannelId;
            std::swap(m_programChannelId, m_previewChannelId);
            if (ChannelStrip *leaving = findChannel(oldPgm)) {
                if (leaving->autoPauseOffProgram() && oldPgm != m_programChannelId) {
                    if (leaving->isGfx())
                        leaving->playGfxOut();
                    else
                        leaving->pauseMedia();
                }
            }
        }
        resetTransitionAudioState();
        m_autoTransitionPending = false;
        updateTallyAndAfv();
    });

    m_switcher->setProps("scale_mode", "1");
    m_switcher->setProps("scaling_quality", "3");
    m_switcher->setProps("timecode", "true");
    m_switcher->setProps("timecode_source", "0");
    m_switcher->setTransitionType("fade");
    m_switcher->setProgAudioGain(0);

    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        m_overlays[i].index = i;
        m_overlays[i].rateMs = m_overlayDurationMs;
    }

    m_outputs[0] = {QStringLiteral("Output 1 (Main)"), OutputVideoSource::ProgramClean, QString(), 0xFF, true, nullptr};
    m_outputs[1] = {QStringLiteral("Output 2 (Aux 1)"), OutputVideoSource::ProgramClean, QString(), 0x03, false, nullptr};
    m_outputs[2] = {QStringLiteral("Output 3 (Aux 2)"), OutputVideoSource::ProgramClean, QString(), 0x0C, false, nullptr};
    m_outputs[3] = {QStringLiteral("Output 4 (Aux 3)"), OutputVideoSource::ProgramClean, QString(), 0x00, false, nullptr};

    QString moviesDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (moviesDir.isEmpty()) {
        moviesDir = QDir::homePath() + "/Videos";
    }
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        m_recorders[r].recorder = std::make_unique<LRecorder>();
        m_recorders[r].config.enabled = (r == 0);
        m_recorders[r].config.outputBusIndex = std::min(r, NUM_OUTPUT_BUSES - 1);
        m_recorders[r].config.folderPath = moviesDir;
        m_recorders[r].config.filePrefix = QString("now2mix_rec%1").arg(r + 1);
    }
    const QString defStreamCodec = defaultStreamVideoCodec();
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        m_streamers[s].streamer = std::make_unique<LStream>();
        m_streamers[s].config.enabled = (s == 0);
        m_streamers[s].config.outputBusIndex = 0;
        m_streamers[s].config.platformId = QStringLiteral("youtube");
        m_streamers[s].config.serverRegionId = QStringLiteral("yt_rtmp");
        m_streamers[s].config.url = QStringLiteral("rtmp://a.rtmp.youtube.com/live2");
        m_streamers[s].config.videoCodec = defStreamCodec;
    }

    m_videoFormat.width = 0; // force initial video format setup
    applyMasterFormat(vF::HD1080_50p, aF::_16B_48K_2CH);
    outputMixer(0);
    refreshOutputRouting();
}

BroadcastEngine::~BroadcastEngine() {
    ++m_transitionToken;
    stopAutoTransitionAnim();
    if (m_stingerAnim) {
        m_stingerAnim->stop();
    }
    resetTransitionAudioState();
    if (m_overlayAnimTimer) {
        m_overlayAnimTimer->stop();
    }
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        clearPendingOverlayIn(i);
    }
    stopRecording();
    stopStreaming();
    stopAllExternalOutputs();

    m_extOutputs.clear();
    m_extProbe.reset();
    for (auto &strSlot : m_streamers) {
        strSlot.streamer.reset();
    }
    for (auto &recSlot : m_recorders) {
        recSlot.recorder.reset();
    }
    m_multiview.reset();

    for (auto &out : m_outputs) {
        out.mixer.reset();
        out.active = false;
    }
    if (m_switcher) {
        m_switcher->setProgram(nullptr);
        m_switcher->setPreview(nullptr);
    }
    m_soloPreviewChannelId.clear();
    for (const auto &ch : m_channels) {
        ch->clearColorReference();
        ch->clearSubLayers();
        if (m_mainAudioMixer) {
            m_mainAudioMixer->removeTrack(ch->id().toStdString());
        }
    }
    m_channels.clear();
    ChannelStrip::shutdownBackgroundWorkerPool();
    m_mainAudioMixer.reset();
    m_switcher.reset();
}

int BroadcastEngine::masterAudioChannels() const {
    if (m_audioFormat.channels > 0)
        return m_audioFormat.channels;
    const audioProps ap = getAudioProps(m_audioFormat.setAudioFormat);
    return ap.channels > 0 ? ap.channels : 2;
}

void BroadcastEngine::setMasterAudioFormat(aF_Type audioFmt) {
    const int prevAudCh = masterAudioChannels();
    m_audioFormat = ChannelStrip::makeAudioFormatProps(audioFmt);

    if (m_mainAudioMixer) {
        m_mainAudioMixer->setAudioFormat(m_audioFormat);
    }
    m_appliedAudioStates.clear();
    if (m_switcher) {
        m_switcher->setAudioFormat(m_audioFormat);
    }
    for (auto &out : m_outputs) {
        if (out.mixer) {
            out.mixer->setAudioFormat(m_audioFormat);
        }
    }
    for (auto &ch : m_channels) {
        if (ch->sceneMixer()) {
            ch->sceneMixer()->setAudioFormat(m_audioFormat);
        }
        syncChannelAudioState(ch.get());
    }

    if (masterAudioChannels() != prevAudCh) {
        emit masterAudioChannelsChanged(masterAudioChannels());
    }
}

void BroadcastEngine::setMasterAudioChannels(int chCount) {
    const aF_Type nextAf = ChannelStrip::audioFormatForChannels(std::clamp(chCount, 2, 16));
    if (nextAf == m_audioFormat.setAudioFormat && masterAudioChannels() == chCount)
        return;
    setMasterAudioFormat(nextAf);
}

void BroadcastEngine::applyMasterFormat(vF_Type videoFmt, aF_Type audioFmt) {
    const bool videoChanged = (m_videoFormat.width <= 0 || m_videoFormat.setVideoFormat != videoFmt);
    const bool audioChanged = (m_audioFormat.channels <= 0 || m_audioFormat.setAudioFormat != audioFmt);

    if (videoChanged) {
        const videoProps vp = getVideoProps(videoFmt);
        m_videoFormat.setVideoFormat = videoFmt;
        m_videoFormat.width = vp.width;
        m_videoFormat.height = vp.height;
        m_videoFormat.fps = vp.fps;

        if (m_switcher) {
            m_switcher->setVideoFormat(m_videoFormat);
            if (!m_resolvedStingerPath.isEmpty()) {
                m_switcher->setStingerDuration(m_stingerDurationMs);
                m_switcher->setStinger(m_resolvedStingerPath.toStdString());
            }
        }
        if (m_mainAudioMixer) {
            m_mainAudioMixer->setFPS(vp.fps > 0.0 ? vp.fps : 50.0);
        }
        for (auto &ch : m_channels) {
            ch->updateMasterFormat(m_videoFormat, m_audioFormat);
        }
        for (auto &out : m_outputs) {
            if (out.mixer) {
                out.mixer->setVideoFormat(m_videoFormat);
            }
        }
        if (m_multiview) {
            m_multiview->setVideoFormat(m_videoFormat);
        }
    }

    if (audioChanged || videoChanged) {
        setMasterAudioFormat(audioFmt);
    }

    if (videoChanged) {
        refreshOutputRouting();
        emit masterFormatChanged(masterFormatLabel());
    }
}

QString BroadcastEngine::masterFormatLabel() const {
    const videoProps vp = getVideoProps(m_videoFormat.setVideoFormat);
    const QString scan = vp.interlaced ? "i" : "p";
    return QString("%1x%2 %3%4")
        .arg(vp.width)
        .arg(vp.height)
        .arg(vp.fps, 0, 'f', (vp.fps == static_cast<int>(vp.fps)) ? 0 : 2)
        .arg(scan);
}

void BroadcastEngine::setStingerConfig(const QString &patternPath, int durationMs) {
    const QString cleanPath = patternPath.trimmed();
    const QString nextResolved = resolveStingerSequencePath(cleanPath);
    const bool resolvedChanged = (nextResolved != m_resolvedStingerPath);

    m_stingerPath = cleanPath;
    m_resolvedStingerPath = nextResolved;
    m_stingerDurationMs = std::max(100, durationMs);

    if (m_switcher) {
        m_switcher->setStingerDuration(m_stingerDurationMs);
        if (resolvedChanged && !m_resolvedStingerPath.isEmpty()) {
            m_switcher->setStinger(m_resolvedStingerPath.toStdString());
        }
    }
}

void BroadcastEngine::setOverlayDurationMs(int durationMs) {
    m_overlayDurationMs = std::clamp(durationMs, 40, 10000);
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        m_overlays[i].rateMs = m_overlayDurationMs;
    }
}

ChannelStrip *BroadcastEngine::addChannel(const InputCreationSpec &spec, const QString &forcedId) {
    InputCreationSpec resolvedSpec = spec;
    const QString trimmedForced = forcedId.trimmed();
    QString id;
    int displayNum = m_nextChannelNumber;

    if (!trimmedForced.isEmpty() && findChannel(trimmedForced) == nullptr) {
        id = trimmedForced;
        if (id.startsWith(QLatin1String("ch_"))) {
            bool ok = false;
            const int parsedNum = id.mid(3).toInt(&ok);
            if (ok && parsedNum >= 1) {
                m_nextChannelNumber = std::max(m_nextChannelNumber, parsedNum + 1);
                displayNum = parsedNum;
            }
        }
    } else {
        while (findChannel(QString("ch_%1").arg(m_nextChannelNumber)) != nullptr) {
            ++m_nextChannelNumber;
        }
        displayNum = m_nextChannelNumber++;
        id = QString("ch_%1").arg(displayNum);
    }

    if (resolvedSpec.name.trimmed().isEmpty()) {
        resolvedSpec.name = QString("Input %1").arg(displayNum);
    }

    auto strip = std::make_unique<ChannelStrip>(id, resolvedSpec, m_videoFormat, m_audioFormat);
    ChannelStrip *ptr = strip.get();
    m_channels.push_back(std::move(strip));
    if (!m_uiChannelOrder.contains(id)) {
        m_uiChannelOrder.append(id);
    }

    if (ptr->hasAudio() && ptr->audioSource() && m_mainAudioMixer) {
        m_appliedAudioStates.erase(id);
        m_mainAudioMixer->addTrack(id.toStdString(), ptr->audioSource());
        if (ptr->isMediaPaused()) {
            ptr->rawSource()->setSinksPaused(true);
        }
        syncChannelAudioState(ptr);
    }

    if (ptr->isSwitcherInput()) {
        if (m_programChannelId.isEmpty()) {
            setProgramChannel(id, false);
        } else if (m_previewChannelId.isEmpty()) {
            setPreviewChannel(id);
        }
    }

    // Auto-add newly created interactive inputs into the currently active unlocked sequence
    if (trimmedForced.isEmpty() && !m_activeSequenceId.isEmpty()) {
        for (auto &seq : m_sequences) {
            if (seq.id == m_activeSequenceId && !seq.locked) {
                if (!seq.channelIds.contains(id)) {
                    seq.channelIds.append(id);
                }
                break;
            }
        }
    }

    rebuildMultiviewLayout();
    emit channelsChanged();
    return ptr;
}

bool BroadcastEngine::isChannelOnAir(const QString &channelId) const {
    if (channelId.isEmpty())
        return false;
    if (m_programChannelId == channelId ||
        m_transitionOutChannelId == channelId ||
        m_transitionInChannelId == channelId) {
        return true;
    }
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        const auto &slot = m_overlays[i];
        if ((slot.onAir || isOverlayOutPending(i)) &&
            (slot.sourceId == channelId || slot.keySourceId == channelId)) {
            return true;
        }
    }
    return false;
}

bool BroadcastEngine::removeChannel(const QString &channelId) {
    if (isChannelOnAir(channelId))
        return false;
    if (isChannelLockedByAnySequence(channelId))
        return false;
    if (!m_activeSequenceId.isEmpty() && isSequenceLocked(m_activeSequenceId))
        return false;

    auto it = std::find_if(m_channels.begin(), m_channels.end(),
                           [&](const std::unique_ptr<ChannelStrip> &c) { return c->id() == channelId; });
    if (it == m_channels.end())
        return false;

    // If this channel is currently in Preview, switch Preview to the previous video channel FIRST before removing
    if (m_previewChannelId == channelId) {
        QString nextPvwId;
        const QStringList order = uiChannelOrder();
        const int curIdx = order.indexOf(channelId);
        if (curIdx > 0) {
            for (int i = curIdx - 1; i >= 0; --i) {
                ChannelStrip *cand = findChannel(order.at(i));
                if (cand && cand->id() != channelId && cand->isSwitcherInput()) {
                    nextPvwId = cand->id();
                    break;
                }
            }
        }
        if (nextPvwId.isEmpty()) {
            const int startIdx = (curIdx >= 0) ? (curIdx + 1) : 0;
            for (int i = startIdx; i < order.size(); ++i) {
                ChannelStrip *cand = findChannel(order.at(i));
                if (cand && cand->id() != channelId && cand->isSwitcherInput()) {
                    nextPvwId = cand->id();
                    break;
                }
            }
        }
        setPreviewChannel(nextPvwId);
    }

    // Detach UI card preview before destroying channel
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        if (m_overlays[i].sourceId == channelId || m_overlays[i].keySourceId == channelId) {
            clearPendingOverlayIn(i);
        }
    }
    if ((*it)->characterSource()) {
        (*it)->characterSource()->shutdownPlayback();
    }
    emit channelAboutToBeRemoved(channelId);
    clearColorReferencesTo(channelId);

    // Remove from scene layers
    for (const auto &other : m_channels) {
        if (other.get() != it->get() && other->isScene() && !other->subLayers().empty()) {
            std::vector<SceneSubLayer> kept;
            bool removedAny = false;
            for (const auto &sl : other->subLayers()) {
                if (sl.sourceChannelId == channelId)
                    removedAny = true;
                else
                    kept.push_back(sl);
            }
            if (removedAny) {
                other->setSubLayers(kept, resolvedLayerSourcesFor(other.get()), 0);
            }
        }
    }

    // Detach from multiview
    if (m_multiview) {
        int mvRows = 2, mvCols = 4;
        multiviewGridDimensions(mvRows, mvCols);
        for (int r = 1; r <= mvRows; ++r) {
            for (int c = 1; c <= mvCols; ++c) {
                m_multiview->removeGridPos(r, c);
            }
        }
    }

    // Detach from overlays
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        auto &slot = m_overlays[i];
        if (slot.sourceId == channelId || slot.keySourceId == channelId) {
            m_pendingOverlayOut[i] = {};
            slot.onAir = false;
            slot.nativeGfxAnim = false;
            slot.sourceId.clear();
            slot.keySourceId.clear();
            slot.fillObject = nullptr;
            slot.keyObject = nullptr;
            emit dskStateChanged(i, false);
        }
    }
    syncAllOutputs(false);

    // Detach from audio mixer and PFL
    if (m_soloPreviewChannelId == channelId) {
        setSoloPreviewChannelId(QString());
    }
    if (m_mainAudioMixer) {
        m_mainAudioMixer->removeTrack(channelId.toStdString());
    }
    m_appliedAudioStates.erase(channelId);

    // Detach from outputs
    for (auto &out : m_outputs) {
        if (out.baseMode == OutputVideoSource::DirectChannel && out.directChannelId == channelId) {
            out.baseMode = OutputVideoSource::ProgramClean;
            out.directChannelId.clear();
        }
    }
    QStringList extSrtIdsToRestart;
    for (auto &slot : m_extOutputs) {
        bool detachedDirect = false;
        if (slot.config.directChannelId == channelId) {
            slot.config.directChannelId.clear();
            if (slot.config.outputBusIndex == EXT_BUS_DIRECT_CHANNEL) {
                slot.config.outputBusIndex = 0;
                detachedDirect = true;
            }
        }
        if (slot.config.scopeSourceId == channelId) {
            slot.config.scopeSourceId = QStringLiteral("__pgm__");
        }
        if (slot.active && detachedDirect) {
            if (slot.output) {
                slot.output->setSource(resolveExternalOutputSourceObject(slot.config));
            }
            if (slot.srtStream) {
                slot.srtStream->Stop();
                if (!slot.config.id.isEmpty())
                    extSrtIdsToRestart.push_back(slot.config.id);
            }
        }
    }

    // Keep strip alive until all downstream routing, multiview, and UI previews have rebound
    std::unique_ptr<ChannelStrip> dyingStrip = std::move(*it);
    m_channels.erase(it);
    m_uiChannelOrder.removeAll(channelId);

    for (auto &seq : m_sequences) {
        seq.channelIds.removeAll(channelId);
    }

    for (const QString &slotId : extSrtIdsToRestart) {
        restartExtSrtSlotById(slotId);
    }

    refreshOutputRouting();
    syncAllActiveDisplayOutputs();
    rebuildMultiviewLayout();
    updateTallyAndAfv();
    emit channelsChanged();
    return true;
}

ChannelStrip *BroadcastEngine::findChannel(const QString &channelId) const {
    for (const auto &ch : m_channels) {
        if (ch->id() == channelId)
            return ch.get();
    }
    return nullptr;
}

const InputSequence *BroadcastEngine::findSequence(const QString &seqId) const {
    for (const auto &seq : m_sequences) {
        if (seq.id == seqId)
            return &seq;
    }
    return nullptr;
}

void BroadcastEngine::setActiveSequenceId(const QString &seqId) {
    const QString clean = seqId.trimmed();
    if (!clean.isEmpty() && !findSequence(clean))
        return;
    if (m_activeSequenceId == clean)
        return;
    m_activeSequenceId = clean;
    emit sequencesChanged();
}

QString BroadcastEngine::addSequence(const QString &name) {
    auto existsId = [this](const QString &id) {
        return findSequence(id) != nullptr;
    };
    while (existsId(QStringLiteral("seq_%1").arg(m_nextSequenceNumber))) {
        ++m_nextSequenceNumber;
    }
    const int num = m_nextSequenceNumber++;
    InputSequence seq;
    seq.id = QStringLiteral("seq_%1").arg(num);
    seq.name = name.trimmed().isEmpty() ? tr("Sequence %1").arg(num) : name.trimmed();
    seq.locked = false;
    m_sequences.push_back(seq);
    emit sequencesChanged();
    return seq.id;
}

bool BroadcastEngine::renameSequence(const QString &seqId, const QString &newName) {
    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty())
        return false;
    for (auto &seq : m_sequences) {
        if (seq.id == seqId) {
            if (seq.locked)
                return false;
            if (seq.name != trimmed) {
                seq.name = trimmed;
                emit sequencesChanged();
            }
            return true;
        }
    }
    return false;
}

bool BroadcastEngine::setSequenceLocked(const QString &seqId, bool locked) {
    for (auto &seq : m_sequences) {
        if (seq.id == seqId) {
            if (seq.locked != locked) {
                seq.locked = locked;
                emit sequencesChanged();
            }
            return true;
        }
    }
    return false;
}

bool BroadcastEngine::isSequenceLocked(const QString &seqId) const {
    if (const InputSequence *seq = findSequence(seqId))
        return seq->locked;
    return false;
}

bool BroadcastEngine::removeSequence(const QString &seqId) {
    auto it = std::find_if(m_sequences.begin(), m_sequences.end(),
                           [&](const InputSequence &s) { return s.id == seqId; });
    if (it == m_sequences.end() || it->locked)
        return false;
    m_sequences.erase(it);
    if (m_activeSequenceId == seqId) {
        m_activeSequenceId.clear();
    }
    emit sequencesChanged();
    return true;
}

bool BroadcastEngine::isChannelInSequence(const QString &seqId, const QString &channelId) const {
    if (const InputSequence *seq = findSequence(seqId))
        return seq->channelIds.contains(channelId);
    return false;
}

bool BroadcastEngine::isChannelLockedByAnySequence(const QString &channelId) const {
    if (channelId.isEmpty())
        return false;
    for (const auto &seq : m_sequences) {
        if (seq.locked && seq.channelIds.contains(channelId))
            return true;
    }
    return false;
}

bool BroadcastEngine::addChannelToSequence(const QString &seqId, const QString &channelId) {
    if (!findChannel(channelId))
        return false;
    for (auto &seq : m_sequences) {
        if (seq.id == seqId) {
            if (seq.locked)
                return false;
            if (!seq.channelIds.contains(channelId)) {
                seq.channelIds.append(channelId);
                emit sequencesChanged();
            }
            return true;
        }
    }
    return false;
}

bool BroadcastEngine::removeChannelFromSequence(const QString &seqId, const QString &channelId) {
    for (auto &seq : m_sequences) {
        if (seq.id == seqId) {
            if (seq.locked)
                return false;
            if (seq.channelIds.removeAll(channelId) > 0) {
                emit sequencesChanged();
            }
            return true;
        }
    }
    return false;
}

QStringList BroadcastEngine::uiChannelOrder() const {
    QStringList ordered;
    ordered.reserve(static_cast<int>(m_channels.size()));
    for (const QString &cid : m_uiChannelOrder) {
        if (findChannel(cid) && !ordered.contains(cid)) {
            ordered.append(cid);
        }
    }
    for (const auto &ch : m_channels) {
        if (ch && !ordered.contains(ch->id())) {
            ordered.append(ch->id());
        }
    }
    return ordered;
}

static bool reorderIdListInPlace(QStringList &list,
                                 const QString &draggedId,
                                 const QString &targetId,
                                 bool insertAfter) {
    const int fromIdx = list.indexOf(draggedId);
    if (fromIdx < 0 || draggedId == targetId)
        return false;

    QStringList next = list;
    next.removeAt(fromIdx);
    if (targetId.isEmpty()) {
        next.append(draggedId);
    } else {
        const int targetIdx = next.indexOf(targetId);
        if (targetIdx < 0)
            return false;
        next.insert(insertAfter ? (targetIdx + 1) : targetIdx, draggedId);
    }

    if (next == list)
        return false;
    list = next;
    return true;
}

bool BroadcastEngine::reorderChannelInActiveView(const QString &draggedChannelId,
                                                 const QString &targetChannelId,
                                                 bool insertAfter) {
    if (draggedChannelId.isEmpty() || !findChannel(draggedChannelId))
        return false;

    if (!m_activeSequenceId.isEmpty()) {
        for (auto &seq : m_sequences) {
            if (seq.id == m_activeSequenceId) {
                if (seq.locked)
                    return false;
                if (reorderIdListInPlace(seq.channelIds, draggedChannelId, targetChannelId, insertAfter)) {
                    emit sequencesChanged();
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    m_uiChannelOrder = uiChannelOrder();
    if (reorderIdListInPlace(m_uiChannelOrder, draggedChannelId, targetChannelId, insertAfter)) {
        emit sequencesChanged();
        return true;
    }
    return false;
}

void BroadcastEngine::clearColorReferencesTo(const QString &channelId) {
    if (channelId.isEmpty())
        return;
    for (const auto &ch : m_channels) {
        if (ch && ch->colorMatchRefChannelId() == channelId) {
            ch->clearColorReference();
        }
    }
}

void BroadcastEngine::stopAutoTransitionAnim() {
    if (m_autoTransAnim && m_autoTransAnim->state() == QAbstractAnimation::Running) {
        m_autoTransAnim->stop();
    }
    for (int i = 0; i < NUM_OUTPUT_BUSES; ++i) {
        if (m_outputs[i].mixer) {
            m_outputs[i].mixer->removeLayer("merge_fg");
        }
    }
}

bool BroadcastEngine::changeChannelSource(const QString &channelId, const InputCreationSpec &newSpec) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip)
        return false;

    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        if (m_overlays[i].sourceId == channelId || m_overlays[i].keySourceId == channelId) {
            clearPendingOverlayIn(i);
        }
    }
    if (strip->characterSource()) {
        strip->characterSource()->shutdownPlayback();
    }
    emit channelAboutToBeRemoved(channelId);
    clearColorReferencesTo(channelId);

    if (m_programChannelId == channelId || m_previewChannelId == channelId) {
        ++m_transitionToken;
        stopAutoTransitionAnim();
        if (m_stingerAnim && m_stingerAnim->state() == QAbstractAnimation::Running) {
            m_stingerAnim->stop();
        }
        if (m_switcher) {
            m_switcher->setTransition(0.0f);
        }
        resetTransitionAudioState();
        m_autoTransitionPending = false;
    }

    const bool wasSolo = (m_soloPreviewChannelId == channelId);
    if (m_mainAudioMixer) {
        m_mainAudioMixer->removeTrack(channelId.toStdString());
    }
    m_appliedAudioStates.erase(channelId);
    if (m_programChannelId == channelId && m_switcher)
        m_switcher->setProgram(nullptr);
    if (m_previewChannelId == channelId && m_switcher)
        m_switcher->setPreview(nullptr);

    // Detach overlays, other scenes, direct output buses, multiview, and active external outputs BEFORE deleting old source
    std::array<std::pair<QString, QString>, MAX_OVERLAYS> savedOverlays;
    bool hadOverlayRef = false;
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        auto &s = m_overlays[i];
        if (s.sourceId == channelId || s.keySourceId == channelId) {
            savedOverlays[i] = {s.sourceId, s.keySourceId};
            s.fillObject = nullptr;
            s.keyObject = nullptr;
            hadOverlayRef = true;
        }
    }
    if (hadOverlayRef) {
        syncAllOutputs(false);
    }

    for (const auto &other : m_channels) {
        if (other && other.get() != strip && other->isScene() && !other->subLayers().empty()) {
            std::vector<SceneSubLayer> kept;
            bool refsTarget = false;
            for (const auto &sl : other->subLayers()) {
                if (sl.sourceChannelId == channelId)
                    refsTarget = true;
                else
                    kept.push_back(sl);
            }
            if (refsTarget) {
                other->setSubLayers(kept, resolvedLayerSourcesFor(other.get()), 0);
            }
        }
    }

    for (auto &out : m_outputs) {
        if (out.active && out.mixer &&
            out.baseMode == OutputVideoSource::DirectChannel &&
            out.directChannelId == channelId) {
            out.mixer->removeLayer("base");
        }
    }

    if (m_multiview) {
        m_multiview->setPVWSource(nullptr);
        m_multiview->setPGMSource(nullptr);
        int mvRows = 2, mvCols = 4;
        multiviewGridDimensions(mvRows, mvCols);
        for (int r = 1; r <= mvRows; ++r) {
            for (int c = 1; c <= mvCols; ++c) {
                m_multiview->removeGridPos(r, c);
            }
        }
    }

    QStringList extSrtIdsToRestart;
    for (size_t i = 0; i < m_extOutputs.size(); ++i) {
        auto &slot = m_extOutputs[i];
        if (!slot.active)
            continue;
        const bool usesDirect = (slot.config.outputBusIndex == EXT_BUS_DIRECT_CHANNEL && slot.config.directChannelId == channelId);
        const bool usesScope = (slot.config.outputBusIndex == EXT_BUS_SCOPES && slot.config.scopeSourceId == channelId);
        if (!usesDirect && !usesScope)
            continue;
        if (slot.displayWindow) {
            if (usesScope)
                slot.displayWindow->showScopes(nullptr, slot.config.scopeType,
                                               slot.config.scopeIntensity,
                                               slot.config.scopeGraticule);
            else
                slot.displayWindow->showVideoSource(nullptr);
        }
        if (slot.output && usesDirect) {
            slot.output->setSource(nullptr);
        }
        if (slot.srtStream && usesDirect) {
            slot.srtStream->Stop();
            if (!slot.config.id.isEmpty())
                extSrtIdsToRestart.push_back(slot.config.id);
        }
    }

    strip->changeSource(newSpec);
    refreshChannelSceneLayers(strip, 0);

    if (strip->hasAudio() && strip->audioSource() && m_mainAudioMixer) {
        m_mainAudioMixer->addTrack(channelId.toStdString(), strip->audioSource());
        if (strip->isMediaPaused()) {
            strip->rawSource()->setSinksPaused(true);
        }
        syncChannelAudioState(strip);
    }
    if (wasSolo && !strip->hasAudio()) {
        setSoloPreviewChannelId(QString());
    }

    // Re-sync overlays and scenes pointing to this channel
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        const auto &s = m_overlays[i];
        if (!savedOverlays[i].first.isEmpty() || !savedOverlays[i].second.isEmpty() ||
            s.sourceId == channelId || s.keySourceId == channelId) {
            assignOverlay(i, s.sourceId, s.keySourceId, s.rateMs);
        }
    }
    for (const auto &other : m_channels) {
        if (other.get() != strip && !other->subLayers().empty()) {
            refreshChannelSceneLayers(other.get(), 0);
        }
    }

    if (m_programChannelId == channelId) {
        if (strip->hasVideo()) {
            if (m_switcher)
                m_switcher->setProgram(strip->outputObject());
        } else {
            m_programChannelId.clear();
        }
    }
    if (m_previewChannelId == channelId) {
        if (strip->hasVideo()) {
            if (m_switcher)
                m_switcher->setPreview(strip->outputObject());
        } else {
            m_previewChannelId.clear();
        }
    }

    refreshOutputRouting();

    // Rebind active Hardware/NDI/VTP/SRT direct-channel external outputs
    for (size_t i = 0; i < m_extOutputs.size(); ++i) {
        auto &slot = m_extOutputs[i];
        if (!slot.active)
            continue;
        if (slot.config.outputBusIndex == EXT_BUS_DIRECT_CHANNEL && slot.config.directChannelId == channelId) {
            LObject *newSrc = resolveExternalOutputSourceObject(slot.config);
            if (slot.output) {
                slot.output->setSource(newSrc);
            }
        }
    }
    for (const QString &slotId : extSrtIdsToRestart) {
        restartExtSrtSlotById(slotId);
    }

    rebuildMultiviewLayout();
    updateTallyAndAfv();
    emit channelsChanged();
    return true;
}

std::vector<ResolvedSceneSource> BroadcastEngine::resolvedLayerSourcesFor(const ChannelStrip *excludeStrip) const {
    std::vector<ResolvedSceneSource> resolved;
    for (const auto &ch : m_channels) {
        if (ch.get() != excludeStrip && ch->hasVideo()) {
            ResolvedSceneSource rs;
            rs.channelId = ch->id();
            rs.object = ch->outputObject();
            const bool colorActive = (ch->colorProcessor() && ch->colorProcessor()->isEnabled());
            if (ch->isImage() && !ch->spec().filePath.isEmpty() && !colorActive) {
                rs.directImagePath = ch->spec().filePath;
            }
            resolved.push_back(std::move(rs));
        }
    }
    return resolved;
}

void BroadcastEngine::rebindChannelConsumers(ChannelStrip *strip) {
    if (!strip)
        return;
    LObject *newObj = strip->outputObject();
    if (m_programChannelId == strip->id() && m_switcher) {
        m_switcher->setProgram(newObj);
    }
    if (m_previewChannelId == strip->id() && m_switcher) {
        m_switcher->setPreview(newObj);
    }
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        const auto &s = m_overlays[i];
        if (s.sourceId == strip->id() || s.keySourceId == strip->id()) {
            assignOverlay(i, s.sourceId, s.keySourceId, s.rateMs);
        }
    }
    for (const auto &other : m_channels) {
        if (other.get() != strip && !other->subLayers().empty()) {
            other->setSubLayers(other->subLayers(), resolvedLayerSourcesFor(other.get()), 0);
        }
    }
    refreshOutputRouting();
    rebuildMultiviewLayout();
}

void BroadcastEngine::refreshChannelSceneLayers(ChannelStrip *strip, int animateDurationMs) {
    if (!strip || !strip->isScene())
        return;
    LObject *prevObj = strip->outputObject();
    strip->setSubLayers(strip->subLayers(), resolvedLayerSourcesFor(strip), animateDurationMs);
    if (strip->outputObject() != prevObj) {
        rebindChannelConsumers(strip);
    }
}

void BroadcastEngine::applyChannelSubLayers(ChannelStrip *strip, const std::vector<SceneSubLayer> &layers, int animateDurationMs) {
    if (!strip || !strip->isScene())
        return;
    LObject *prevObj = strip->outputObject();
    strip->setSubLayers(layers, resolvedLayerSourcesFor(strip), animateDurationMs);
    if (strip->outputObject() != prevObj) {
        rebindChannelConsumers(strip);
    }
}

void BroadcastEngine::notifyChannelOutputChanged(ChannelStrip *strip) {
    rebindChannelConsumers(strip);
}

void BroadcastEngine::pollLiveDiscovery() {
    for (const auto &ch : m_channels) {
        if (ch) {
            ch->pollLiveDiscovery();
            ch->tickDynamicCg();
        }
    }
}

void BroadcastEngine::setPreviewChannel(const QString &channelId) {
    ChannelStrip *ch = findChannel(channelId);
    if (ch && !ch->isSwitcherInput())
        return;
    stopAutoTransitionAnim();
    if (m_stingerAnim && m_stingerAnim->state() == QAbstractAnimation::Running) {
        m_stingerAnim->stop();
    }
    if (m_switcher)
        m_switcher->setTransition(0.0f);
    ++m_transitionToken;
    resetTransitionAudioState();
    m_autoTransitionPending = false;
    m_previewChannelId = ch ? channelId : QString();
    if (m_switcher) {
        m_switcher->setPreview(ch ? ch->outputObject() : nullptr);
    }
    refreshOutputRouting();
    updateTallyAndAfv();
}

void BroadcastEngine::handleProgramTransitionEffects(const QString &oldPgmId, const QString &newPgmId) {
    if (oldPgmId == newPgmId)
        return;

    if (ChannelStrip *oldStrip = findChannel(oldPgmId)) {
        if (oldStrip->autoPauseOffProgram()) {
            if (oldStrip->isAnimatedGraphic())
                oldStrip->playGfxOut();
            else
                oldStrip->pauseMedia();
        }
    }

    if (ChannelStrip *newStrip = findChannel(newPgmId)) {
        if (newStrip->autoRestartOnProgram()) {
            newStrip->restartMedia();
        } else if (newStrip->autoPlayOnProgram()) {
            newStrip->playMedia();
        }
    }
}

void BroadcastEngine::setProgramChannel(const QString &channelId, bool triggerAutomation) {
    ChannelStrip *ch = findChannel(channelId);
    if (ch && !ch->isSwitcherInput())
        return;
    stopAutoTransitionAnim();
    if (m_stingerAnim && m_stingerAnim->state() == QAbstractAnimation::Running) {
        m_stingerAnim->stop();
    }
    if (m_switcher)
        m_switcher->setTransition(0.0f);
    ++m_transitionToken;
    resetTransitionAudioState();
    m_autoTransitionPending = false;
    const QString oldPgm = m_programChannelId;
    m_programChannelId = ch ? channelId : QString();
    if (m_switcher) {
        m_switcher->setProgram(ch ? ch->outputObject() : nullptr);
    }
    if (triggerAutomation) {
        handleProgramTransitionEffects(oldPgm, m_programChannelId);
    }
    refreshOutputRouting();
    updateTallyAndAfv();
}

void BroadcastEngine::triggerCut() {
    if (!m_switcher)
        return;
    stopAutoTransitionAnim();
    if (m_stingerAnim && m_stingerAnim->state() == QAbstractAnimation::Running) {
        m_stingerAnim->stop();
    }
    ++m_transitionToken;
    resetTransitionAudioState();
    m_autoTransitionPending = false;

    // LSwitcher::setCutTransition() swaps SubA and SubB internally without recreating sinks
    m_switcher->setTransition(0.0f);
    m_switcher->setCutTransition();

    const QString oldPgm = m_programChannelId;
    std::swap(m_programChannelId, m_previewChannelId);
    handleProgramTransitionEffects(oldPgm, m_programChannelId);
    updateTallyAndAfv();
}

void BroadcastEngine::triggerAutoTransition(double durationMs) {
    if (!m_switcher || m_autoTransitionPending)
        return;

    const bool wantStinger = (m_transitionType == QLatin1String("stinger"));
    const bool useStinger = wantStinger && !m_resolvedStingerPath.isEmpty();
    if (wantStinger && !useStinger) {
        triggerCut();
        return;
    }

    const double dur = useStinger ? static_cast<double>(m_stingerDurationMs) : std::max(40.0, durationMs);
    ChannelStrip *incoming = findChannel(m_previewChannelId);

    // Start auto-play/restart on incoming preview channel right as transition begins
    if (incoming) {
        if (incoming->autoRestartOnProgram())
            incoming->restartMedia();
        else if (incoming->autoPlayOnProgram())
            incoming->playMedia();
    }

    const uint64_t token = ++m_transitionToken;
    m_autoTransitionPending = true;
    if (m_audioXfadeAnim && m_audioXfadeAnim->state() == QAbstractAnimation::Running) {
        m_audioXfadeAnim->stop();
    }
    m_transitionOutChannelId = m_programChannelId;
    m_transitionInChannelId = m_previewChannelId;
    m_transitionProgress = 0.0f;
    m_transitionAudioActive = (m_transitionOutChannelId != m_transitionInChannelId);
    updateTallyAndAfv();

    if (useStinger) {
        m_stingerMidpointSwapped = false;
        m_switcher->setTransitionType("stinger");
        m_switcher->setStingerDuration(m_stingerDurationMs);
        m_stingerAnim->stop();
        m_stingerAnim->setStartValue(0.002);
        m_stingerAnim->setEndValue(0.998);
        m_stingerAnim->setDuration(std::max(100, m_stingerDurationMs));
        m_stingerAnim->start();
        return;
    }

    if (m_transitionType == QLatin1String("merge") && m_programChannelId != m_previewChannelId) {
        const int durMs = std::max(80, static_cast<int>(std::lround(dur)));
        const videoProps vp = getVideoProps(m_videoFormat.setVideoFormat);
        const float w = vp.width > 0 ? static_cast<float>(vp.width) : 1920.0f;
        const float h = vp.height > 0 ? static_cast<float>(vp.height) : 1080.0f;
        const QString oldPgm = m_programChannelId;
        const QString newPgm = m_previewChannelId;
        ChannelStrip *pgmStrip = findChannel(oldPgm);
        ChannelStrip *pvwStrip = incoming;

        auto startAudioFade = [this, durMs]() {
            if (!m_transitionAudioActive || !m_audioXfadeAnim)
                return;
            m_audioXfadeAnim->stop();
            m_audioXfadeAnim->setStartValue(0.0);
            m_audioXfadeAnim->setEndValue(1.0);
            m_audioXfadeAnim->setDuration(durMs);
            m_audioXfadeAnim->start();
        };

        auto isProgBus = [](const OutputMixerEntry &out) {
            return out.active && out.mixer &&
                   out.baseMode == OutputVideoSource::ProgramClean;
        };

        const int ovIdx = findOverlayForChannel(newPgm);
        if (ovIdx >= 0 && m_overlays[ovIdx].onAir) {
            const std::string layerId = "ov_" + std::to_string(ovIdx + 1);
            bool animatedAny = false;
            for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                auto &out = m_outputs[b];
                if (!out.active || !out.mixer)
                    continue;
                if (out.mixer->getLayer(layerId)) {
                    out.mixer->updateLayer(layerId, 0.0f, 0.0f, w, h, 255,
                                           0.0f, 0.0f, 0.0f, 0.0f, durMs);
                    animatedAny = true;
                }
            }
            if (animatedAny) {
                startAudioFade();
                QTimer::singleShot(durMs + 15, this, [this, token, ovIdx, oldPgm, newPgm]() {
                    if (token != m_transitionToken)
                        return;
                    ChannelStrip *newPgmStrip = findChannel(newPgm);
                    ChannelStrip *oldPgmStrip = findChannel(oldPgm);
                    m_programChannelId = newPgm;
                    m_previewChannelId = oldPgm;
                    if (m_switcher) {
                        m_switcher->setProgram(newPgmStrip ? newPgmStrip->outputObject() : nullptr);
                        m_switcher->setPreview(oldPgmStrip ? oldPgmStrip->outputObject() : nullptr);
                        m_switcher->setTransition(0.0f);
                    }
                    m_overlays[ovIdx].onAir = false;
                    emit dskStateChanged(ovIdx, false);
                    m_autoTransitionPending = false;
                    resetTransitionAudioState();
                    syncAllOutputs(false);
                    handleProgramTransitionEffects(oldPgm, m_programChannelId);
                    updateTallyAndAfv();
                });
                return;
            }
        }

        const int oldOvIdx = findOverlayForChannel(oldPgm);
        if (oldOvIdx >= 0 && !m_overlays[oldOvIdx].onAir &&
            pgmStrip && pgmStrip->supportsOverlayTransform() &&
            pgmStrip->outputObject() && pvwStrip && pvwStrip->outputObject()) {
            const OverlayTransform &ot = pgmStrip->overlayTransform();
            const bool isPipRect =
                (ot.width < 0.995f || ot.height < 0.995f ||
                 ot.posX > 0.005f || ot.posY > 0.005f ||
                 ot.cropLeft > 0.005f || ot.cropRight > 0.005f ||
                 ot.cropTop > 0.005f || ot.cropBottom > 0.005f);
            if (isPipRect) {
                LObject *srcObj = pgmStrip->outputObject();
                const float ox = ot.posX * w;
                const float ow = std::max(16.0f, ot.width * w);
                const float oh = std::max(16.0f, ot.height * h);
                const float oy = h - (ot.posY * h) - oh;
                const float lSrcW = (srcObj->getWidth() > 0) ? static_cast<float>(srcObj->getWidth()) : w;
                const float lSrcH = (srcObj->getHeight() > 0) ? static_cast<float>(srcObj->getHeight()) : h;
                const float cropL = std::clamp(ot.cropLeft, 0.0f, 0.9f) * lSrcW;
                const float cropR = std::clamp(ot.cropRight, 0.0f, 0.9f) * lSrcW;
                const float cropT = std::clamp(ot.cropTop, 0.0f, 0.9f) * lSrcH;
                const float cropB = std::clamp(ot.cropBottom, 0.0f, 0.9f) * lSrcH;

                for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                    auto &out = m_outputs[b];
                    if (!isProgBus(out))
                        continue;
                    LLayerItem *fg = out.mixer->addLayer(
                        "merge_fg", srcObj, 9, 0.0f, 0.0f, 255, w, h,
                        0.0f, 0.0f, 0.0f, 0.0f, ot.borderSize,
                        ot.borderColor.toStdString(), false, 0);
                    if (fg) {
                        fg->refCanvasW = static_cast<int>(w);
                        fg->refCanvasH = static_cast<int>(h);
                    }
                    out.mixer->setLayerBorderRadius("merge_fg", 0);
                }
                if (m_switcher) {
                    m_switcher->setProgram(pvwStrip->outputObject());
                    m_switcher->setTransition(0.0f);
                }
                for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                    auto &out = m_outputs[b];
                    if (!isProgBus(out))
                        continue;
                    out.mixer->updateLayer("merge_fg", ox, oy, ow, oh, 255,
                                           cropT, cropB, cropL, cropR, durMs);
                    out.mixer->setLayerBorderRadius("merge_fg", ot.borderRadius);
                }
                startAudioFade();
                QTimer::singleShot(durMs + 15, this, [this, token, oldOvIdx, oldPgm, newPgm]() {
                    if (token != m_transitionToken)
                        return;
                    ChannelStrip *newPgmStrip = findChannel(newPgm);
                    ChannelStrip *oldPgmStrip = findChannel(oldPgm);
                    m_programChannelId = newPgm;
                    m_previewChannelId = oldPgm;
                    if (m_switcher) {
                        m_switcher->setProgram(newPgmStrip ? newPgmStrip->outputObject() : nullptr);
                        m_switcher->setPreview(oldPgmStrip ? oldPgmStrip->outputObject() : nullptr);
                        m_switcher->setTransition(0.0f);
                    }
                    m_overlays[oldOvIdx].onAir = true;
                    emit dskStateChanged(oldOvIdx, true);
                    syncAllOutputs(false);
                    for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                        if (m_outputs[b].mixer)
                            m_outputs[b].mixer->removeLayer("merge_fg");
                    }
                    m_autoTransitionPending = false;
                    resetTransitionAudioState();
                    handleProgramTransitionEffects(oldPgm, m_programChannelId);
                    updateTallyAndAfv();
                });
                return;
            }
        }

        if (pgmStrip && pgmStrip->isScene() && pvwStrip && pvwStrip->outputObject()) {
            const SceneSubLayer *matchLayer = nullptr;
            for (const auto &sl : pgmStrip->subLayers()) {
                if (sl.imagePath.isEmpty() && sl.sourceChannelId == newPgm) {
                    matchLayer = &sl;
                    break;
                }
            }
            if (matchLayer) {
                LObject *srcObj = pvwStrip->outputObject();
                const float lSrcW = (srcObj->getWidth() > 0) ? static_cast<float>(srcObj->getWidth()) : w;
                const float lSrcH = (srcObj->getHeight() > 0) ? static_cast<float>(srcObj->getHeight()) : h;
                const float cropL = std::clamp(matchLayer->cropLeft, 0.0f, 0.9f) * lSrcW;
                const float cropR = std::clamp(matchLayer->cropRight, 0.0f, 0.9f) * lSrcW;
                const float cropT = std::clamp(matchLayer->cropTop, 0.0f, 0.9f) * lSrcH;
                const float cropB = std::clamp(matchLayer->cropBottom, 0.0f, 0.9f) * lSrcH;
                const float startY = h - matchLayer->posY - matchLayer->height;

                for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                    auto &out = m_outputs[b];
                    if (!isProgBus(out))
                        continue;
                    LLayerItem *fg = out.mixer->addLayer(
                        "merge_fg", srcObj, 9, matchLayer->posX, startY, 255,
                        matchLayer->width, matchLayer->height, cropT, cropB, cropL, cropR,
                        matchLayer->borderSize, matchLayer->borderColor.toStdString(), false, 0);
                    if (fg) {
                        fg->refCanvasW = static_cast<int>(w);
                        fg->refCanvasH = static_cast<int>(h);
                    }
                    out.mixer->setLayerBorderRadius("merge_fg", matchLayer->borderRadius);
                    out.mixer->updateLayer("merge_fg", 0.0f, 0.0f, w, h, 255,
                                           0.0f, 0.0f, 0.0f, 0.0f, durMs);
                }
                startAudioFade();
                QTimer::singleShot(durMs + 15, this, [this, token, oldPgm, newPgm]() {
                    if (token != m_transitionToken)
                        return;
                    ChannelStrip *newPgmStrip = findChannel(newPgm);
                    ChannelStrip *oldPgmStrip = findChannel(oldPgm);
                    m_programChannelId = newPgm;
                    m_previewChannelId = oldPgm;
                    if (m_switcher) {
                        m_switcher->setProgram(newPgmStrip ? newPgmStrip->outputObject() : nullptr);
                        m_switcher->setPreview(oldPgmStrip ? oldPgmStrip->outputObject() : nullptr);
                        m_switcher->setTransition(0.0f);
                    }
                    for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                        if (m_outputs[b].mixer)
                            m_outputs[b].mixer->removeLayer("merge_fg");
                    }
                    m_autoTransitionPending = false;
                    resetTransitionAudioState();
                    syncAllOutputs(false);
                    handleProgramTransitionEffects(oldPgm, m_programChannelId);
                    updateTallyAndAfv();
                });
                return;
            }
        }

        if (pvwStrip && pvwStrip->isScene() && pgmStrip && pgmStrip->outputObject()) {
            const SceneSubLayer *matchLayer = nullptr;
            for (const auto &sl : pvwStrip->subLayers()) {
                if (sl.imagePath.isEmpty() && sl.sourceChannelId == oldPgm) {
                    matchLayer = &sl;
                    break;
                }
            }
            if (matchLayer) {
                LObject *srcObj = pgmStrip->outputObject();
                const float lSrcW = (srcObj->getWidth() > 0) ? static_cast<float>(srcObj->getWidth()) : w;
                const float lSrcH = (srcObj->getHeight() > 0) ? static_cast<float>(srcObj->getHeight()) : h;
                const float cropL = std::clamp(matchLayer->cropLeft, 0.0f, 0.9f) * lSrcW;
                const float cropR = std::clamp(matchLayer->cropRight, 0.0f, 0.9f) * lSrcW;
                const float cropT = std::clamp(matchLayer->cropTop, 0.0f, 0.9f) * lSrcH;
                const float cropB = std::clamp(matchLayer->cropBottom, 0.0f, 0.9f) * lSrcH;
                const float targetY = h - matchLayer->posY - matchLayer->height;

                for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                    auto &out = m_outputs[b];
                    if (!isProgBus(out))
                        continue;
                    LLayerItem *fg = out.mixer->addLayer(
                        "merge_fg", srcObj, 9, 0.0f, 0.0f, 255, w, h,
                        0.0f, 0.0f, 0.0f, 0.0f, matchLayer->borderSize,
                        matchLayer->borderColor.toStdString(), false, 0);
                    if (fg) {
                        fg->refCanvasW = static_cast<int>(w);
                        fg->refCanvasH = static_cast<int>(h);
                    }
                    out.mixer->setLayerBorderRadius("merge_fg", 0);
                }
                if (m_switcher) {
                    m_switcher->setProgram(pvwStrip->outputObject());
                    m_switcher->setTransition(0.0f);
                }
                for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                    auto &out = m_outputs[b];
                    if (!isProgBus(out))
                        continue;
                    out.mixer->updateLayer("merge_fg", matchLayer->posX, targetY,
                                           matchLayer->width, matchLayer->height, 255,
                                           cropT, cropB, cropL, cropR, durMs);
                    out.mixer->setLayerBorderRadius("merge_fg", matchLayer->borderRadius);
                }
                startAudioFade();
                QTimer::singleShot(durMs + 15, this, [this, token, oldPgm, newPgm]() {
                    if (token != m_transitionToken)
                        return;
                    ChannelStrip *newPgmStrip = findChannel(newPgm);
                    ChannelStrip *oldPgmStrip = findChannel(oldPgm);
                    m_programChannelId = newPgm;
                    m_previewChannelId = oldPgm;
                    if (m_switcher) {
                        m_switcher->setProgram(newPgmStrip ? newPgmStrip->outputObject() : nullptr);
                        m_switcher->setPreview(oldPgmStrip ? oldPgmStrip->outputObject() : nullptr);
                        m_switcher->setTransition(0.0f);
                    }
                    for (int b = 0; b < NUM_OUTPUT_BUSES; ++b) {
                        if (m_outputs[b].mixer)
                            m_outputs[b].mixer->removeLayer("merge_fg");
                    }
                    m_autoTransitionPending = false;
                    resetTransitionAudioState();
                    syncAllOutputs(false);
                    handleProgramTransitionEffects(oldPgm, m_programChannelId);
                    updateTallyAndAfv();
                });
                return;
            }
        }
    }

    m_autoTransActiveToken = token;
    m_autoTransAnim->stop();
    m_autoTransAnim->setStartValue(0.0);
    m_autoTransAnim->setEndValue(1.0);
    m_autoTransAnim->setDuration(std::max(40, static_cast<int>(std::lround(dur))));
    m_autoTransAnim->start();
}

void BroadcastEngine::setTBarProgress(float progress01) {
    stopAutoTransitionAnim();
    if (m_autoTransitionPending) {
        ++m_transitionToken;
        m_autoTransitionPending = false;
    }
    const float p = std::clamp(progress01, 0.0f, 1.0f);
    if (m_switcher) {
        m_switcher->setTransition(p);
    }
    if (m_audioXfadeAnim && m_audioXfadeAnim->state() == QAbstractAnimation::Running) {
        m_audioXfadeAnim->stop();
    }
    if (p <= 0.001f) {
        if (m_transitionAudioActive) {
            resetTransitionAudioState();
            updateTallyAndAfv();
        }
    } else {
        if (!m_transitionAudioActive && !m_autoTransitionPending && m_programChannelId != m_previewChannelId) {
            m_transitionOutChannelId = m_programChannelId;
            m_transitionInChannelId = m_previewChannelId;
            m_transitionAudioActive = true;
        }
        if (m_transitionAudioActive) {
            m_transitionProgress = p;
            applyTransitionAudioCrossfade();
        }
    }
}

void BroadcastEngine::setTransitionType(const QString &type, const QString &arg) {
    m_transitionType = type;
    if (m_switcher) {
        const QString engineType = (type == QLatin1String("merge")) ? QStringLiteral("fade") : type;
        m_switcher->setTransitionType(engineType.toStdString(), arg.toStdString());
    }
}

LObject *BroadcastEngine::presetPreviewSource() const {
    return m_switcher ? m_switcher->getPreviewOutput() : nullptr;
}

LObject *BroadcastEngine::programCleanSource() const {
    return m_switcher.get();
}

LObject *BroadcastEngine::programDirtySource() {
    LMixer *pgmMix = outputMixer(0);
    return pgmMix ? static_cast<LObject *>(pgmMix) : static_cast<LObject *>(m_switcher.get());
}

const OverlaySlot &BroadcastEngine::overlaySlot(int overlayIndex) const {
    return m_overlays[std::clamp(overlayIndex, 0, MAX_OVERLAYS - 1)];
}

int BroadcastEngine::findOverlayForChannel(const QString &channelId) const {
    if (channelId.isEmpty())
        return -1;
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        if (m_overlays[i].sourceId == channelId)
            return i;
    }
    return -1;
}

void BroadcastEngine::assignOverlay(int overlayIndex, const QString &fillChannelId, const QString &keyChannelId, int rateMs) {
    if (overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return;

    auto &slot = m_overlays[overlayIndex];
    if (fillChannelId.isEmpty()) {
        if (!isOverlayActive(overlayIndex) && !isOverlayOutPending(overlayIndex)) {
            unassignOverlay(overlayIndex);
        }
        return;
    }

    // Do not overwrite an overlay slot already occupied by another channel
    if (!slot.sourceId.isEmpty() && slot.sourceId != fillChannelId) {
        return;
    }

    // Enforce at most one overlay slot per Mixer Scene / GFX channel
    const int existingIdx = findOverlayForChannel(fillChannelId);
    if (existingIdx >= 0 && existingIdx != overlayIndex) {
        return;
    }

    ChannelStrip *fillStrip = findChannel(fillChannelId);
    if (!fillStrip || !fillStrip->canOverlay()) {
        return;
    }
    ChannelStrip *keyStrip = keyChannelId.isEmpty() ? nullptr : findChannel(keyChannelId);
    slot.sourceId = fillChannelId;
    slot.keySourceId = keyStrip ? keyChannelId : QString();
    slot.fillObject = fillStrip->outputObject();
    slot.keyObject = keyStrip ? keyStrip->outputObject() : nullptr;
    slot.nativeGfxAnim = fillStrip->isAnimatedGraphic();
    slot.rateMs = (rateMs >= 0) ? std::max(0, rateMs) : m_overlayDurationMs;
    syncAllOutputs(false);
    emit dskStateChanged(overlayIndex, slot.onAir);
}

void BroadcastEngine::clearPendingOverlayIn(int overlayIndex) {
    if (overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return;
    PendingOverlayIn old = std::move(m_pendingOverlayIn[overlayIndex]);
    m_pendingOverlayIn[overlayIndex] = {};
    if (old.cancelSink) {
        old.cancelSink();
    }
    if (old.watchedSource && old.readySink) {
        old.watchedSource->removeSink(old.readySink.get());
    }
}

void BroadcastEngine::completePendingOverlayIn(int overlayIndex) {
    if (overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return;
    if (!m_pendingOverlayIn[overlayIndex].active)
        return;
    clearPendingOverlayIn(overlayIndex);
    auto &slot = m_overlays[overlayIndex];
    if (!slot.fillObject || m_pendingOverlayOut[overlayIndex].active)
        return;
    slot.onAir = true;
    syncAllOutputs(false);
    updateTallyAndAfv();
}

void BroadcastEngine::unassignOverlay(int overlayIndex) {
    if (overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return;
    clearPendingOverlayIn(overlayIndex);
    m_pendingOverlayOut[overlayIndex] = {};
    auto &slot = m_overlays[overlayIndex];
    slot.onAir = false;
    slot.nativeGfxAnim = false;
    slot.sourceId.clear();
    slot.keySourceId.clear();
    slot.fillObject = nullptr;
    slot.keyObject = nullptr;
    syncAllOutputs(false);
    updateTallyAndAfv();
    emit dskStateChanged(overlayIndex, false);
}

bool BroadcastEngine::isOverlayActive(int overlayIndex) const {
    if (overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return false;
    return (m_overlays[overlayIndex].onAir || m_pendingOverlayIn[overlayIndex].active) &&
           !m_pendingOverlayOut[overlayIndex].active;
}

bool BroadcastEngine::isOverlayOutPending(int overlayIndex) const {
    if (overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return false;
    return m_pendingOverlayOut[overlayIndex].active;
}

void BroadcastEngine::setOverlayOnAir(int overlayIndex, bool wantOnAir, bool smoothFade, bool unassignAfterOff) {
    if (overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return;

    auto &slot = m_overlays[overlayIndex];
    ChannelStrip *fillStrip = findChannel(slot.sourceId);

    if (wantOnAir) {
        if (!fillStrip || !slot.fillObject)
            return;

        clearPendingOverlayIn(overlayIndex);
        m_pendingOverlayOut[overlayIndex] = {};
        const bool isAnimGfx = fillStrip->isAnimatedGraphic();
        slot.nativeGfxAnim = isAnimGfx;

        if (isAnimGfx) {
            if (fillStrip->hasGfxInAnimation() && fillStrip->characterSource() && !slot.onAir) {
                slot.onAir = false;
                syncAllOutputs(false);
                fillStrip->playGfxIn();
                QPointer<BroadcastEngine> engPtr(this);
                auto sink = std::make_shared<OverlayInReadySink>(
                    fillStrip->characterSource(), engPtr, [engPtr, overlayIndex]() {
                        if (engPtr)
                            engPtr->completePendingOverlayIn(overlayIndex);
                    });
                auto &pendIn = m_pendingOverlayIn[overlayIndex];
                pendIn.active = true;
                pendIn.elapsedMs = 0;
                pendIn.maxWaitMs = 150;
                pendIn.watchedSource = slot.fillObject;
                pendIn.readySink = sink;
                pendIn.cancelSink = [sink]() { sink->cancel(); };
                slot.fillObject->addSink(sink.get());
                if (m_overlayAnimTimer && !m_overlayAnimTimer->isActive()) {
                    m_overlayAnimTimer->start(20);
                }
            } else {
                fillStrip->playGfxIn();
                slot.onAir = true;
                syncAllOutputs(false);
            }
        } else {
            slot.onAir = true;
            syncAllOutputs(smoothFade);
        }
        updateTallyAndAfv();
        emit dskStateChanged(overlayIndex, true);
        return;
    }

    clearPendingOverlayIn(overlayIndex);

    // Play GFX / CG OUT animation before hiding
    if (fillStrip && fillStrip->isAnimatedGraphic() && fillStrip->hasGfxOutAnimation() && slot.onAir) {
        if (!m_pendingOverlayOut[overlayIndex].active) {
            fillStrip->playGfxOut();
            const double masterFps = m_videoFormat.fps > 0.0 ? m_videoFormat.fps : 50.0;
            const int maxMs = fillStrip->graphicOutDurationMs(masterFps);
            m_pendingOverlayOut[overlayIndex] = {true, true, unassignAfterOff, 0, maxMs};
        } else {
            m_pendingOverlayOut[overlayIndex].unassignWhenDone |= unassignAfterOff;
        }
        if (m_overlayAnimTimer && !m_overlayAnimTimer->isActive()) {
            m_overlayAnimTimer->start(20);
        }
        emit dskStateChanged(overlayIndex, false);
        return;
    }

    if (fillStrip && fillStrip->isAnimatedGraphic()) {
        fillStrip->playGfxOut();
    }

    if (smoothFade && unassignAfterOff && slot.onAir && slot.rateMs > 0) {
        slot.onAir = false;
        syncAllOutputs(true);
        updateTallyAndAfv();
        m_pendingOverlayOut[overlayIndex] = {true, false, true, 0, slot.rateMs + 50};
        if (m_overlayAnimTimer && !m_overlayAnimTimer->isActive()) {
            m_overlayAnimTimer->start(20);
        }
        emit dskStateChanged(overlayIndex, false);
        return;
    }

    if (unassignAfterOff) {
        unassignOverlay(overlayIndex);
        if (fillStrip && fillStrip->isAnimatedGraphic()) {
            fillStrip->parkGfxPreview();
        }
    } else {
        m_pendingOverlayOut[overlayIndex] = {};
        slot.onAir = false;
        syncAllOutputs(smoothFade);
        if (fillStrip && fillStrip->isAnimatedGraphic()) {
            fillStrip->parkGfxPreview();
        }
        updateTallyAndAfv();
        emit dskStateChanged(overlayIndex, false);
    }
}

void BroadcastEngine::onOverlayAnimTick() {
    bool anyActive = false;
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        auto &pendIn = m_pendingOverlayIn[i];
        if (pendIn.active) {
            pendIn.elapsedMs += 20;
            if (pendIn.elapsedMs >= pendIn.maxWaitMs) {
                completePendingOverlayIn(i);
            } else {
                anyActive = true;
            }
        }

        auto &pend = m_pendingOverlayOut[i];
        if (!pend.active)
            continue;

        pend.elapsedMs += 20;
        const QString srcId = m_overlays[i].sourceId;
        ChannelStrip *fs = findChannel(srcId);

        bool done = (pend.elapsedMs >= pend.maxDurationMs);
        if (pend.isGfx) {
            if (!fs || !fs->isAnimatedGraphic() || fs->isGfxPlaybackFinished()) {
                done = true;
            }
        }

        if (done) {
            const bool doUnassign = pend.unassignWhenDone;
            pend = {};
            m_overlays[i].onAir = false;
            if (doUnassign) {
                m_overlays[i].nativeGfxAnim = false;
                m_overlays[i].sourceId.clear();
                m_overlays[i].keySourceId.clear();
                m_overlays[i].fillObject = nullptr;
                m_overlays[i].keyObject = nullptr;
            }
            syncAllOutputs(false);
            if (fs && fs->isAnimatedGraphic()) {
                fs->parkGfxPreview();
            }
            updateTallyAndAfv();
            emit dskStateChanged(i, false);
        } else {
            anyActive = true;
        }
    }

    if (!anyActive && m_overlayAnimTimer) {
        m_overlayAnimTimer->stop();
    }
}

bool BroadcastEngine::toggleOverlayCut(int overlayIndex) {
    const bool nextState = !isOverlayActive(overlayIndex);
    setOverlayOnAir(overlayIndex, nextState, false, false);
    return nextState;
}

bool BroadcastEngine::toggleOverlayAuto(int overlayIndex) {
    const bool nextState = !isOverlayActive(overlayIndex);
    setOverlayOnAir(overlayIndex, nextState, true, false);
    return nextState;
}

LMixer *BroadcastEngine::outputMixer(int index) {
    if (index < 0 || index >= NUM_OUTPUT_BUSES)
        return nullptr;
    auto &out = m_outputs[index];
    out.active = true;
    if (!out.mixer) {
        out.mixer = std::make_unique<LMixer>();
        out.mixer->setProps("bg.alpha", "true");
        out.mixer->setProps("scale_mode", "canvas");
        out.mixer->setProps("passthrough", "true");
        out.mixer->setVideoFormat(m_videoFormat);
        out.mixer->setAudioFormat(m_audioFormat);
        syncSingleOutputMixer(index, false);
    }
    return out.mixer.get();
}

OutputVideoSource BroadcastEngine::outputVideoSource(int index) const {
    if (index < 0 || index >= NUM_OUTPUT_BUSES)
        return OutputVideoSource::ProgramClean;
    return m_outputs[index].baseMode;
}

QString BroadcastEngine::outputDirectChannelId(int index) const {
    if (index < 0 || index >= NUM_OUTPUT_BUSES)
        return QString();
    return m_outputs[index].directChannelId;
}

bool BroadcastEngine::isOutputOverlayEnabled(int index, int overlayIndex) const {
    if (index < 0 || index >= NUM_OUTPUT_BUSES || overlayIndex < 0 || overlayIndex >= MAX_OVERLAYS)
        return false;
    return (m_outputs[index].overlayMask & (1u << overlayIndex)) != 0;
}

void BroadcastEngine::configureOutputMixer(int index, OutputVideoSource mode, const QString &directChannelId, uint8_t overlayMask) {
    if (index < 0 || index >= NUM_OUTPUT_BUSES)
        return;
    auto &out = m_outputs[index];
    out.baseMode = mode;
    out.directChannelId = directChannelId;
    out.overlayMask = overlayMask;
    refreshOutputRouting();
}

LObject *BroadcastEngine::resolveOutputBaseObject(const OutputMixerEntry &entry) const {
    switch (entry.baseMode) {
        case OutputVideoSource::ProgramClean:
            return m_switcher.get();
        case OutputVideoSource::Preview:
            return presetPreviewSource();
        case OutputVideoSource::Multiview:
            return m_multiview.get();
        case OutputVideoSource::DirectChannel: {
            ChannelStrip *ch = findChannel(entry.directChannelId);
            return (ch && ch->hasVideo()) ? ch->outputObject() : m_switcher.get();
        }
    }
    return m_switcher.get();
}

void BroadcastEngine::syncSingleOutputMixer(int index, bool animateOverlays) {
    if (index < 0 || index >= NUM_OUTPUT_BUSES)
        return;
    auto &out = m_outputs[index];
    if (!out.active || !out.mixer)
        return;

    const videoProps vp = getVideoProps(m_videoFormat.setVideoFormat);
    const float w = vp.width > 0 ? static_cast<float>(vp.width) : 1920.0f;
    const float h = vp.height > 0 ? static_cast<float>(vp.height) : 1080.0f;

    LObject *baseObj = resolveOutputBaseObject(out);
    if (baseObj) {
        LLayerItem *baseItem = out.mixer->addLayer(
            "base", baseObj, 0, 0.0f, 0.0f, 255, w, h, false, 0);
        if (baseItem) {
            baseItem->refCanvasW = static_cast<int>(w);
            baseItem->refCanvasH = static_cast<int>(h);
        }
    } else {
        out.mixer->removeLayer("base");
    }

    // Main LAudioMixer feeds ALL output LMixers directly via addAudioLayer
    if (m_mainAudioMixer) {
        out.mixer->addAudioLayer("pgm_audio", m_mainAudioMixer.get(), 100);
    } else {
        out.mixer->removeLayer("pgm_audio");
    }

    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        const std::string layerId = "ov_" + std::to_string(i + 1);
        const OverlaySlot &slot = m_overlays[i];
        const bool allowed = ((out.overlayMask & (1u << i)) != 0) && (slot.fillObject != nullptr);

        if (!allowed) {
            out.mixer->removeLayer(layerId);
            continue;
        }

        const int targetAlpha = slot.onAir ? slot.alpha : 0;
        const bool useFade = animateOverlays && !slot.nativeGfxAnim && slot.rateMs > 0;
        ChannelStrip *fillStrip = findChannel(slot.sourceId);

        float ox = 0.0f;
        float oy = 0.0f;
        float ow = w;
        float oh = h;
        float cropPxT = 0.0f;
        float cropPxB = 0.0f;
        float cropPxL = 0.0f;
        float cropPxR = 0.0f;
        int borderSize = 0;
        std::string borderColor = "#ffffff";
        int borderRadius = 0;

        if (fillStrip && fillStrip->supportsOverlayTransform()) {
            const OverlayTransform &ot = fillStrip->overlayTransform();
            ox = ot.posX * w;
            ow = std::max(16.0f, ot.width * w);
            oh = std::max(16.0f, ot.height * h);
            oy = h - (ot.posY * h) - oh;
            const float lSrcW = (slot.fillObject->getWidth() > 0) ? static_cast<float>(slot.fillObject->getWidth()) : w;
            const float lSrcH = (slot.fillObject->getHeight() > 0) ? static_cast<float>(slot.fillObject->getHeight()) : h;
            cropPxL = std::clamp(ot.cropLeft, 0.0f, 0.9f) * lSrcW;
            cropPxR = std::clamp(ot.cropRight, 0.0f, 0.9f) * lSrcW;
            cropPxT = std::clamp(ot.cropTop, 0.0f, 0.9f) * lSrcH;
            cropPxB = std::clamp(ot.cropBottom, 0.0f, 0.9f) * lSrcH;
            borderSize = ot.borderSize;
            borderColor = ot.borderColor.toStdString();
            borderRadius = ot.borderRadius;
        }

        LLayerItem *existing = out.mixer->getLayer(layerId);
        if (existing && (existing->pObj != slot.fillObject || existing->pKeyObj != slot.keyObject ||
                         (!slot.keyObject && existing->borderColor != borderColor))) {
            out.mixer->removeLayer(layerId);
            existing = nullptr;
        }

        if (!existing) {
            if (slot.keyObject) {
                existing = out.mixer->addDSK(layerId, slot.fillObject, slot.keyObject, 10 + i, ox, oy,
                                           useFade ? 0 : targetAlpha, ow, oh);
            } else {
                existing = out.mixer->addLayer(layerId, slot.fillObject, 10 + i, ox, oy,
                                             useFade ? 0 : targetAlpha, ow, oh,
                                             cropPxT, cropPxB, cropPxL, cropPxR,
                                             borderSize, borderColor, false, 0);
                out.mixer->setLayerBorderRadius(layerId, borderRadius);
            }
            if (existing) {
                existing->refCanvasW = static_cast<int>(w);
                existing->refCanvasH = static_cast<int>(h);
                existing->show = true;
            }
        } else {
            existing->show = true;
            existing->borderSize = borderSize;
            if (!slot.keyObject) {
                out.mixer->setLayerBorderRadius(layerId, borderRadius);
            }
        }

        if (useFade) {
            out.mixer->updateLayer(layerId, ox, oy, ow, oh, targetAlpha,
                                   cropPxT, cropPxB, cropPxL, cropPxR, slot.rateMs);
        } else if (existing) {
            out.mixer->updateLayer(layerId, ox, oy, ow, oh, targetAlpha,
                                   cropPxT, cropPxB, cropPxL, cropPxR, 0);
            existing->animating = false;
            existing->alpha = targetAlpha;
            existing->show = (targetAlpha > 0);
        }
    }
}

void BroadcastEngine::refreshOutputRouting() {
    updateMultiviewLifecycle(false);
    for (int i = 0; i < NUM_OUTPUT_BUSES; ++i) {
        syncSingleOutputMixer(i, false);
    }
    syncAllActiveDisplayOutputs();
    updateMultiviewLifecycle(true);
}

void BroadcastEngine::syncAllOutputs(bool animateOverlays) {
    for (int i = 0; i < NUM_OUTPUT_BUSES; ++i) {
        syncSingleOutputMixer(i, animateOverlays);
    }
}

void BroadcastEngine::resetTransitionAudioState() {
    if (m_audioXfadeAnim && m_audioXfadeAnim->state() == QAbstractAnimation::Running) {
        m_audioXfadeAnim->stop();
    }
    m_transitionAudioActive = false;
    m_transitionProgress = 0.0f;
    m_transitionOutChannelId.clear();
    m_transitionInChannelId.clear();
}

bool BroadcastEngine::isChannelUsedByBus(const QString &busChannelId, const QString &targetChannelId) const {
    if (busChannelId.isEmpty() || targetChannelId.isEmpty())
        return false;
    if (busChannelId == targetChannelId)
        return true;
    if (const ChannelStrip *bus = findChannel(busChannelId)) {
        if (bus->isScene()) {
            for (const auto &sl : bus->subLayers()) {
                if (sl.sourceChannelId == targetChannelId && sl.alpha > 0)
                    return true;
            }
        }
    }
    return false;
}

bool BroadcastEngine::isChannelInActiveOverlay(const ChannelStrip *strip) const {
    if (!strip)
        return false;
    const QString cid = strip->id();
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        const OverlaySlot &s = m_overlays[i];
        if (!s.onAir || s.sourceId.isEmpty())
            continue;
        if (isChannelUsedByBus(s.sourceId, cid))
            return true;
    }
    return false;
}

float BroadcastEngine::channelTransitionGainFactor(const ChannelStrip *strip) const {
    if (!strip || !m_transitionAudioActive || strip->audioMode() != AudioActiveMode::Apv ||
        m_transitionOutChannelId == m_transitionInChannelId || isChannelInActiveOverlay(strip)) {
        return 1.0f;
    }
    const bool inOut = !m_transitionOutChannelId.isEmpty() && isChannelUsedByBus(m_transitionOutChannelId, strip->id());
    const bool inIn = !m_transitionInChannelId.isEmpty() && isChannelUsedByBus(m_transitionInChannelId, strip->id());
    if (inOut && inIn)
        return 1.0f;

    const float p = std::clamp(m_transitionProgress, 0.0f, 1.0f);
    constexpr float kHalfPi = 1.5707963267948966f;
    if (inOut)
        return std::cos(p * kHalfPi);
    if (inIn)
        return std::sin(p * kHalfPi);
    return 1.0f;
}

void BroadcastEngine::applyTransitionAudioCrossfade() {
    if (!m_mainAudioMixer)
        return;
    const int dstChMax = std::clamp(masterAudioChannels(), 2, 16);
    for (const auto &chPtr : m_channels) {
        ChannelStrip *ch = chPtr.get();
        if (!ch || !ch->hasAudio() || ch->audioMode() != AudioActiveMode::Apv)
            continue;
        const bool touchesTransition =
            isChannelUsedByBus(m_transitionOutChannelId, ch->id()) ||
            isChannelUsedByBus(m_transitionInChannelId, ch->id());
        if (!touchesTransition)
            continue;

        const bool stripAudible = isChannelAudibleOnMain(ch);
        const float factor = channelTransitionGainFactor(ch);
        const bool effectivelyAudible = stripAudible && (factor > 0.001f);
        const int srcChMax = std::clamp(ch->audioChannelCount(), 2, 16);
        const std::string id = ch->id().toStdString();
        auto stateIt = m_appliedAudioStates.find(ch->id());

        for (int c = 0; c < 16; ++c) {
            const int scaledGain = std::clamp(static_cast<int>(std::lround(ch->sourceChannelGain(c) * factor)), 0, 100);
            const bool unrouted = (c >= srcChMax) || !ch->hasAnyRouteForSource(c, dstChMax);
            const bool muteInMix = !effectivelyAudible || ch->sourceChannelMuted(c) || unrouted;
            m_mainAudioMixer->setChannelGain(id, c, scaledGain);
            m_mainAudioMixer->setChannelMute(id, c, muteInMix);
            if (stateIt != m_appliedAudioStates.end()) {
                stateIt->second.chGains[static_cast<size_t>(c)] = scaledGain;
                stateIt->second.chMutes[static_cast<size_t>(c)] = muteInMix;
            }
        }
        if (stateIt != m_appliedAudioStates.end()) {
            stateIt->second.effectivelyAudible = effectivelyAudible;
        }
    }
}

bool BroadcastEngine::isChannelLiveOnAir(const ChannelStrip *strip) const {
    if (!strip)
        return false;
    const QString cid = strip->id();
    if (cid == m_programChannelId)
        return true;
    if (m_autoTransitionPending && cid == m_previewChannelId)
        return true;
    if (m_transitionAudioActive &&
        (isChannelUsedByBus(m_transitionOutChannelId, cid) || isChannelUsedByBus(m_transitionInChannelId, cid)))
        return true;

    // Also count as On-Air if visible inside a live Program Scene or On-Air Overlay Scene
    if (const ChannelStrip *pgm = findChannel(m_programChannelId)) {
        if (pgm->isScene()) {
            for (const auto &sl : pgm->subLayers()) {
                if (sl.sourceChannelId == cid && sl.alpha > 0)
                    return true;
            }
        }
    }
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        const OverlaySlot &s = m_overlays[i];
        if (!s.onAir || s.sourceId.isEmpty())
            continue;
        if (s.sourceId == cid)
            return true;
        if (const ChannelStrip *ovStrip = findChannel(s.sourceId)) {
            if (ovStrip->isScene()) {
                for (const auto &sl : ovStrip->subLayers()) {
                    if (sl.sourceChannelId == cid && sl.alpha > 0)
                        return true;
                }
            }
        }
    }
    return false;
}

bool BroadcastEngine::isChannelAudibleOnMain(const ChannelStrip *strip) const {
    if (!strip || !strip->hasAudio())
        return false;
    if (strip->isMediaControllable() && !strip->isMediaPlaying())
        return false;
    switch (strip->audioMode()) {
        case AudioActiveMode::On:
            return true;
        case AudioActiveMode::Off:
            return false;
        case AudioActiveMode::Apv:
            return isChannelLiveOnAir(strip);
    }
    return false;
}

void BroadcastEngine::syncChannelAudioState(ChannelStrip *strip) {
    if (!strip || !strip->hasAudio() || !m_mainAudioMixer)
        return;

    const QString qid = strip->id();
    const std::string id = qid.toStdString();
    const bool stripAudible = isChannelAudibleOnMain(strip);
    const float xfadeFactor = channelTransitionGainFactor(strip);
    const bool effectivelyAudible = stripAudible && (xfadeFactor > 0.001f);
    const int srcChMax = std::clamp(strip->audioChannelCount(), 2, 16);
    const int dstChMax = std::clamp(masterAudioChannels(), 2, 16);

    std::vector<std::pair<int, int>> desiredRoutes;
    desiredRoutes.reserve(static_cast<size_t>(srcChMax) + strip->audioRoutes().size());
    for (int s = 0; s < srcChMax; ++s) {
        if (strip->channelMainSend(s)) {
            const int target = ((s % 2) == 0) ? 0 : std::min(1, dstChMax - 1);
            desiredRoutes.emplace_back(s, target);
        }
    }
    for (const auto &rt : strip->audioRoutes()) {
        if (rt.first >= 0 && rt.first < srcChMax && rt.second >= 0 && rt.second < dstChMax) {
            if (strip->channelMainSend(rt.first) && (rt.second == 0 || rt.second == 1))
                continue;
            desiredRoutes.push_back(rt);
        }
    }

    AppliedAudioMixState &state = m_appliedAudioStates[qid];
    const bool firstSync = !state.valid || (state.trackSource != strip->audioSource());
    bool uiStateChanged = firstSync ||
                          (state.effectivelyAudible != effectivelyAudible) ||
                          (state.audioMode != strip->audioMode());

    if (firstSync) {
        m_mainAudioMixer->setTrackPan(id, 0.0f);
        m_mainAudioMixer->setTrackMute(id, false);
    }
    if (firstSync || state.trackGain != strip->userGain()) {
        m_mainAudioMixer->setTrackGain(id, strip->userGain());
        state.trackGain = strip->userGain();
        uiStateChanged = true;
    }
    if (firstSync || state.trackDelayMs != strip->userDelayMs()) {
        m_mainAudioMixer->setTrackDelayMs(id, strip->userDelayMs());
        state.trackDelayMs = strip->userDelayMs();
        uiStateChanged = true;
    }
    if (firstSync || state.effectiveRoutes != desiredRoutes) {
        m_mainAudioMixer->clearRouting(id);
        for (const auto &rt : desiredRoutes) {
            m_mainAudioMixer->addRouting(id, rt.first, rt.second);
        }
        state.effectiveRoutes = std::move(desiredRoutes);
        uiStateChanged = true;
    }

    for (int ch = 0; ch < 16; ++ch) {
        const int scaledGain = std::clamp(static_cast<int>(std::lround(strip->sourceChannelGain(ch) * xfadeFactor)), 0, 100);
        if (firstSync || state.chGains[static_cast<size_t>(ch)] != scaledGain) {
            m_mainAudioMixer->setChannelGain(id, ch, scaledGain);
            state.chGains[static_cast<size_t>(ch)] = scaledGain;
        }
        const bool unrouted = (ch >= srcChMax) || !strip->hasAnyRouteForSource(ch, dstChMax);
        const bool muteInMix = !effectivelyAudible || strip->sourceChannelMuted(ch) || unrouted;
        if (firstSync || state.chMutes[static_cast<size_t>(ch)] != muteInMix) {
            m_mainAudioMixer->setChannelMute(id, ch, muteInMix);
            state.chMutes[static_cast<size_t>(ch)] = muteInMix;
            uiStateChanged = true;
        }
    }

    state.valid = true;
    state.trackSource = strip->audioSource();
    state.effectivelyAudible = effectivelyAudible;
    state.audioMode = strip->audioMode();

    if (uiStateChanged) {
        emit audioRoutingChanged(qid);
    }
}

void BroadcastEngine::setChannelGain(const QString &channelId, int gainPercent) {
    if (ChannelStrip *ch = findChannel(channelId)) {
        const int g = std::clamp(gainPercent, 0, 100);
        ch->setUserGain(g);
        if (m_mainAudioMixer && ch->hasAudio()) {
            m_mainAudioMixer->setTrackGain(ch->id().toStdString(), g);
        }
        auto it = m_appliedAudioStates.find(ch->id());
        if (it != m_appliedAudioStates.end()) {
            it->second.trackGain = g;
        }
        emit audioRoutingChanged(ch->id());
    }
}

void BroadcastEngine::setChannelDelayMs(const QString &channelId, int delayMs) {
    if (ChannelStrip *ch = findChannel(channelId)) {
        const int ms = std::clamp(delayMs, 0, 2000);
        ch->setUserDelayMs(ms);
        if (m_mainAudioMixer && ch->hasAudio()) {
            m_mainAudioMixer->setTrackDelayMs(ch->id().toStdString(), ms);
        }
        auto it = m_appliedAudioStates.find(ch->id());
        if (it != m_appliedAudioStates.end()) {
            it->second.trackDelayMs = ms;
        }
        emit audioRoutingChanged(ch->id());
    }
}

void BroadcastEngine::setChannelAudioMode(const QString &channelId, AudioActiveMode mode) {
    if (ChannelStrip *ch = findChannel(channelId)) {
        ch->setAudioMode(mode);
        syncChannelAudioState(ch);
    }
}

void BroadcastEngine::setSourceAudioChannelCount(const QString &channelId, int chCount) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip || strip->audioChannelCount() == chCount)
        return;

    const bool hadAudio = strip->hasAudio();
    const bool wasSolo = (m_soloPreviewChannelId == channelId);

    strip->setAudioChannelCount(chCount);
    m_appliedAudioStates.erase(channelId);

    if (m_mainAudioMixer) {
        if (!hadAudio && strip->hasAudio() && strip->audioSource()) {
            m_mainAudioMixer->addTrack(channelId.toStdString(), strip->audioSource());
            if (strip->isMediaPaused()) {
                strip->rawSource()->setSinksPaused(true);
            }
        } else if (hadAudio && !strip->hasAudio()) {
            m_mainAudioMixer->removeTrack(channelId.toStdString());
        }
        if (strip->hasAudio()) {
            syncChannelAudioState(strip);
        }
    }
    if (wasSolo && !strip->hasAudio()) {
        setSoloPreviewChannelId(QString());
    }
    updateTallyAndAfv();
}

void BroadcastEngine::setSourceChannelGain(const QString &channelId, int srcCh, int gainPercent) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip || srcCh < 0 || srcCh >= 16)
        return;
    const int g = std::clamp(gainPercent, 0, 100);
    strip->setSourceChannelGain(srcCh, g);
    const std::string sid = strip->id().toStdString();
    const float xfadeFactor = channelTransitionGainFactor(strip);
    const int scaledGain = std::clamp(static_cast<int>(std::lround(g * xfadeFactor)), 0, 100);
    auto stateIt = m_appliedAudioStates.find(strip->id());
    if (m_mainAudioMixer && strip->hasAudio()) {
        m_mainAudioMixer->setChannelGain(sid, srcCh, scaledGain);
        if (stateIt != m_appliedAudioStates.end()) {
            stateIt->second.chGains[static_cast<size_t>(srcCh)] = scaledGain;
        }
    }
    if (strip->isPairLinked(srcCh / 2)) {
        const int partner = srcCh ^ 1;
        strip->setSourceChannelGain(partner, g);
        if (m_mainAudioMixer && strip->hasAudio()) {
            m_mainAudioMixer->setChannelGain(sid, partner, scaledGain);
            if (stateIt != m_appliedAudioStates.end()) {
                stateIt->second.chGains[static_cast<size_t>(partner)] = scaledGain;
            }
        }
    }
    emit audioRoutingChanged(strip->id());
}

void BroadcastEngine::setSourceChannelMute(const QString &channelId, int srcCh, bool muted) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip || srcCh < 0 || srcCh >= 16)
        return;
    strip->setSourceChannelMuted(srcCh, muted);
    if (strip->isPairLinked(srcCh / 2)) {
        strip->setSourceChannelMuted(srcCh ^ 1, muted);
    }
    syncChannelAudioState(strip);
}

void BroadcastEngine::setSourcePairLinked(const QString &channelId, int pairIdx, bool linked) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip || pairIdx < 0 || pairIdx >= 8)
        return;
    strip->setPairLinked(pairIdx, linked);
    syncChannelAudioState(strip);
}

void BroadcastEngine::setSourceAudioRoute(const QString &channelId, int srcCh, int dstCh, bool enabled) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip)
        return;
    strip->setAudioRoute(srcCh, dstCh, enabled);
    syncChannelAudioState(strip);
}

void BroadcastEngine::setSourceStereoPairRoute(const QString &channelId, int srcPairIdx, int dstPairIdx, bool enabled) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip || srcPairIdx < 0 || srcPairIdx >= 8 || dstPairIdx < 0 || dstPairIdx >= 8)
        return;
    const int chA = 2 * srcPairIdx;
    const int chB = chA + 1;
    const int dstMax = std::clamp(masterAudioChannels(), 2, 16);
    const int outL = 2 * dstPairIdx;
    const int outR = std::min(outL + 1, dstMax - 1);
    if (outL >= dstMax)
        return;
    strip->setAudioRoute(chA, outL, enabled);
    if (chB < strip->audioChannelCount()) {
        strip->setAudioRoute(chB, outR, enabled);
    }
    syncChannelAudioState(strip);
}

void BroadcastEngine::setSourceMainPairRoute(const QString &channelId, int srcCh, bool enabled) {
    ChannelStrip *strip = findChannel(channelId);
    if (!strip)
        return;
    strip->setChannelMainSend(srcCh, enabled);
    if (strip->isPairLinked(srcCh / 2)) {
        strip->setChannelMainSend(srcCh ^ 1, enabled);
    }
    syncChannelAudioState(strip);
}

int BroadcastEngine::masterGain() const {
    return m_mainAudioMixer ? m_mainAudioMixer->getMasterGain() : 100;
}

void BroadcastEngine::setMasterGain(int gainPercent) {
    if (m_mainAudioMixer) {
        m_mainAudioMixer->setMasterGain(std::clamp(gainPercent, 0, 100));
    }
}

float BroadcastEngine::masterChannelLevel(int dstCh) const {
    return m_mainAudioMixer ? m_mainAudioMixer->getMasterLevel(dstCh) : 0.0f;
}

void BroadcastEngine::setMasterMute(bool muted) {
    if (m_mainAudioMixer) {
        m_mainAudioMixer->setMasterMute(muted);
    }
    if (m_switcher) {
        m_switcher->setMasterMute(muted);
    }
}

bool BroadcastEngine::isMasterMuted() const {
    return m_mainAudioMixer ? m_mainAudioMixer->getMasterMute() : false;
}

void BroadcastEngine::setMainAudioPreviewEnabled(bool enabled) {
    m_mainAudioPreviewEnabled = enabled;
    emit audioPreviewStateChanged();
}

void BroadcastEngine::setSoloPreviewChannelId(const QString &channelId) {
    ChannelStrip *strip = channelId.isEmpty() ? nullptr : findChannel(channelId);
    if (strip && !strip->hasAudio())
        strip = nullptr;
    m_soloPreviewChannelId = strip ? strip->id() : QString();
    emit audioPreviewStateChanged();
}

void BroadcastEngine::toggleChannelAudioPreview(const QString &channelId) {
    if (m_soloPreviewChannelId == channelId) {
        setSoloPreviewChannelId(QString());
    } else {
        setSoloPreviewChannelId(channelId);
    }
}

void BroadcastEngine::updateTallyAndAfv() {
    std::vector<ChannelStrip *> videoChannels;
    videoChannels.reserve(m_channels.size());
    for (size_t i = 0; i < m_channels.size(); ++i) {
        ChannelStrip *ch = m_channels[i].get();
        const bool onPgm = (ch->id() == m_programChannelId);
        const bool onPvw = (ch->id() == m_previewChannelId);
        ch->updateTally(onPgm, onPvw);
        syncChannelAudioState(ch);
        if (ch->hasVideo())
            videoChannels.push_back(ch);
    }

    if (m_multiview) {
        int mvRows = 2, mvCols = 4;
        multiviewGridDimensions(mvRows, mvCols);
        const size_t maxMvCells = static_cast<size_t>(mvRows * mvCols);
        for (size_t mvIdx = 0; mvIdx < maxMvCells && mvCols > 0; ++mvIdx) {
            const int row = static_cast<int>(mvIdx / static_cast<size_t>(mvCols)) + 1;
            const int col = static_cast<int>(mvIdx % static_cast<size_t>(mvCols)) + 1;
            const QString assigned = multiviewSlotSource(static_cast<int>(mvIdx));
            QString tallyId;
            if (assigned.isEmpty() || assigned == QLatin1String("__auto__")) {
                if (mvIdx < videoChannels.size())
                    tallyId = videoChannels[mvIdx]->id();
            } else if (assigned == QLatin1String("__pgm__")) {
                m_multiview->setGridPGM(row, col);
                continue;
            } else if (assigned == QLatin1String("__pvw__")) {
                m_multiview->setGridPVW(row, col);
                continue;
            } else if (!assigned.startsWith(QLatin1String("__"))) {
                tallyId = assigned;
            }
            if (!tallyId.isEmpty() && tallyId == m_programChannelId)
                m_multiview->setGridPGM(row, col);
            else if (!tallyId.isEmpty() && tallyId == m_previewChannelId)
                m_multiview->setGridPVW(row, col);
            else
                m_multiview->clearTally(row, col);
        }
        if (m_mvSwapPvwPgm) {
            m_multiview->setPVWSource(programDirtySource());
            m_multiview->setPGMSource(presetPreviewSource());
        } else {
            m_multiview->setPVWSource(presetPreviewSource());
            m_multiview->setPGMSource(programDirtySource());
        }
    }
    if (ChannelStrip *pvwStrip = findChannel(m_previewChannelId)) {
        if (LObject *pvwObj = pvwStrip->outputObject()) {
            if (!pvwStrip->isMediaControllable() || pvwStrip->isMediaPlaying()) {
                pvwObj->setSinksPaused(false);
            }
        }
    }
    emit tallyChanged();
}

const RecordingConfig &BroadcastEngine::recordingConfig(int recorderIndex) const {
    return m_recorders[std::clamp(recorderIndex, 0, NUM_RECORDERS - 1)].config;
}

void BroadcastEngine::setRecordingConfig(int recorderIndex, const RecordingConfig &cfg) {
    if (recorderIndex < 0 || recorderIndex >= NUM_RECORDERS)
        return;
    m_recorders[recorderIndex].config = cfg;
}

bool BroadcastEngine::isRecorderActive(int recorderIndex) const {
    if (recorderIndex < 0 || recorderIndex >= NUM_RECORDERS)
        return false;
    return m_recorders[recorderIndex].active;
}

QString BroadcastEngine::currentRecordingFile(int recorderIndex) const {
    if (recorderIndex < 0 || recorderIndex >= NUM_RECORDERS)
        return QString();
    return m_recorders[recorderIndex].activeFilePath;
}

bool BroadcastEngine::startRecorder(int recorderIndex, QString &outError) {
    if (recorderIndex < 0 || recorderIndex >= NUM_RECORDERS) {
        outError = tr("Invalid recorder index.");
        return false;
    }
    auto &slot = m_recorders[recorderIndex];
    if (slot.active)
        return true;
    if (!slot.recorder) {
        slot.recorder = std::make_unique<LRecorder>();
    }

    const int busIdx = std::clamp(slot.config.outputBusIndex, 0, NUM_OUTPUT_BUSES - 1);
    LMixer *outMix = outputMixer(busIdx);
    if (!outMix) {
        outError = tr("Invalid output selected for Recorder %1.").arg(recorderIndex + 1);
        return false;
    }
    refreshOutputRouting();

    QString folder = slot.config.folderPath.trimmed();
    if (folder.isEmpty()) {
        folder = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        if (folder.isEmpty())
            folder = QDir::homePath() + "/Videos";
    }
    QDir().mkpath(folder);

    const QString ts = QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss");
    const QString ext = slot.config.container.trimmed().isEmpty()
                            ? QStringLiteral("mp4")
                            : slot.config.container.trimmed();
    const QString prefix = slot.config.filePrefix.trimmed().isEmpty()
                               ? QString("now2mix_rec%1").arg(recorderIndex + 1)
                               : slot.config.filePrefix.trimmed();

    QString candidatePath = QDir(folder).filePath(QString("%1_%2.%3").arg(prefix, ts, ext));
    for (int other = 0; other < NUM_RECORDERS; ++other) {
        if (other != recorderIndex && m_recorders[other].active &&
            m_recorders[other].activeFilePath.compare(candidatePath, Qt::CaseInsensitive) == 0) {
            candidatePath = QDir(folder).filePath(QString("%1_rec%2_%3.%4").arg(prefix).arg(recorderIndex + 1).arg(ts).arg(ext));
            break;
        }
    }
    slot.activeFilePath = candidatePath;

    const int recCh = (slot.config.audioChannels > 0) ? slot.config.audioChannels : masterAudioChannels();
    const audioFormatProps recAf = ChannelStrip::makeAudioFormatProps(ChannelStrip::audioFormatForChannels(recCh));

    slot.recorder->setContainer(ext.toStdString());
    slot.recorder->setVideoCodec(slot.config.videoCodec.toStdString());
    slot.recorder->setAudioCodec(slot.config.audioCodec.toStdString());
    slot.recorder->setVideoBitrate(slot.config.videoBitrateKbps);
    slot.recorder->setAudioBitrate(slot.config.audioBitrateKbps);
    slot.recorder->setVideoFormat(m_videoFormat);
    slot.recorder->setAudioFormat(recAf);
    slot.recorder->setSplitMinute(slot.config.splitMinutes);
    slot.recorder->setFilePath(slot.activeFilePath.toStdString());
    slot.recorder->recordObject(outMix);

    if (!slot.recorder->Record()) {
        outError = tr("Recorder %1 failed to start (%2)").arg(recorderIndex + 1).arg(slot.activeFilePath);
        slot.active = false;
        return false;
    }

    slot.active = true;
    const bool prevAny = m_isRecording;
    m_isRecording = true;
    if (!prevAny) {
        emit recordingStateChanged(true);
    }
    return true;
}

void BroadcastEngine::stopRecorder(int recorderIndex) {
    if (recorderIndex < 0 || recorderIndex >= NUM_RECORDERS)
        return;
    auto &slot = m_recorders[recorderIndex];
    if (!slot.active)
        return;
    if (slot.recorder) {
        slot.recorder->Stop();
    }
    slot.active = false;

    bool anyStillActive = false;
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        if (m_recorders[r].active) {
            anyStillActive = true;
            break;
        }
    }
    const bool prevAny = m_isRecording;
    m_isRecording = anyStillActive;
    if (prevAny != m_isRecording) {
        emit recordingStateChanged(m_isRecording);
    }
}

bool BroadcastEngine::startRecording(QString &outError) {
    int enabledCount = 0;
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        if (m_recorders[r].config.enabled) {
            ++enabledCount;
        }
    }
    if (enabledCount == 0) {
        outError = tr("No recorders are enabled. Enable at least one recorder in Recording Settings.");
        return false;
    }

    int activeOrStarted = 0;
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        if (!m_recorders[r].config.enabled)
            continue;
        if (m_recorders[r].active) {
            ++activeOrStarted;
            continue;
        }
        if (startRecorder(r, outError)) {
            ++activeOrStarted;
        }
    }

    if (activeOrStarted == 0) {
        if (outError.isEmpty()) {
            outError = tr("Failed to start enabled recorders.");
        }
        return false;
    }

    m_isRecording = true;
    emit recordingStateChanged(true);
    return true;
}

void BroadcastEngine::stopRecording() {
    bool wasAnyActive = m_isRecording;
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        auto &slot = m_recorders[r];
        if (slot.active) {
            wasAnyActive = true;
            if (slot.recorder) {
                slot.recorder->Stop();
            }
            slot.active = false;
        }
    }
    m_isRecording = false;
    if (wasAnyActive) {
        emit recordingStateChanged(false);
    }
}

void BroadcastEngine::splitRecordingNow() {
    if (!m_isRecording)
        return;
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        if (m_recorders[r].active && m_recorders[r].recorder) {
            m_recorders[r].recorder->Split();
        }
    }
}

LRecorder::Stats BroadcastEngine::recordingStats(int recorderIndex) {
    LRecorder::Stats st{};
    if (recorderIndex < 0 || recorderIndex >= NUM_RECORDERS)
        return st;
    const auto &slot = m_recorders[recorderIndex];
    if (slot.recorder && slot.active) {
        slot.recorder->getStats(st);
    }
    return st;
}

static void resolveStreamUrlAndKey(const QString &rawUrl, const QString &rawKey,
                                   QString &outUrl, QString &outKey) {
    QString url = rawUrl.trimmed();
    QString key = rawKey.trimmed();

    if (key.startsWith(QLatin1String("rtmp://"), Qt::CaseInsensitive) ||
        key.startsWith(QLatin1String("rtmps://"), Qt::CaseInsensitive) ||
        key.startsWith(QLatin1String("srt://"), Qt::CaseInsensitive) ||
        key.startsWith(QLatin1String("rtsp://"), Qt::CaseInsensitive) ||
        key.startsWith(QLatin1String("udp://"), Qt::CaseInsensitive)) {
        outUrl = key;
        outKey.clear();
        return;
    }

    while (key.startsWith(QLatin1Char('/'))) {
        key.remove(0, 1);
    }

    if (url.startsWith(QLatin1String("srt://"), Qt::CaseInsensitive)) {
        if (key.startsWith(QLatin1String("streamid="), Qt::CaseInsensitive)) {
            key = key.mid(9).trimmed();
        }
        if (!key.isEmpty() &&
            url.contains(QLatin1String("livepush.io"), Qt::CaseInsensitive) &&
            !key.startsWith(QLatin1String("#!::")) &&
            !url.contains(QLatin1String("streamid="), Qt::CaseInsensitive)) {
            key = QStringLiteral("#!::r=live/%1,m=publish").arg(key);
        }
        outUrl = url;
        outKey = key;
        return;
    }

    const int qPos = url.indexOf(QLatin1Char('?'));
    if (qPos > 0 && !key.isEmpty() && !url.startsWith(QLatin1String("srt://"), Qt::CaseInsensitive)) {
        QString basePart = url.left(qPos);
        const QString queryPart = url.mid(qPos);
        if (!basePart.contains(key)) {
            if (!basePart.endsWith(QLatin1Char('/')))
                basePart += QLatin1Char('/');
            outUrl = basePart + key + queryPart;
        } else {
            outUrl = url;
        }
        outKey.clear();
        return;
    }

    outUrl = url;
    outKey = key;
}

static void applyStreamCodecOptions(LStream *stream, const QString &codecName,
                                    bool advancedEnabled, const StreamConfig *advCfg) {
    if (!stream)
        return;
    const QString codecLower = codecName.toLower();
    const bool isHevc = codecLower.contains(QLatin1String("hevc")) || codecLower.contains(QLatin1String("265"));
    if (advancedEnabled && advCfg) {
        const QString rateMode = advCfg->bitrateMode.trimmed().isEmpty() ? QStringLiteral("cbr") : advCfg->bitrateMode.trimmed();
        const QString preset = advCfg->encoderPreset.trimmed().isEmpty() ? QStringLiteral("veryfast") : advCfg->encoderPreset.trimmed();
        const QString profile = advCfg->encoderProfile.trimmed().isEmpty() ? QStringLiteral("high") : advCfg->encoderProfile.trimmed();
        const QString tune = advCfg->encoderTune.trimmed();
        stream->setProps("bitrate_mode", rateMode.toStdString());
        stream->setProps("preset", preset.toStdString());
        if (!isHevc) {
            stream->setProps("profile", profile.toStdString());
        }
        stream->setProps("tune", (tune.isEmpty() || tune == QLatin1String("none")) ? "" : tune.toStdString());
        stream->setProps("gop", std::to_string(std::clamp(advCfg->keyframeIntervalSec, 1, 10)));
        if (!advCfg->customParams.trimmed().isEmpty()) {
            stream->customSet(advCfg->customParams.trimmed().toStdString());
        }
    } else {
        stream->setProps("bitrate_mode", "cbr");
        stream->setProps("gop", "2");
        if (codecName == QLatin1String("libx264")) {
            stream->setProps("preset", "veryfast");
            stream->setProps("profile", "high");
            stream->setProps("tune", "zerolatency");
        } else if (codecName == QLatin1String("h264_nvenc")) {
            stream->setProps("preset", "p4");
            stream->setProps("profile", "high");
            stream->setProps("tune", "ll");
        } else if (codecName == QLatin1String("hevc_nvenc")) {
            stream->setProps("preset", "p4");
            stream->setProps("tune", "ll");
        } else if (codecName == QLatin1String("libopenh264")) {
            stream->setProps("preset", "");
            stream->setProps("profile", "main");
            stream->setProps("tune", "");
        } else {
            if (!isHevc) {
                stream->setProps("profile", "high");
            }
            stream->setProps("tune", "");
        }
    }
}

QStringList BroadcastEngine::availableStreamVideoCodecs() {
    static const QStringList cached = []() {
        const std::vector<std::string> sdkCodecs = LRecorder::getAvailableVideoCodecs("mp4");
        auto hasSdkCodec = [&](const char *name) {
            return std::find(sdkCodecs.begin(), sdkCodecs.end(), name) != sdkCodecs.end();
        };
        QStringList result;
        if (hasSdkCodec("libx264"))
            result.append(QStringLiteral("libx264"));
        result.append(QStringLiteral("libopenh264"));
        result.append(QStringLiteral("h264_nvenc"));
        if (hasSdkCodec("hevc_nvenc"))
            result.append(QStringLiteral("hevc_nvenc"));
        return result;
    }();
    return cached;
}

QString BroadcastEngine::defaultStreamVideoCodec() {
    const QStringList avail = availableStreamVideoCodecs();
    if (avail.contains(QStringLiteral("libx264")))
        return QStringLiteral("libx264");
    return QStringLiteral("libopenh264");
}

const StreamConfig &BroadcastEngine::streamConfig(int streamIndex) const {
    return m_streamers[std::clamp(streamIndex, 0, NUM_STREAMERS - 1)].config;
}

void BroadcastEngine::setStreamConfig(int streamIndex, const StreamConfig &cfg) {
    if (streamIndex < 0 || streamIndex >= NUM_STREAMERS)
        return;
    m_streamers[streamIndex].config = cfg;
}

bool BroadcastEngine::isStreamActive(int streamIndex) const {
    if (streamIndex < 0 || streamIndex >= NUM_STREAMERS)
        return false;
    return m_streamers[streamIndex].active;
}

bool BroadcastEngine::isStreamSlotReady(int streamIndex) const {
    if (streamIndex < 0 || streamIndex >= NUM_STREAMERS)
        return false;
    const StreamConfig &sc = m_streamers[streamIndex].config;
    const QString urlTrim = sc.url.trimmed();
    if (urlTrim.isEmpty())
        return false;
    const bool keyEmbeddedInSrt = urlTrim.startsWith(QLatin1String("srt://"), Qt::CaseInsensitive) &&
                                  urlTrim.contains(QLatin1String("streamid="), Qt::CaseInsensitive);
    if (sc.platformId != QLatin1String("custom") && !keyEmbeddedInSrt && sc.streamKey.trimmed().isEmpty())
        return false;
    return true;
}

bool BroadcastEngine::hasReadyEnabledStream() const {
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        if (m_streamers[s].config.enabled && isStreamSlotReady(s))
            return true;
    }
    return false;
}

bool BroadcastEngine::startStreamSlot(int streamIndex, QString &outError) {
    if (streamIndex < 0 || streamIndex >= NUM_STREAMERS) {
        outError = tr("Invalid stream index.");
        return false;
    }
    auto &slot = m_streamers[streamIndex];
    if (slot.active)
        return true;

    const StreamConfig &cfg = slot.config;
    const QString urlTrim = cfg.url.trimmed();
    if (urlTrim.isEmpty()) {
        outError = tr("Stream %1: Server URL is empty.").arg(streamIndex + 1);
        return false;
    }
    const bool keyEmbeddedInSrt = urlTrim.startsWith(QLatin1String("srt://"), Qt::CaseInsensitive) &&
                                  urlTrim.contains(QLatin1String("streamid="), Qt::CaseInsensitive);
    if (cfg.platformId != QLatin1String("custom") && !keyEmbeddedInSrt && cfg.streamKey.trimmed().isEmpty()) {
        outError = tr("Stream %1: Stream Key is empty.").arg(streamIndex + 1);
        return false;
    }

    const int busIdx = std::clamp(cfg.outputBusIndex, 0, NUM_OUTPUT_BUSES - 1);
    LMixer *outMix = outputMixer(busIdx);
    if (!outMix) {
        outError = tr("Stream %1: Invalid output selected.").arg(streamIndex + 1);
        return false;
    }
    refreshOutputRouting();

    QString resolvedUrl;
    QString resolvedKey;
    resolveStreamUrlAndKey(cfg.url, cfg.streamKey, resolvedUrl, resolvedKey);

    const int strCh = std::clamp(cfg.audioChannels > 0 ? cfg.audioChannels : 2, 2, 8);
    const audioFormatProps strAf = ChannelStrip::makeAudioFormatProps(ChannelStrip::audioFormatForChannels(strCh));

    QString clonePath = cfg.cloneFilePath.trimmed();
    bool wantClone = cfg.cloneToFile && !clonePath.isEmpty();
    if (wantClone) {
        const QFileInfo cfi(clonePath);
        const QString suffix = cfi.suffix().toLower();
        if (!cfi.isDir() && (suffix == QLatin1String("mp4") || suffix == QLatin1String("ts") ||
                             suffix == QLatin1String("mkv") || suffix == QLatin1String("mov"))) {
            clonePath = cfi.absolutePath();
        }
        QDir().mkpath(clonePath);
        if (!QFileInfo(clonePath).isDir()) {
            wantClone = false;
        }
    }

    const QStringList availCodecs = availableStreamVideoCodecs();
    const QString defCodec = defaultStreamVideoCodec();
    QString primaryCodec = cfg.videoCodec.trimmed();
    if (primaryCodec.isEmpty() || !availCodecs.contains(primaryCodec, Qt::CaseInsensitive)) {
        primaryCodec = defCodec;
    }

    if (slot.streamer) {
        slot.streamer->Stop();
        slot.streamer->streamObject(nullptr);
        slot.streamer.reset();
    }
    slot.active = false;

    std::unique_ptr<LStream> startedStreamer;
    auto tryStartWithCodec = [&](const QString &codecToUse, bool allowAdv) -> bool {
        // Recreate LStream to clear previous encoder options
        auto candidate = std::make_unique<LStream>();
        candidate->setStreamUrl(resolvedUrl.toStdString());
        candidate->setStreamKey(resolvedKey.toStdString());
        candidate->setVideoCodec(codecToUse.toStdString());
        candidate->setAudioCodec("aac");
        candidate->setVideoBitrate(cfg.videoBitrateKbps);
        candidate->setAudioBitrate(cfg.audioBitrateKbps);
        candidate->setVideoFormat(m_videoFormat);
        candidate->setAudioFormat(strAf);
        applyStreamCodecOptions(candidate.get(), codecToUse, allowAdv, &cfg);
        candidate->setProps("srt_latency", std::to_string(std::clamp(cfg.srtLatencyMs, 80, 2000)));
        if (!cfg.srtPassphrase.trimmed().isEmpty()) {
            candidate->setProps("srt_passphrase", cfg.srtPassphrase.trimmed().toStdString());
        }
        if (!cfg.srtMode.trimmed().isEmpty()) {
            candidate->setProps("mode", cfg.srtMode.trimmed().toStdString());
        }
        if (!cfg.rtspTransport.trimmed().isEmpty()) {
            candidate->setProps("rtsp_transport", cfg.rtspTransport.trimmed().toStdString());
        }
        candidate->setStreamClone(wantClone);
        if (wantClone) {
            candidate->setStreamClonePath(clonePath.toStdString());
        }
        candidate->streamObject(outMix);
        if (!startStreamWithEventPump(candidate.get())) {
            candidate->streamObject(nullptr);
            candidate.reset();
            return false;
        }
        startedStreamer = std::move(candidate);
        return true;
    };

    bool started = tryStartWithCodec(primaryCodec, cfg.advancedEnabled);
    if (!started && (primaryCodec.compare(defCodec, Qt::CaseInsensitive) != 0 || cfg.advancedEnabled)) {
        started = tryStartWithCodec(defCodec, false);
    }

    if (!started || !startedStreamer) {
        outError = tr("Stream %1 failed to connect or start (%2).").arg(streamIndex + 1).arg(resolvedUrl);
        if (startedStreamer) {
            startedStreamer->Stop();
            startedStreamer->streamObject(nullptr);
            startedStreamer.reset();
        }
        slot.active = false;
        slot.startedAtMs = 0;
        return false;
    }

    slot.streamer = std::move(startedStreamer);

    slot.active = true;
    slot.startedAtMs = QDateTime::currentMSecsSinceEpoch();
    const bool prevAny = m_isStreaming;
    m_isStreaming = true;
    if (!prevAny) {
        emit streamingStateChanged(true);
    }
    return true;
}

void BroadcastEngine::stopStreamSlot(int streamIndex) {
    if (streamIndex < 0 || streamIndex >= NUM_STREAMERS)
        return;
    auto &slot = m_streamers[streamIndex];
    if (!slot.active)
        return;
    if (slot.streamer) {
        slot.streamer->Stop();
    }
    slot.active = false;
    slot.startedAtMs = 0;

    bool anyStillActive = false;
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        if (m_streamers[s].active) {
            anyStillActive = true;
            break;
        }
    }
    const bool prevAny = m_isStreaming;
    m_isStreaming = anyStillActive;
    if (prevAny != m_isStreaming) {
        emit streamingStateChanged(m_isStreaming);
    }
}

bool BroadcastEngine::startStreaming(QString &outError) {
    int enabledCount = 0;
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        if (m_streamers[s].config.enabled)
            ++enabledCount;
    }
    if (enabledCount == 0) {
        outError = tr("No stream slots are enabled. Enable at least one stream in Live Stream Settings.");
        return false;
    }

    int activeOrStarted = 0;
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        if (!m_streamers[s].config.enabled)
            continue;
        if (m_streamers[s].active) {
            ++activeOrStarted;
            continue;
        }
        if (startStreamSlot(s, outError)) {
            ++activeOrStarted;
        }
    }

    if (activeOrStarted == 0) {
        if (outError.isEmpty()) {
            outError = tr("Could not connect or start enabled live streams.");
        }
        return false;
    }

    m_isStreaming = true;
    emit streamingStateChanged(true);
    return true;
}

void BroadcastEngine::stopStreaming() {
    bool wasAnyActive = m_isStreaming;
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        auto &slot = m_streamers[s];
        if (slot.active) {
            wasAnyActive = true;
            if (slot.streamer) {
                slot.streamer->Stop();
            }
            slot.active = false;
        }
        slot.startedAtMs = 0;
    }
    m_isStreaming = false;
    if (wasAnyActive) {
        emit streamingStateChanged(false);
    }
}

LStream::Stats BroadcastEngine::streamingStats(int streamIndex) {
    LStream::Stats st{};
    if (streamIndex < 0 || streamIndex >= NUM_STREAMERS)
        return st;
    const auto &slot = m_streamers[streamIndex];
    if (slot.streamer && slot.active) {
        slot.streamer->getStats(st);
    }
    return st;
}

QString BroadcastEngine::streamDisplayName(int streamIndex) const {
    if (streamIndex >= 0 && streamIndex < NUM_STREAMERS) {
        const QString custom = m_streamers[streamIndex].config.name.trimmed();
        if (!custom.isEmpty())
            return custom;
    }
    return QStringLiteral("Stream %1").arg(streamIndex + 1);
}

StreamHealthInfo BroadcastEngine::streamHealth(int streamIndex) {
    StreamHealthInfo info;
    if (streamIndex < 0 || streamIndex >= NUM_STREAMERS)
        return info;

    const auto &slot = m_streamers[streamIndex];
    info.slotIndex = streamIndex;
    info.active = slot.active;

    const int targetKbps = std::max(100, slot.config.videoBitrateKbps + slot.config.audioBitrateKbps);
    info.targetMbps = static_cast<double>(targetKbps) / 1000.0;

    if (!slot.active || !slot.streamer) {
        info.state = StreamHealthState::Offline;
        info.healthPercent = 0;
        return info;
    }

    LStream::Stats st{};
    slot.streamer->getStats(st);
    info.connected = st.isConnected;
    info.actualMbps = std::max(0.0, st.bitrateMbps);

    if (!st.isConnected) {
        info.state = StreamHealthState::Disconnected;
        info.healthPercent = 0;
        return info;
    }

    const qint64 elapsedMs = (slot.startedAtMs > 0)
                                 ? (QDateTime::currentMSecsSinceEpoch() - slot.startedAtMs)
                                 : 10000;
    const double ratio = (info.targetMbps > 0.0) ? (info.actualMbps / info.targetMbps) : 1.0;
    info.healthPercent = std::clamp(static_cast<int>(std::lround(ratio * 100.0)), 0, 100);

    if (elapsedMs < 4500) {
        info.state = StreamHealthState::WarmingUp;
        if (info.actualMbps <= 0.01) {
            info.healthPercent = 100;
        }
        return info;
    }

    if (info.actualMbps < 0.05 || ratio < 0.30) {
        info.state = StreamHealthState::LowBitrate;
    } else {
        info.state = StreamHealthState::Healthy;
    }
    return info;
}

StreamHealthState BroadcastEngine::overallStreamHealth(int *outWorstSlot) {
    auto rankOf = [](StreamHealthState s) {
        switch (s) {
            case StreamHealthState::Offline: return 0;
            case StreamHealthState::WarmingUp: return 1;
            case StreamHealthState::Healthy: return 2;
            case StreamHealthState::LowBitrate: return 3;
            case StreamHealthState::Disconnected: return 4;
        }
        return 0;
    };

    StreamHealthState worstState = StreamHealthState::Offline;
    int worstRank = 0;
    int worstSlot = -1;
    int worstPct = 101;

    for (int s = 0; s < NUM_STREAMERS; ++s) {
        if (!m_streamers[s].active)
            continue;
        const StreamHealthInfo info = streamHealth(s);
        const int r = rankOf(info.state);
        if (worstSlot < 0 || r > worstRank ||
            (r == worstRank && info.state == StreamHealthState::LowBitrate && info.healthPercent < worstPct)) {
            worstRank = r;
            worstState = info.state;
            worstSlot = s;
            worstPct = info.healthPercent;
        }
    }

    if (outWorstSlot) {
        *outWorstSlot = worstSlot;
    }
    return worstState;
}

const ExternalOutputConfig &BroadcastEngine::externalOutputConfig(int index) const {
    static const ExternalOutputConfig kEmpty{};
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return kEmpty;
    return m_extOutputs[static_cast<size_t>(index)].config;
}

int BroadcastEngine::addExternalOutput(const ExternalOutputConfig &cfg) {
    auto extIdExists = [this](const QString &cand) -> bool {
        for (const auto &s : m_extOutputs) {
            if (s.config.id == cand)
                return true;
        }
        return false;
    };

    ExternalOutputSlot slot;
    slot.config = cfg;
    const QString trimmedId = slot.config.id.trimmed();
    if (!trimmedId.isEmpty() && !extIdExists(trimmedId)) {
        slot.config.id = trimmedId;
        if (trimmedId.startsWith(QLatin1String("out_"))) {
            bool ok = false;
            const int parsedNum = trimmedId.mid(4).toInt(&ok);
            if (ok && parsedNum >= 1) {
                m_nextExtOutputNum = std::max(m_nextExtOutputNum, parsedNum + 1);
            }
        }
    } else {
        while (extIdExists(QString("out_%1").arg(m_nextExtOutputNum))) {
            ++m_nextExtOutputNum;
        }
        slot.config.id = QString("out_%1").arg(m_nextExtOutputNum++);
    }
    m_extOutputs.push_back(std::move(slot));
    return static_cast<int>(m_extOutputs.size()) - 1;
}

bool BroadcastEngine::updateExternalOutput(int index, const ExternalOutputConfig &cfg) {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return false;
    auto &slot = m_extOutputs[static_cast<size_t>(index)];
    const ExternalOutputConfig prev = slot.config;
    const QString prevId = slot.config.id;
    slot.config = cfg;
    if (slot.config.id.isEmpty())
        slot.config.id = prevId;

    if (slot.active) {
        updateMultiviewLifecycle(false);
        const bool sourceChanged =
            (prev.outputBusIndex != slot.config.outputBusIndex) ||
            (prev.directChannelId != slot.config.directChannelId);
        if (slot.config.type == ExternalOutputType::Display && slot.displayWindow) {
            const bool reposition =
                (prev.displayScreenIndex != slot.config.displayScreenIndex) ||
                (prev.displayScreenName != slot.config.displayScreenName) ||
                (prev.displayFullscreen != slot.config.displayFullscreen) ||
                (prev.label != slot.config.label) ||
                (prev.outputBusIndex != slot.config.outputBusIndex) ||
                (prev.scopeSourceId != slot.config.scopeSourceId);
            syncDisplayOutputSlot(slot, reposition);
        } else if (slot.output && sourceChanged) {
            slot.output->setSource(resolveExternalOutputSourceObject(slot.config));
        } else if (slot.srtStream && sourceChanged) {
            const QString slotId = slot.config.id;
            slot.srtStream->Stop();
            restartExtSrtSlotById(slotId);
        }
        updateMultiviewLifecycle(true);
    }
    return true;
}

bool BroadcastEngine::removeExternalOutput(int index) {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return false;
    stopExternalOutputSlot(index);
    m_extOutputs.erase(m_extOutputs.begin() + index);

    bool anyActive = false;
    for (const auto &s : m_extOutputs) {
        if (s.active) {
            anyActive = true;
            break;
        }
    }
    if (m_isExtOutputActive != anyActive) {
        m_isExtOutputActive = anyActive;
        emit externalOutputStateChanged(m_isExtOutputActive);
    }
    return true;
}

bool BroadcastEngine::isExternalOutputSlotActive(int index) const {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return false;
    return m_extOutputs[static_cast<size_t>(index)].active;
}

bool BroadcastEngine::hasEnabledExternalOutput() const {
    for (const auto &s : m_extOutputs) {
        if (s.config.enabled)
            return true;
    }
    return false;
}

QString BroadcastEngine::externalOutputDisplayName(int index) const {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return QString();
    const ExternalOutputConfig &c = m_extOutputs[static_cast<size_t>(index)].config;
    const QString custom = c.label.trimmed();

    QString typeDesc;
    switch (c.type) {
        case ExternalOutputType::Hardware: {
            QString hwName = tr("SDI/HDMI");
            if (m_extProbe) {
                int total = 0;
                m_extProbe->DeviceGetCount(total);
                const int dlCount = std::max(0, total - 2);
                if (c.deviceIndex >= 0 && c.deviceIndex < dlCount) {
                    std::string n, d;
                    m_extProbe->DeviceGetByIndex(c.deviceIndex, n, d);
                    if (!n.empty())
                        hwName = QString::fromStdString(n);
                }
            }
            typeDesc = hwName;
            break;
        }
        case ExternalOutputType::Ndi: {
            const QString sName = c.streamName.trimmed().isEmpty() ? QStringLiteral("now2mix_ndi") : c.streamName.trimmed();
            typeDesc = QString("NDI (%1)").arg(sName);
            break;
        }
        case ExternalOutputType::Vtp: {
            const QString sName = c.streamName.trimmed().isEmpty() ? QStringLiteral("now2mix_vtp") : c.streamName.trimmed();
            typeDesc = QString("VTP (%1)").arg(sName);
            break;
        }
        case ExternalOutputType::Srt: {
            if (c.srtMode == QLatin1String("listener")) {
                typeDesc = QString("SRT (Listener :%1)").arg(c.srtPort);
            } else {
                typeDesc = QString("SRT (%1:%2)").arg(c.srtHost.trimmed()).arg(c.srtPort);
            }
            break;
        }
        case ExternalOutputType::Display: {
            QScreen *scr = DisplayOutputWindow::resolveScreen(c.displayScreenName, c.displayScreenIndex);
            const QList<QScreen *> screens = QGuiApplication::screens();
            const int scrNum = scr ? (static_cast<int>(screens.indexOf(scr)) + 1) : (std::max(0, c.displayScreenIndex) + 1);
            const QString scrName = (scr && !scr->name().trimmed().isEmpty())
                                        ? scr->name().trimmed()
                                        : (c.displayScreenName.trimmed().isEmpty() ? QStringLiteral("Screen") : c.displayScreenName.trimmed());
            typeDesc = QString("Display %1 (%2)").arg(scrNum).arg(scrName);
            break;
        }
    }

    if (!custom.isEmpty()) {
        return QString("%1 - %2").arg(custom, typeDesc);
    }
    return typeDesc;
}

QString BroadcastEngine::externalOutputSourceLabel(int index) const {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return QString();
    const ExternalOutputConfig &c = m_extOutputs[static_cast<size_t>(index)].config;
    switch (c.outputBusIndex) {
        case 0: return tr("Main");
        case 1: return tr("Aux 1");
        case 2: return tr("Aux 2");
        case 3: return tr("Aux 3");
        case EXT_BUS_MULTIVIEW: return tr("Multiview");
        case EXT_BUS_SCOPES: {
            QString sig = tr("Main");
            if (c.scopeSourceId == QLatin1String("__pvw__"))
                sig = tr("Preview");
            else if (c.scopeSourceId == QLatin1String("__out_1__"))
                sig = tr("Out 2");
            else if (c.scopeSourceId == QLatin1String("__out_2__"))
                sig = tr("Out 3");
            else if (c.scopeSourceId == QLatin1String("__out_3__"))
                sig = tr("Out 4");
            else if (!c.scopeSourceId.isEmpty() && c.scopeSourceId != QLatin1String("__pgm__")) {
                if (ChannelStrip *ch = findChannel(c.scopeSourceId))
                    sig = ch->name();
            }
            return tr("Scopes (%1)").arg(sig);
        }
        case EXT_BUS_DIRECT_CHANNEL: {
            if (ChannelStrip *ch = findChannel(c.directChannelId))
                return tr("In: %1").arg(ch->name());
            return tr("Main");
        }
        default: return tr("Main");
    }
}

LObject *BroadcastEngine::resolveScopeSourceObject(const QString &scopeSourceId) {
    if (scopeSourceId == QLatin1String("__pvw__")) {
        return presetPreviewSource();
    }
    if (scopeSourceId == QLatin1String("__out_1__")) {
        return outputMixer(1);
    }
    if (scopeSourceId == QLatin1String("__out_2__")) {
        return outputMixer(2);
    }
    if (scopeSourceId == QLatin1String("__out_3__")) {
        return outputMixer(3);
    }
    if (!scopeSourceId.isEmpty() && scopeSourceId != QLatin1String("__pgm__")) {
        if (ChannelStrip *ch = findChannel(scopeSourceId)) {
            if (ch->hasVideo())
                return ch->outputObject();
        }
    }
    return outputMixer(0);
}

LObject *BroadcastEngine::resolveExternalOutputSourceObject(const ExternalOutputConfig &cfg) {
    if (cfg.outputBusIndex == EXT_BUS_MULTIVIEW) {
        return ensureMultiview();
    }
    if (cfg.outputBusIndex == EXT_BUS_DIRECT_CHANNEL) {
        if (ChannelStrip *ch = findChannel(cfg.directChannelId)) {
            if (ch->hasVideo())
                return ch->outputObject();
        }
        return outputMixer(0);
    }
    if (cfg.outputBusIndex == EXT_BUS_SCOPES) {
        return resolveScopeSourceObject(cfg.scopeSourceId);
    }
    const int busIdx = std::clamp(cfg.outputBusIndex, 0, NUM_OUTPUT_BUSES - 1);
    return outputMixer(busIdx);
}

void BroadcastEngine::syncDisplayOutputSlot(ExternalOutputSlot &slot, bool repositionWindow) {
    if (!slot.active || slot.config.type != ExternalOutputType::Display || !slot.displayWindow)
        return;

    const ExternalOutputConfig &cfg = slot.config;
    if (repositionWindow) {
        QString srcTag = tr("Main Out");
        if (cfg.outputBusIndex == EXT_BUS_MULTIVIEW)
            srcTag = tr("Multiview");
        else if (cfg.outputBusIndex == EXT_BUS_SCOPES)
            srcTag = tr("Video Scopes");
        else if (cfg.outputBusIndex == EXT_BUS_DIRECT_CHANNEL) {
            if (ChannelStrip *ch = findChannel(cfg.directChannelId))
                srcTag = ch->name();
        } else if (cfg.outputBusIndex >= 1 && cfg.outputBusIndex <= 3) {
            srcTag = tr("Output %1").arg(cfg.outputBusIndex + 1);
        }
        const QString title = cfg.label.trimmed().isEmpty()
                                  ? QString("now2mix - %1").arg(srcTag)
                                  : QString("now2mix - %1 (%2)").arg(cfg.label.trimmed(), srcTag);
        slot.displayWindow->showOnScreen(cfg.displayScreenName, cfg.displayScreenIndex, cfg.displayFullscreen, title);
    }

    if (cfg.outputBusIndex == EXT_BUS_SCOPES) {
        LObject *scopeSrc = resolveScopeSourceObject(cfg.scopeSourceId);
        slot.displayWindow->showScopes(scopeSrc, cfg.scopeType, cfg.scopeIntensity, cfg.scopeGraticule);
    } else {
        LObject *vidSrc = resolveExternalOutputSourceObject(cfg);
        slot.displayWindow->showVideoSource(vidSrc);
    }
}

void BroadcastEngine::syncAllActiveDisplayOutputs() {
    for (auto &slot : m_extOutputs) {
        if (slot.active && slot.config.type == ExternalOutputType::Display && slot.displayWindow) {
            syncDisplayOutputSlot(slot, false);
        }
    }
}

void BroadcastEngine::stopExternalOutputById(const QString &slotId) {
    for (int i = 0; i < static_cast<int>(m_extOutputs.size()); ++i) {
        if (m_extOutputs[static_cast<size_t>(i)].config.id == slotId) {
            stopExternalOutputSlot(i);
            return;
        }
    }
}

bool BroadcastEngine::restartExtSrtSlotById(const QString &slotId) {
    if (slotId.isEmpty())
        return false;
    auto findSlot = [&]() -> ExternalOutputSlot * {
        for (auto &s : m_extOutputs) {
            if (s.config.id == slotId)
                return &s;
        }
        return nullptr;
    };
    ExternalOutputSlot *slot = findSlot();
    if (!slot || !slot->active || !slot->srtStream)
        return false;
    std::unique_ptr<LStream> srt = std::move(slot->srtStream);
    slot->active = false;
    LObject *src = resolveExternalOutputSourceObject(slot->config);
    srt->streamObject(src);
    const bool ok = startStreamWithEventPump(srt.get());
    slot = findSlot();
    if (!ok || !slot) {
        if (ok)
            srt->Stop();
        srt->streamObject(nullptr);
        srt.reset();
        bool anyStillActive = false;
        for (const auto &s : m_extOutputs) {
            if (s.active) {
                anyStillActive = true;
                break;
            }
        }
        if (m_isExtOutputActive != anyStillActive) {
            m_isExtOutputActive = anyStillActive;
            emit externalOutputStateChanged(m_isExtOutputActive);
        }
        return false;
    }
    slot->srtStream = std::move(srt);
    slot->active = true;
    return true;
}

bool BroadcastEngine::startExternalOutputSlot(int index, QString &outError) {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size())) {
        outError = tr("Invalid output index.");
        return false;
    }
    auto &initialSlot = m_extOutputs[static_cast<size_t>(index)];
    if (initialSlot.active)
        return true;

    const ExternalOutputConfig cfg = initialSlot.config;
    const QString slotId = cfg.id;
    auto findSlotById = [&]() -> ExternalOutputSlot * {
        for (auto &s : m_extOutputs) {
            if (s.config.id == slotId)
                return &s;
        }
        return nullptr;
    };
    refreshOutputRouting();

    if (cfg.type == ExternalOutputType::Display) {
        auto &slot = initialSlot;
        slot.active = true;
        updateMultiviewLifecycle();
        slot.displayWindow = std::make_unique<DisplayOutputWindow>(nullptr);
        connect(slot.displayWindow.get(), &DisplayOutputWindow::closedByUser, this, [this, slotId]() {
            stopExternalOutputById(slotId);
        }, Qt::QueuedConnection);
        connect(slot.displayWindow.get(), &DisplayOutputWindow::displayPlacementChanged, this,
                [this, slotId](const QString &scrName, int scrIdx, bool fs) {
                    for (auto &s : m_extOutputs) {
                        if (s.config.id == slotId) {
                            s.config.displayScreenName = scrName;
                            s.config.displayScreenIndex = scrIdx;
                            s.config.displayFullscreen = fs;
                            break;
                        }
                    }
                });
        syncDisplayOutputSlot(slot, true);

        m_isExtOutputActive = true;
        emit externalOutputStateChanged(true);
        return true;
    }

    LObject *outSource = resolveExternalOutputSourceObject(cfg);
    if (!outSource) {
        outError = tr("Invalid source output selected.");
        return false;
    }

    if (cfg.type == ExternalOutputType::Srt) {
        QString url;
        const QString rawHost = cfg.srtHost.trimmed();
        if (rawHost.startsWith(QLatin1String("srt://"), Qt::CaseInsensitive)) {
            url = rawHost;
        } else {
            QString host = rawHost;
            if (cfg.srtMode == QLatin1String("listener")) {
                if (host.isEmpty())
                    host = QStringLiteral("0.0.0.0");
            } else {
                if (host.isEmpty() || host == QLatin1String("0.0.0.0")) {
                    outError = tr("SRT %1 requires a target IP address or hostname.").arg(cfg.srtMode);
                    return false;
                }
            }
            url = QString("srt://%1:%2").arg(host).arg(std::clamp(cfg.srtPort, 1, 65535));
        }

        const int audCh = std::clamp(masterAudioChannels(), 2, 8);
        const audioFormatProps srtAf = ChannelStrip::makeAudioFormatProps(ChannelStrip::audioFormatForChannels(audCh));
        const QStringList availCodecs = availableStreamVideoCodecs();
        const QString defCodec = defaultStreamVideoCodec();
        QString primaryCodec = cfg.srtVideoCodec.trimmed();
        if (primaryCodec.isEmpty() || !availCodecs.contains(primaryCodec, Qt::CaseInsensitive)) {
            primaryCodec = defCodec;
        }

        QString cleanSrtId = cfg.srtStreamId.trimmed();
        if (cleanSrtId.startsWith(QLatin1String("streamid="), Qt::CaseInsensitive)) {
            cleanSrtId = cleanSrtId.mid(9).trimmed();
        }
        if (!cleanSrtId.isEmpty() &&
            url.contains(QLatin1String("livepush.io"), Qt::CaseInsensitive) &&
            !cleanSrtId.startsWith(QLatin1String("#!::")) &&
            !url.contains(QLatin1String("streamid="), Qt::CaseInsensitive)) {
            cleanSrtId = QStringLiteral("#!::r=live/%1,m=publish").arg(cleanSrtId);
        }

        if (initialSlot.srtStream) {
            initialSlot.srtStream->Stop();
            initialSlot.srtStream->streamObject(nullptr);
            initialSlot.srtStream.reset();
        }
        initialSlot.active = false;

        std::unique_ptr<LStream> startedSrt;
        auto tryStartSrt = [&](const QString &codecToUse) -> bool {
            auto candidate = std::make_unique<LStream>();
            candidate->setStreamUrl(url.toStdString());
            candidate->setStreamKey(cleanSrtId.toStdString());
            candidate->setVideoCodec(codecToUse.toStdString());
            candidate->setAudioCodec("aac");
            candidate->setVideoBitrate(std::max(500, cfg.srtVideoBitrateKbps));
            candidate->setAudioBitrate(std::clamp(cfg.srtAudioBitrateKbps, 64, 320));
            candidate->setVideoFormat(m_videoFormat);
            candidate->setAudioFormat(srtAf);
            applyStreamCodecOptions(candidate.get(), codecToUse, false, nullptr);
            candidate->setProps("mode", cfg.srtMode.trimmed().isEmpty() ? "listener" : cfg.srtMode.trimmed().toStdString());
            candidate->setProps("srt_latency", std::to_string(std::clamp(cfg.srtLatencyMs, 80, 2000)));
            if (!cfg.srtPassphrase.trimmed().isEmpty()) {
                candidate->setProps("srt_passphrase", cfg.srtPassphrase.trimmed().toStdString());
            }
            candidate->streamObject(outSource);
            if (!startStreamWithEventPump(candidate.get())) {
                candidate->streamObject(nullptr);
                candidate.reset();
                return false;
            }
            startedSrt = std::move(candidate);
            return true;
        };

        bool srtStarted = tryStartSrt(primaryCodec);
        if (!srtStarted && primaryCodec.compare(defCodec, Qt::CaseInsensitive) != 0) {
            srtStarted = tryStartSrt(defCodec);
        }
        ExternalOutputSlot *targetSlot = findSlotById();
        if (!srtStarted || !startedSrt || !targetSlot) {
            if (startedSrt) {
                startedSrt->Stop();
                startedSrt->streamObject(nullptr);
                startedSrt.reset();
            }
            outError = tr("Failed to start SRT output (%1).").arg(url);
            if (targetSlot)
                targetSlot->active = false;
            return false;
        }
        targetSlot->srtStream = std::move(startedSrt);
    } else {
        auto &slot = initialSlot;
        slot.output = std::make_unique<LOutput>();
        int totalDevs = 0;
        slot.output->DeviceGetCount(totalDevs);
        const int dlCount = std::max(0, totalDevs - 2);

        if (cfg.type == ExternalOutputType::Hardware) {
            if (dlCount <= 0) {
                outError = tr("No DeckLink SDI/HDMI output device detected.");
                slot.output.reset();
                return false;
            }
            const int devIdx = std::clamp(cfg.deviceIndex, 0, dlCount - 1);
            int chCount = 0;
            slot.output->DeviceChannelGetCount(devIdx, chCount);
            const int chIdx = std::clamp(cfg.channelIndex, 0, std::max(0, chCount - 1));
            int fmtCount = 0;
            slot.output->DeviceFormatVideoGetCount(devIdx, chIdx, fmtCount);
            const int fmtIdx = std::clamp(cfg.formatIndex < 0 ? 0 : cfg.formatIndex, 0, std::max(0, fmtCount - 1));

            slot.output->setDevice(devIdx);
            slot.output->DeviceChannelSet(chIdx);
            slot.output->DeviceFormatVideoSet(fmtIdx);
            slot.output->DeviceFormatAudioSet(m_audioFormat);
            slot.output->setProps("keying", cfg.keyingMode.toStdString());
            slot.output->setProps("timecode", "true");
        } else if (cfg.type == ExternalOutputType::Ndi) {
            slot.output->setDevice(dlCount);
            const int vfIdx = (cfg.formatIndex >= 0)
                                  ? cfg.formatIndex
                                  : std::max(0, static_cast<int>(m_videoFormat.setVideoFormat) - 2);
            slot.output->DeviceFormatVideoSet(vfIdx);
            slot.output->DeviceFormatAudioSet(m_audioFormat);
            const QString sName = cfg.streamName.trimmed().isEmpty() ? QStringLiteral("now2mix_ndi") : cfg.streamName.trimmed();
            slot.output->setProps("stream_name", sName.toStdString());
            slot.output->setProps("ndi_color_format", cfg.ndiColorFormat.isEmpty() ? "UYVY" : cfg.ndiColorFormat.toStdString());
            slot.output->setProps("timecode", "true");
        } else {
            // VTP 2.0
            slot.output->setDevice(dlCount + 1);
            const int vfIdx = (cfg.formatIndex >= 0)
                                  ? cfg.formatIndex
                                  : std::max(0, static_cast<int>(m_videoFormat.setVideoFormat) - 2);
            slot.output->DeviceFormatVideoSet(vfIdx);
            slot.output->DeviceFormatAudioSet(m_audioFormat);
            const QString sName = cfg.streamName.trimmed().isEmpty() ? QStringLiteral("now2mix_vtp") : cfg.streamName.trimmed();
            slot.output->setProps("stream_name", sName.toStdString());
            slot.output->setProps("vtp_transport", cfg.vtpTransport.toStdString());
            slot.output->setProps("vtp_quality", std::to_string(std::clamp(cfg.vtpQuality, 10, 100)));
            slot.output->setProps("vtp_proxy", cfg.vtpProxy ? "true" : "false");
            slot.output->setProps("vtp_audio_codec", cfg.vtpAudioCodec.toStdString());
            slot.output->setProps("vtp_fec", cfg.vtpFec ? "true" : "false");
            slot.output->setProps("vtp_alpha", cfg.vtpAlpha ? "true" : "false");
            slot.output->setProps("timecode", "true");
        }

        slot.output->setSource(outSource);
        slot.output->setEnabled(true);
    }

    if (ExternalOutputSlot *finalSlot = findSlotById())
        finalSlot->active = true;
    updateMultiviewLifecycle();
    m_isExtOutputActive = true;
    emit externalOutputStateChanged(true);
    return true;
}

void BroadcastEngine::stopExternalOutputSlot(int index) {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return;
    auto &slot = m_extOutputs[static_cast<size_t>(index)];
    if (!slot.active)
        return;

    if (slot.output) {
        slot.output->setEnabled(false);
        slot.output->setSource(nullptr);
        slot.output.reset();
    }
    if (slot.srtStream) {
        slot.srtStream->Stop();
        slot.srtStream.reset();
    }
    if (slot.displayWindow) {
        slot.displayWindow->shutdownCleanly();
        slot.displayWindow.reset();
    }
    slot.active = false;
    updateMultiviewLifecycle();

    bool anyStillActive = false;
    for (const auto &s : m_extOutputs) {
        if (s.active) {
            anyStillActive = true;
            break;
        }
    }
    m_isExtOutputActive = anyStillActive;
    emit externalOutputStateChanged(m_isExtOutputActive);
}

bool BroadcastEngine::startAllExternalOutputs(QString &outError) {
    if (!hasEnabledExternalOutput()) {
        outError = tr("No active outputs are configured. Add and enable at least one output in Outputs Settings.");
        return false;
    }

    int activeOrStarted = 0;
    for (int i = 0; i < static_cast<int>(m_extOutputs.size()); ++i) {
        if (!m_extOutputs[static_cast<size_t>(i)].config.enabled)
            continue;
        if (m_extOutputs[static_cast<size_t>(i)].active) {
            ++activeOrStarted;
            continue;
        }
        if (startExternalOutputSlot(i, outError)) {
            ++activeOrStarted;
        }
    }

    if (activeOrStarted == 0) {
        if (outError.isEmpty())
            outError = tr("Failed to start enabled outputs.");
        return false;
    }

    m_isExtOutputActive = true;
    emit externalOutputStateChanged(true);
    return true;
}

void BroadcastEngine::stopAllExternalOutputs() {
    bool wasAny = m_isExtOutputActive;
    for (int i = 0; i < static_cast<int>(m_extOutputs.size()); ++i) {
        auto &slot = m_extOutputs[static_cast<size_t>(i)];
        if (slot.active) {
            wasAny = true;
            if (slot.output) {
                slot.output->setEnabled(false);
                slot.output->setSource(nullptr);
                slot.output.reset();
            }
            if (slot.srtStream) {
                slot.srtStream->Stop();
                slot.srtStream.reset();
            }
            if (slot.displayWindow) {
                slot.displayWindow->shutdownCleanly();
                slot.displayWindow.reset();
            }
            slot.active = false;
        }
    }
    updateMultiviewLifecycle();
    m_isExtOutputActive = false;
    if (wasAny) {
        emit externalOutputStateChanged(false);
    }
}

bool BroadcastEngine::setExternalOutputEnabled(bool enabled) {
    if (!enabled) {
        stopAllExternalOutputs();
        return true;
    }
    QString err;
    return startAllExternalOutputs(err);
}

QString BroadcastEngine::externalOutputLiveStatsText(int index) {
    if (index < 0 || index >= static_cast<int>(m_extOutputs.size()))
        return QString();
    auto &slot = m_extOutputs[static_cast<size_t>(index)];
    if (!slot.active)
        return QString();

    const QString name = externalOutputDisplayName(index);
    if (slot.config.type == ExternalOutputType::Srt && slot.srtStream) {
        LStream::Stats ss{};
        slot.srtStream->getStats(ss);
        const double sentMb = static_cast<double>(ss.totalBytesSent) / (1024.0 * 1024.0);
        return QString("%1   |   %2 Mbps   |   Sent: %3 MB   |   Drop: %4")
            .arg(name)
            .arg(ss.bitrateMbps, 0, 'f', 2)
            .arg(sentMb, 0, 'f', 1)
            .arg(ss.droppedFrames);
    }
    if (slot.output) {
        LOutput::OutputStats os{};
        slot.output->getStats(os);
        QString tallyPart;
        if (slot.config.type == ExternalOutputType::Vtp) {
            bool tPgm = false, tPvw = false;
            slot.output->getTally(tPgm, tPvw);
            const QString tStr = tPgm ? QStringLiteral("PGM") : (tPvw ? QStringLiteral("PVW") : QStringLiteral("Idle"));
            tallyPart = QString("   |   Tally: %1").arg(tStr);
        }
        return QString("%1   |   Displayed: %2   |   Drop: %3%4")
            .arg(name)
            .arg(os.displayedFrames)
            .arg(os.droppedFrames)
            .arg(tallyPart);
    }
    if (slot.config.type == ExternalOutputType::Display && slot.displayWindow) {
        QScreen *scr = slot.displayWindow->screen();
        if (!scr) {
            scr = DisplayOutputWindow::resolveScreen(slot.config.displayScreenName, slot.config.displayScreenIndex);
        }
        const QString res = scr ? QString("%1x%2").arg(scr->geometry().width()).arg(scr->geometry().height())
                                : QStringLiteral("Active");
        const QString modeStr = slot.config.displayFullscreen ? tr("Fullscreen") : tr("Windowed");
        return QString("%1   |   %2   |   %3   |   %4")
            .arg(name, externalOutputSourceLabel(index), res, modeStr);
    }
    return name;
}

LMultiview *BroadcastEngine::ensureMultiview() {
    if (!m_multiview) {
        m_multiview = std::make_unique<LMultiview>();
        m_multiview->setVideoFormat(m_videoFormat);
        rebuildMultiviewLayout();
    }
    return m_multiview.get();
}

void BroadcastEngine::setMultiviewWindowOpen(bool open) {
    m_multiviewWindowOpen = open;
    updateMultiviewLifecycle();
}

void BroadcastEngine::updateMultiviewLifecycle(bool allowDestroy) {
    bool needed = m_multiviewWindowOpen;
    if (!needed) {
        for (const auto &out : m_outputs) {
            if (out.active && out.baseMode == OutputVideoSource::Multiview) {
                needed = true;
                break;
            }
        }
    }
    if (!needed) {
        for (const auto &slot : m_extOutputs) {
            if (slot.active && slot.config.outputBusIndex == EXT_BUS_MULTIVIEW) {
                needed = true;
                break;
            }
        }
    }

    if (needed && !m_multiview) {
        ensureMultiview();
    } else if (!needed && allowDestroy && m_multiview) {
        m_multiview.reset();
    }
}

void BroadcastEngine::setMultiviewOrientation(MultiviewOrientation orientation) {
    m_mvOrientation = orientation;
    rebuildMultiviewLayout();
}

void BroadcastEngine::setMultiviewBaseCount(int baseCount) {
    m_mvBaseCount = std::clamp(baseCount, 0, 4);
    rebuildMultiviewLayout();
}

int BroadcastEngine::effectiveMultiviewBaseCount() const {
    size_t videoCount = 0;
    for (const auto &chPtr : m_channels) {
        if (chPtr && chPtr->hasVideo())
            ++videoCount;
    }
    int baseCount = 2, rows = 2, cols = 4;
    computeMultiviewGridDimensions(videoCount, m_mvOrientation, m_mvBaseCount, baseCount, rows, cols);
    return baseCount;
}

void BroadcastEngine::multiviewGridDimensions(int &outRows, int &outCols) const {
    size_t videoCount = 0;
    for (const auto &chPtr : m_channels) {
        if (chPtr && chPtr->hasVideo())
            ++videoCount;
    }
    int baseCount = 2;
    computeMultiviewGridDimensions(videoCount, m_mvOrientation, m_mvBaseCount, baseCount, outRows, outCols);
}

void BroadcastEngine::setMultiviewSwapPvwPgm(bool swap) {
    m_mvSwapPvwPgm = swap;
    rebuildMultiviewLayout();
}

QString BroadcastEngine::multiviewSlotSource(int slotIndex) const {
    if (slotIndex < 0 || slotIndex >= m_mvSlotAssignments.size())
        return QString();
    return m_mvSlotAssignments.at(slotIndex);
}

void BroadcastEngine::setMultiviewSlotSource(int slotIndex, const QString &sourceId) {
    if (slotIndex < 0 || slotIndex >= 64)
        return;
    while (m_mvSlotAssignments.size() <= slotIndex)
        m_mvSlotAssignments.append(QString());
    m_mvSlotAssignments[slotIndex] = (sourceId == QLatin1String("__auto__")) ? QString() : sourceId;
    rebuildMultiviewLayout();
}

void BroadcastEngine::resetMultiviewSlotsToAuto() {
    m_mvSlotAssignments.clear();
    rebuildMultiviewLayout();
}

void BroadcastEngine::rebuildMultiviewLayout() {
    if (!m_multiview)
        return;

    std::vector<ChannelStrip *> videoChannels;
    videoChannels.reserve(m_channels.size());
    for (const auto &chPtr : m_channels) {
        if (chPtr && chPtr->hasVideo())
            videoChannels.push_back(chPtr.get());
    }

    int baseCount = 2;
    int gridRows = 2;
    int gridCols = 4;
    computeMultiviewGridDimensions(videoChannels.size(), m_mvOrientation, m_mvBaseCount, baseCount, gridRows, gridCols);
    const size_t maxCells = static_cast<size_t>(gridRows * gridCols);

    m_multiview->setupGrid(m_mvOrientation, baseCount);
    if (m_mvSwapPvwPgm) {
        m_multiview->setPVWSource(programDirtySource());
        m_multiview->setPGMSource(presetPreviewSource());
        m_multiview->setGridName("PVW", "PGM");
        m_multiview->setGridName("PGM", "PVW");
    } else {
        m_multiview->setPVWSource(presetPreviewSource());
        m_multiview->setPGMSource(programDirtySource());
        m_multiview->setGridName("PVW", "PVW");
        m_multiview->setGridName("PGM", "PGM");
    }

    for (size_t mvIdx = 0; mvIdx < maxCells && gridCols > 0; ++mvIdx) {
        const int row = static_cast<int>(mvIdx / static_cast<size_t>(gridCols)) + 1;
        const int col = static_cast<int>(mvIdx % static_cast<size_t>(gridCols)) + 1;
        const QString assigned = multiviewSlotSource(static_cast<int>(mvIdx));

        LObject *obj = nullptr;
        QString label;
        QString tallyId;

        if (assigned == QLatin1String("__none__")) {
            continue;
        } else if (assigned == QLatin1String("__pvw__")) {
            obj = presetPreviewSource();
            label = tr("Preview");
        } else if (assigned == QLatin1String("__pgm__")) {
            obj = programDirtySource();
            label = tr("Program");
        } else if (assigned.startsWith(QLatin1String("__bus:"))) {
            const int busIdx = assigned.mid(6).toInt();
            if (busIdx >= 0 && busIdx < NUM_OUTPUT_BUSES) {
                obj = outputMixer(busIdx);
                label = m_outputs[busIdx].name;
            }
        } else if (!assigned.isEmpty() && assigned != QLatin1String("__auto__")) {
            if (ChannelStrip *ch = findChannel(assigned)) {
                if (ch->hasVideo()) {
                    obj = ch->outputObject();
                    label = ch->name();
                    tallyId = ch->id();
                }
            }
        } else {
            if (mvIdx < videoChannels.size()) {
                ChannelStrip *ch = videoChannels[mvIdx];
                obj = ch->outputObject();
                label = ch->name();
                tallyId = ch->id();
            }
        }

        if (!obj)
            continue;

        m_multiview->setGridPos(obj, row, col, 0, label.toStdString());
        if (assigned == QLatin1String("__pgm__") || (!tallyId.isEmpty() && tallyId == m_programChannelId))
            m_multiview->setGridPGM(row, col);
        else if (assigned == QLatin1String("__pvw__") || (!tallyId.isEmpty() && tallyId == m_previewChannelId))
            m_multiview->setGridPVW(row, col);
    }
}

void BroadcastEngine::newProject() {
    if (m_overlayAnimTimer) {
        m_overlayAnimTimer->stop();
    }
    stopAutoTransitionAnim();
    if (m_stingerAnim) {
        m_stingerAnim->stop();
    }
    stopRecording();
    stopStreaming();
    stopAllExternalOutputs();
    m_extOutputs.clear();
    m_nextExtOutputNum = 1;

    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        clearPendingOverlayIn(i);
    }
    for (const auto &ch : m_channels) {
        if (ch && ch->characterSource()) {
            ch->characterSource()->shutdownPlayback();
        }
    }
    emit projectAboutToReset();
    for (const auto &ch : m_channels) {
        if (ch) {
            emit channelAboutToBeRemoved(ch->id());
        }
    }

    resetTransitionAudioState();
    m_currentProjectPath.clear();
    m_stingerPath.clear();
    m_resolvedStingerPath.clear();
    ++m_transitionToken;
    m_autoTransitionPending = false;
    m_previewChannelId.clear();
    m_programChannelId.clear();
    if (m_switcher) {
        m_switcher->setTransition(0.0f);
        m_switcher->setProgram(nullptr);
        m_switcher->setPreview(nullptr);
    }

    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        m_pendingOverlayOut[i] = {};
        m_overlays[i].onAir = false;
        m_overlays[i].nativeGfxAnim = false;
        m_overlays[i].sourceId.clear();
        m_overlays[i].keySourceId.clear();
        m_overlays[i].fillObject = nullptr;
        m_overlays[i].keyObject = nullptr;
        emit dskStateChanged(i, false);
    }

    for (auto &out : m_outputs) {
        out.baseMode = OutputVideoSource::ProgramClean;
        out.directChannelId.clear();
    }
    syncAllOutputs(false);
    m_multiview.reset();
    m_mvBaseCount = 0;
    m_mvSwapPvwPgm = false;
    m_mvSlotAssignments.clear();

    m_soloPreviewChannelId.clear();
    for (const auto &ch : m_channels) {
        if (!ch)
            continue;
        ch->clearColorReference();
        ch->clearSubLayers();
        if (m_mainAudioMixer) {
            m_mainAudioMixer->removeTrack(ch->id().toStdString());
        }
    }
    m_channels.clear();
    m_appliedAudioStates.clear();
    m_nextChannelNumber = 1;
    m_sequences.clear();
    m_activeSequenceId.clear();
    m_nextSequenceNumber = 1;
    m_uiChannelOrder.clear();

    QString moviesDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (moviesDir.isEmpty()) {
        moviesDir = QDir::homePath() + "/Videos";
    }
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        m_recorders[r].config = RecordingConfig{};
        m_recorders[r].config.enabled = (r == 0);
        m_recorders[r].config.outputBusIndex = std::min(r, NUM_OUTPUT_BUSES - 1);
        m_recorders[r].config.folderPath = moviesDir;
        m_recorders[r].config.filePrefix = QString("now2mix_rec%1").arg(r + 1);
    }
    const QString defStreamCodec = defaultStreamVideoCodec();
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        m_streamers[s].config = StreamConfig{};
        m_streamers[s].config.enabled = (s == 0);
        m_streamers[s].config.outputBusIndex = 0;
        m_streamers[s].config.platformId = QStringLiteral("youtube");
        m_streamers[s].config.serverRegionId = QStringLiteral("yt_rtmp");
        m_streamers[s].config.url = QStringLiteral("rtmp://a.rtmp.youtube.com/live2");
        m_streamers[s].config.videoCodec = defStreamCodec;
    }

    if (m_mainAudioMixer) {
        m_mainAudioMixer->setMasterGain(100);
        m_mainAudioMixer->setMasterMute(false);
    }
    if (m_switcher) {
        m_switcher->setMasterMute(false);
    }

    syncAllOutputs(false);
    rebuildMultiviewLayout();
    emit audioPreviewStateChanged();
    emit sequencesChanged();
    emit channelsChanged();
    emit tallyChanged();
}

QByteArray BroadcastEngine::serializeProjectJson() const {
    QJsonObject root;
    root["app"] = "now2mix";
    root["version"] = 2;
    root["video_format"] = static_cast<int>(m_videoFormat.setVideoFormat);
    root["audio_format"] = static_cast<int>(m_audioFormat.setAudioFormat);
    root["stinger_path"] = m_stingerPath;
    root["stinger_duration_ms"] = m_stingerDurationMs;
    root["overlay_duration_ms"] = m_overlayDurationMs;
    root["transition_type"] = m_transitionType;
    root["multiview_orientation"] = static_cast<int>(m_mvOrientation);
    root["multiview_base_count"] = m_mvBaseCount;
    root["multiview_swap_pvw_pgm"] = m_mvSwapPvwPgm;
    QJsonArray mvSlotsArr;
    for (const QString &slotSrc : m_mvSlotAssignments) {
        mvSlotsArr.append(slotSrc);
    }
    root["multiview_slots"] = mvSlotsArr;
    root["preview_channel"] = m_previewChannelId;
    root["program_channel"] = m_programChannelId;

    QJsonArray chArr;
    for (const auto &ch : m_channels) {
        chArr.append(ch->toJson());
    }
    root["channels"] = chArr;

    QJsonArray seqArr;
    for (const auto &seq : m_sequences) {
        QJsonObject so;
        so["id"] = seq.id;
        so["name"] = seq.name;
        so["locked"] = seq.locked;
        QJsonArray idsArr;
        for (const QString &cid : seq.channelIds) {
            idsArr.append(cid);
        }
        so["channels"] = idsArr;
        seqArr.append(so);
    }
    root["sequences"] = seqArr;
    root["active_sequence"] = m_activeSequenceId;
    QJsonArray uiOrderArr;
    for (const QString &cid : uiChannelOrder()) {
        uiOrderArr.append(cid);
    }
    root["ui_channel_order"] = uiOrderArr;

    QJsonArray ovArr;
    for (int i = 0; i < MAX_OVERLAYS; ++i) {
        const auto &s = m_overlays[i];
        QJsonObject o;
        o["index"] = i;
        o["fill_id"] = s.sourceId;
        o["key_id"] = s.keySourceId;
        o["rate_ms"] = s.rateMs;
        o["on_air"] = s.onAir;
        ovArr.append(o);
    }
    root["overlays"] = ovArr;

    QJsonObject masterAudObj;
    masterAudObj["global_muted"] = isMasterMuted();
    masterAudObj["master_gain"] = masterGain();
    masterAudObj["main_preview"] = m_mainAudioPreviewEnabled;
    root["main_audio_master"] = masterAudObj;

    QJsonArray outArr;
    for (int i = 0; i < NUM_OUTPUT_BUSES; ++i) {
        QJsonObject busObj;
        busObj["index"] = i;
        busObj["name"] = m_outputs[i].name;
        busObj["base_mode"] = static_cast<int>(m_outputs[i].baseMode);
        busObj["direct_channel"] = m_outputs[i].directChannelId;
        busObj["dsk_mask"] = static_cast<int>(m_outputs[i].overlayMask);
        outArr.append(busObj);
    }
    root["outputs"] = outArr;

    QJsonArray recArr;
    for (int r = 0; r < NUM_RECORDERS; ++r) {
        const RecordingConfig &rc = m_recorders[r].config;
        QJsonObject recObj;
        recObj["index"] = r;
        recObj["enabled"] = rc.enabled;
        recObj["bus"] = rc.outputBusIndex;
        recObj["audio_channels"] = rc.audioChannels;
        recObj["folder"] = rc.folderPath;
        recObj["prefix"] = rc.filePrefix;
        recObj["container"] = rc.container;
        recObj["vcodec"] = rc.videoCodec;
        recObj["acodec"] = rc.audioCodec;
        recObj["vbitrate"] = rc.videoBitrateKbps;
        recObj["abitrate"] = rc.audioBitrateKbps;
        recObj["split_min"] = rc.splitMinutes;
        recArr.append(recObj);
    }
    root["recorders"] = recArr;

    QJsonArray strmArr;
    for (int s = 0; s < NUM_STREAMERS; ++s) {
        const StreamConfig &sc = m_streamers[s].config;
        QJsonObject strmObj;
        strmObj["index"] = s;
        strmObj["enabled"] = sc.enabled;
        strmObj["name"] = sc.name;
        strmObj["platform"] = sc.platformId;
        strmObj["region"] = sc.serverRegionId;
        strmObj["bus"] = sc.outputBusIndex;
        strmObj["audio_channels"] = sc.audioChannels;
        strmObj["url"] = sc.url;
        strmObj["key"] = sc.streamKey;
        strmObj["vcodec"] = sc.videoCodec;
        strmObj["vbitrate"] = sc.videoBitrateKbps;
        strmObj["abitrate"] = sc.audioBitrateKbps;
        strmObj["clone"] = sc.cloneToFile;
        strmObj["clone_path"] = sc.cloneFilePath;
        strmObj["advanced_enabled"] = sc.advancedEnabled;
        strmObj["bitrate_mode"] = sc.bitrateMode;
        strmObj["preset"] = sc.encoderPreset;
        strmObj["profile"] = sc.encoderProfile;
        strmObj["tune"] = sc.encoderTune;
        strmObj["gop_sec"] = sc.keyframeIntervalSec;
        strmObj["srt_latency_ms"] = sc.srtLatencyMs;
        strmObj["srt_passphrase"] = sc.srtPassphrase;
        strmObj["srt_mode"] = sc.srtMode;
        strmObj["rtsp_transport"] = sc.rtspTransport;
        strmObj["custom_params"] = sc.customParams;
        strmArr.append(strmObj);
    }
    root["streams"] = strmArr;

    QJsonArray extArr;
    for (const auto &slot : m_extOutputs) {
        const ExternalOutputConfig &ec = slot.config;
        QJsonObject eo;
        eo["id"] = ec.id;
        eo["label"] = ec.label;
        eo["enabled"] = ec.enabled;
        eo["running"] = slot.active;
        eo["type"] = static_cast<int>(ec.type);
        eo["bus"] = ec.outputBusIndex;
        eo["direct_channel"] = ec.directChannelId;
        eo["device_index"] = ec.deviceIndex;
        eo["channel_index"] = ec.channelIndex;
        eo["format_index"] = ec.formatIndex;
        eo["keying"] = ec.keyingMode;
        eo["stream_name"] = ec.streamName;
        eo["ndi_color"] = ec.ndiColorFormat;
        eo["vtp_transport"] = ec.vtpTransport;
        eo["vtp_quality"] = ec.vtpQuality;
        eo["vtp_proxy"] = ec.vtpProxy;
        eo["vtp_audio"] = ec.vtpAudioCodec;
        eo["vtp_fec"] = ec.vtpFec;
        eo["vtp_alpha"] = ec.vtpAlpha;
        eo["srt_mode"] = ec.srtMode;
        eo["srt_host"] = ec.srtHost;
        eo["srt_port"] = ec.srtPort;
        eo["srt_latency_ms"] = ec.srtLatencyMs;
        eo["srt_passphrase"] = ec.srtPassphrase;
        eo["srt_stream_id"] = ec.srtStreamId;
        eo["srt_vcodec"] = ec.srtVideoCodec;
        eo["srt_vbitrate"] = ec.srtVideoBitrateKbps;
        eo["srt_abitrate"] = ec.srtAudioBitrateKbps;
        eo["display_screen_index"] = ec.displayScreenIndex;
        eo["display_screen_name"] = ec.displayScreenName;
        eo["display_fullscreen"] = ec.displayFullscreen;
        eo["scope_source"] = ec.scopeSourceId;
        eo["scope_type"] = ec.scopeType;
        eo["scope_intensity"] = ec.scopeIntensity;
        eo["scope_graticule"] = ec.scopeGraticule;
        extArr.append(eo);
    }
    root["external_outputs"] = extArr;

    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool BroadcastEngine::writeProjectJsonToFile(const QString &filePath, const QByteArray &jsonBytes) const {
    if (filePath.isEmpty())
        return false;
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QSaveFile sf(filePath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    if (sf.write(jsonBytes) != jsonBytes.size())
        return false;
    return sf.commit();
}

bool BroadcastEngine::saveProject(const QString &filePath) {
    if (!writeProjectJsonToFile(filePath, serializeProjectJson()))
        return false;
    m_currentProjectPath = filePath;
    return true;
}

bool BroadcastEngine::loadProject(const QString &filePath) {
    return loadProjectInternal(filePath, true);
}

bool BroadcastEngine::loadAutoSession(const QString &filePath) {
    return loadProjectInternal(filePath, false);
}

bool BroadcastEngine::loadProjectInternal(const QString &filePath, bool updateCurrentPath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
        return false;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();

    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;

    const QString prevProjPath = m_currentProjectPath;
    newProject();

    const QJsonObject root = doc.object();
    const auto vFmt = static_cast<vF_Type>(root.value("video_format").toInt(static_cast<int>(vF::HD1080_50p)));
    const auto aFmt = static_cast<aF_Type>(root.value("audio_format").toInt(static_cast<int>(aF::_16B_48K_2CH)));
    applyMasterFormat(vFmt, aFmt);

    setStingerConfig(root.value("stinger_path").toString(), root.value("stinger_duration_ms").toInt(1000));
    setOverlayDurationMs(root.value("overlay_duration_ms").toInt(400));
    if (root.contains("transition_type")) {
        setTransitionType(root.value("transition_type").toString("fade"), m_stingerPath);
    }
    if (root.contains("multiview_orientation")) {
        const int mvOri = std::clamp(root.value("multiview_orientation").toInt(0), 0, 3);
        m_mvOrientation = static_cast<MultiviewOrientation>(mvOri);
    }
    m_mvBaseCount = std::clamp(root.value("multiview_base_count").toInt(0), 0, 4);
    m_mvSwapPvwPgm = root.value("multiview_swap_pvw_pgm").toBool(false);
    m_mvSlotAssignments.clear();
    if (root.contains("multiview_slots") && root.value("multiview_slots").isArray()) {
        for (const QJsonValue &sv : root.value("multiview_slots").toArray()) {
            m_mvSlotAssignments.append(sv.toString());
        }
    }

    const QJsonArray chArr = root.value("channels").toArray();
    for (const QJsonValue &v : chArr) {
        const QJsonObject co = v.toObject();
        const QString cid = co.value("id").toString();
        ChannelStrip *strip = addChannel(ChannelStrip::specFromJson(co), cid);
        if (strip) {
            strip->restoreSettingsFromJson(co);
            syncChannelAudioState(strip);
        }
    }
    for (const auto &ch : m_channels) {
        refreshChannelSceneLayers(ch.get(), 0);
    }

    m_sequences.clear();
    m_nextSequenceNumber = 1;
    const QJsonArray seqArr = root.value("sequences").toArray();
    for (const QJsonValue &sv : seqArr) {
        const QJsonObject so = sv.toObject();
        InputSequence seq;
        seq.id = so.value("id").toString().trimmed();
        if (seq.id.isEmpty()) {
            seq.id = QStringLiteral("seq_%1").arg(m_nextSequenceNumber++);
        } else if (seq.id.startsWith(QLatin1String("seq_"))) {
            bool ok = false;
            const int parsed = seq.id.mid(4).toInt(&ok);
            if (ok && parsed >= 1) {
                m_nextSequenceNumber = std::max(m_nextSequenceNumber, parsed + 1);
            }
        }
        seq.name = so.value("name").toString(tr("Sequence")).trimmed();
        if (seq.name.isEmpty())
            seq.name = tr("Sequence");
        seq.locked = so.value("locked").toBool(false);
        for (const QJsonValue &idVal : so.value("channels").toArray()) {
            const QString cid = idVal.toString();
            if (findChannel(cid) && !seq.channelIds.contains(cid)) {
                seq.channelIds.append(cid);
            }
        }
        m_sequences.push_back(seq);
    }
    const QString savedActiveSeq = root.value("active_sequence").toString().trimmed();
    m_activeSequenceId = (!savedActiveSeq.isEmpty() && findSequence(savedActiveSeq)) ? savedActiveSeq : QString();

    if (root.contains("ui_channel_order") && root.value("ui_channel_order").isArray()) {
        QStringList loadedOrder;
        for (const QJsonValue &ov : root.value("ui_channel_order").toArray()) {
            const QString cid = ov.toString();
            if (findChannel(cid) && !loadedOrder.contains(cid)) {
                loadedOrder.append(cid);
            }
        }
        for (const auto &ch : m_channels) {
            if (ch && !loadedOrder.contains(ch->id())) {
                loadedOrder.append(ch->id());
            }
        }
        m_uiChannelOrder = loadedOrder;
    } else {
        m_uiChannelOrder = uiChannelOrder();
    }
    emit sequencesChanged();

    const QString savedPgm = root.value("program_channel").toString();
    const QString savedPvw = root.value("preview_channel").toString();
    if (!savedPgm.isEmpty())
        setProgramChannel(savedPgm, false);
    if (!savedPvw.isEmpty())
        setPreviewChannel(savedPvw);

    const QJsonArray ovArr = root.value("overlays").toArray();
    for (const QJsonValue &v : ovArr) {
        const QJsonObject oo = v.toObject();
        const int idx = oo.value("index").toInt(-1);
        if (idx >= 0 && idx < MAX_OVERLAYS) {
            assignOverlay(idx, oo.value("fill_id").toString(), oo.value("key_id").toString(), oo.value("rate_ms").toInt(400));
            m_overlays[idx].onAir = oo.value("on_air").toBool(false);
            emit dskStateChanged(idx, m_overlays[idx].onAir);
        }
    }

    const QJsonObject masterAudObj = root.value("main_audio_master").toObject();
    if (!masterAudObj.isEmpty()) {
        setMasterMute(masterAudObj.value("global_muted").toBool(false));
        setMasterGain(masterAudObj.value("master_gain").toInt(100));
        setMainAudioPreviewEnabled(masterAudObj.value("main_preview").toBool(true));
    }

    const QJsonArray outArr = root.value("outputs").toArray();
    for (const QJsonValue &val : outArr) {
        const QJsonObject busObj = val.toObject();
        const int idx = busObj.value("index").toInt(-1);
        if (idx >= 0 && idx < NUM_OUTPUT_BUSES) {
            m_outputs[idx].name = busObj.value("name").toString(m_outputs[idx].name);
            m_outputs[idx].baseMode = static_cast<OutputVideoSource>(busObj.value("base_mode").toInt(0));
            m_outputs[idx].directChannelId = busObj.value("direct_channel").toString();
            m_outputs[idx].overlayMask = static_cast<uint8_t>(busObj.value("dsk_mask").toInt(0xFF));
        }
    }

    if (root.contains("recorders") && root.value("recorders").isArray()) {
        const QJsonArray recArr = root.value("recorders").toArray();
        for (int i = 0; i < recArr.size(); ++i) {
            const QJsonObject recObj = recArr[i].toObject();
            const int r = recObj.value("index").toInt(i);
            if (r < 0 || r >= NUM_RECORDERS)
                continue;
            RecordingConfig &rc = m_recorders[r].config;
            rc.enabled = recObj.value("enabled").toBool(r == 0);
            rc.outputBusIndex = std::clamp(recObj.value("bus").toInt(r), 0, NUM_OUTPUT_BUSES - 1);
            rc.audioChannels = recObj.value("audio_channels").toInt(0);
            rc.folderPath = recObj.value("folder").toString(rc.folderPath);
            rc.filePrefix = recObj.value("prefix").toString(QString("now2mix_rec%1").arg(r + 1));
            rc.container = recObj.value("container").toString("mp4");
            rc.videoCodec = recObj.value("vcodec").toString("h264");
            rc.audioCodec = recObj.value("acodec").toString("aac");
            rc.videoBitrateKbps = recObj.value("vbitrate").toInt(15000);
            rc.audioBitrateKbps = recObj.value("abitrate").toInt(192);
            rc.splitMinutes = recObj.value("split_min").toInt(0);
        }
    } else {
        const QJsonObject recObj = root.value("recording").toObject();
        if (!recObj.isEmpty()) {
            RecordingConfig &rc = m_recorders[0].config;
            rc.enabled = true;
            rc.outputBusIndex = std::clamp(recObj.value("bus").toInt(0), 0, NUM_OUTPUT_BUSES - 1);
            rc.audioChannels = recObj.value("audio_channels").toInt(0);
            rc.folderPath = recObj.value("folder").toString(rc.folderPath);
            rc.filePrefix = recObj.value("prefix").toString("now2mix_rec1");
            rc.container = recObj.value("container").toString("mp4");
            rc.videoCodec = recObj.value("vcodec").toString("h264");
            rc.audioCodec = recObj.value("acodec").toString("aac");
            rc.videoBitrateKbps = recObj.value("vbitrate").toInt(15000);
            rc.audioBitrateKbps = recObj.value("abitrate").toInt(192);
            rc.splitMinutes = recObj.value("split_min").toInt(0);
        }
    }

    const QString defCodec = defaultStreamVideoCodec();
    if (root.contains("streams") && root.value("streams").isArray()) {
        const QJsonArray strmArr = root.value("streams").toArray();
        for (int i = 0; i < strmArr.size(); ++i) {
            const QJsonObject strmObj = strmArr[i].toObject();
            const int s = strmObj.value("index").toInt(i);
            if (s < 0 || s >= NUM_STREAMERS)
                continue;
            StreamConfig &sc = m_streamers[s].config;
            sc.enabled = strmObj.value("enabled").toBool(s == 0);
            sc.name = strmObj.value("name").toString().trimmed();
            QString plat = strmObj.value("platform").toString("youtube");
            QString defaultRegion;
            if (plat == QLatin1String("youtube_rtmp")) {
                plat = QStringLiteral("youtube");
                defaultRegion = QStringLiteral("yt_rtmp");
            } else if (plat == QLatin1String("youtube_rtmps")) {
                plat = QStringLiteral("youtube");
                defaultRegion = QStringLiteral("yt_rtmps");
            } else if (plat == QLatin1String("youtube_backup")) {
                plat = QStringLiteral("youtube");
                defaultRegion = QStringLiteral("yt_backup_rtmp");
            } else if (plat == QLatin1String("youtube")) {
                defaultRegion = QStringLiteral("yt_rtmp");
            }
            sc.platformId = plat;
            sc.serverRegionId = strmObj.value("region").toString(defaultRegion);
            sc.outputBusIndex = std::clamp(strmObj.value("bus").toInt(0), 0, NUM_OUTPUT_BUSES - 1);
            sc.audioChannels = strmObj.value("audio_channels").toInt(2);
            sc.url = strmObj.value("url").toString(sc.url);
            sc.streamKey = strmObj.value("key").toString();
            sc.videoCodec = strmObj.value("vcodec").toString(defCodec);
            if (sc.videoCodec.trimmed().isEmpty())
                sc.videoCodec = defCodec;
            sc.videoBitrateKbps = strmObj.value("vbitrate").toInt(6000);
            sc.audioBitrateKbps = strmObj.value("abitrate").toInt(160);
            sc.cloneToFile = strmObj.value("clone").toBool(false);
            sc.cloneFilePath = strmObj.value("clone_path").toString();
            sc.advancedEnabled = strmObj.value("advanced_enabled").toBool(false);
            sc.bitrateMode = strmObj.value("bitrate_mode").toString("cbr");
            sc.encoderPreset = strmObj.value("preset").toString("veryfast");
            sc.encoderProfile = strmObj.value("profile").toString("high");
            sc.encoderTune = strmObj.value("tune").toString("zerolatency");
            sc.keyframeIntervalSec = strmObj.value("gop_sec").toInt(2);
            sc.srtLatencyMs = std::clamp(strmObj.value("srt_latency_ms").toInt(200), 80, 2000);
            sc.srtPassphrase = strmObj.value("srt_passphrase").toString();
            sc.srtMode = strmObj.value("srt_mode").toString("caller");
            sc.rtspTransport = strmObj.value("rtsp_transport").toString("tcp");
            sc.customParams = strmObj.value("custom_params").toString();
        }
    } else {
        const QJsonObject strmObj = root.value("streaming").toObject();
        if (!strmObj.isEmpty()) {
            StreamConfig &sc = m_streamers[0].config;
            sc.enabled = true;
            sc.platformId = QStringLiteral("custom");
            sc.serverRegionId = QStringLiteral("custom");
            sc.outputBusIndex = std::clamp(strmObj.value("bus").toInt(0), 0, NUM_OUTPUT_BUSES - 1);
            sc.audioChannels = strmObj.value("audio_channels").toInt(2);
            sc.url = strmObj.value("url").toString();
            sc.streamKey = strmObj.value("key").toString();
            sc.videoCodec = strmObj.value("vcodec").toString(defCodec);
            sc.videoBitrateKbps = strmObj.value("vbitrate").toInt(6000);
            sc.audioBitrateKbps = strmObj.value("abitrate").toInt(160);
        }
    }

    std::vector<int> autoStartExtIndices;
    if (root.contains("external_outputs") && root.value("external_outputs").isArray()) {
        const QJsonArray extArr = root.value("external_outputs").toArray();
        for (const QJsonValue &ev : extArr) {
            const QJsonObject eo = ev.toObject();
            ExternalOutputConfig ec;
            ec.id = eo.value("id").toString();
            ec.label = eo.value("label").toString();
            ec.enabled = eo.value("enabled").toBool(true);
            ec.type = static_cast<ExternalOutputType>(std::clamp(eo.value("type").toInt(1), 0, 4));
            ec.outputBusIndex = std::clamp(eo.value("bus").toInt(0), 0, EXT_BUS_DIRECT_CHANNEL);
            ec.directChannelId = eo.value("direct_channel").toString();
            ec.deviceIndex = eo.value("device_index").toInt(0);
            ec.channelIndex = eo.value("channel_index").toInt(0);
            ec.formatIndex = eo.value("format_index").toInt(-1);
            ec.keyingMode = eo.value("keying").toString("none");
            ec.streamName = eo.value("stream_name").toString("now2mix_out");
            ec.ndiColorFormat = eo.value("ndi_color").toString("UYVY");
            ec.vtpTransport = eo.value("vtp_transport").toString("tcp");
            ec.vtpQuality = eo.value("vtp_quality").toInt(90);
            ec.vtpProxy = eo.value("vtp_proxy").toBool(true);
            ec.vtpAudioCodec = eo.value("vtp_audio").toString("pcm");
            ec.vtpFec = eo.value("vtp_fec").toBool(false);
            ec.vtpAlpha = eo.value("vtp_alpha").toBool(true);
            ec.srtMode = eo.value("srt_mode").toString("listener");
            ec.srtHost = eo.value("srt_host").toString("0.0.0.0");
            ec.srtPort = eo.value("srt_port").toInt(9000);
            ec.srtLatencyMs = eo.value("srt_latency_ms").toInt(200);
            ec.srtPassphrase = eo.value("srt_passphrase").toString();
            ec.srtStreamId = eo.value("srt_stream_id").toString();
            ec.srtVideoCodec = eo.value("srt_vcodec").toString(defCodec);
            if (ec.srtVideoCodec.trimmed().isEmpty())
                ec.srtVideoCodec = defCodec;
            ec.srtVideoBitrateKbps = eo.value("srt_vbitrate").toInt(10000);
            ec.srtAudioBitrateKbps = eo.value("srt_abitrate").toInt(192);
            ec.displayScreenIndex = eo.value("display_screen_index").toInt(1);
            ec.displayScreenName = eo.value("display_screen_name").toString();
            ec.displayFullscreen = eo.value("display_fullscreen").toBool(true);
            ec.scopeSourceId = eo.value("scope_source").toString(QStringLiteral("__pgm__"));
            ec.scopeType = std::clamp(eo.value("scope_type").toInt(0), 0, 5);
            ec.scopeIntensity = std::clamp(eo.value("scope_intensity").toInt(120), 20, 400);
            ec.scopeGraticule = eo.value("scope_graticule").toBool(true);
            const int addedIdx = addExternalOutput(ec);
            if (addedIdx >= 0 && eo.value("running").toBool(false)) {
                autoStartExtIndices.push_back(addedIdx);
            }
        }
    }

    refreshOutputRouting();
    syncAllOutputs(false);
    rebuildMultiviewLayout();
    updateTallyAndAfv();
    for (int extIdx : autoStartExtIndices) {
        QString ignoreErr;
        startExternalOutputSlot(extIdx, ignoreErr);
    }
    if (updateCurrentPath) {
        m_currentProjectPath = filePath;
        emit projectLoaded(filePath);
    } else {
        m_currentProjectPath = prevProjPath;
    }
    return true;
}
