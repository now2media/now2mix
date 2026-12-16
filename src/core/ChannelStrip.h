#ifndef CHANNELSTRIP_H
#define CHANNELSTRIP_H

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include "CgPackage.h"
#include "GfxSequenceLoader.h"
#include "LFormat.h"

class LObject;
class LLive;
class LFile;
class LPlaylist;
class LStreamPlay;
class LCharacter;
class LSignal;
class LAudioFilter;
class LAudioSource;
class LColor;
class LMixer;
class FirstFrameCueSink;

enum class InputType {
    Video = 0,          // Video File (LFile)
    List = 1,           // Video Playlist (LPlaylist)
    Camera = 2,         // Capture Card / Camera (LLive: DeckLink, USB)
    NetworkCapture = 3, // VTP 2.0 / NDI / Desktop Capture (LLive)
    Stream = 4,         // SRT / RTMP / RTSP / UDP (LStreamPlay)
    Image = 5,          // Alpha Image / Logo (LSignal)
    AudioInput = 6,     // Audio Device or Audio File (LAudioSource / LLive / LFile)
    Gfx = 7,            // GFX Sequence (.gfxs / Empty GFX via LCharacter)
    MixerScene = 8,     // Mixer / Overlay Scene (LMixer with transparent background)
    MatteBars = 9,      // Color Matte (LSignal) / Color Bars (LLive)
    Cg = 10             // Built-in CG / KJ Title Designer (.n2mcg via LCharacter)
};

enum class AudioActiveMode {
    Apv = 0, // Audio Follows Program Video (Default)
    On = 1,  // Always On
    Off = 2  // Muted on Main Mixer (meter still active in gray)
};

struct AudioDspConfig {
    bool nrEnabled = false;
    int nrAmountDb = 12;       // 1 .. 97 dB
    int nrFloorDb = -50;       // -80 .. -20 dB

    bool gateEnabled = false;
    int gateThresholdDb = -32;     // Close threshold (-80 .. -5 dB)
    int gateOpenThresholdDb = -26; // Open threshold (-80 .. 0 dB)
    int gateHoldMs = 150;          // Hold time before closing (0 .. 1000 ms)

    bool compEnabled = false;
    int compThresholdDb = -18; // -40 .. 0 dB
    int compRatio = 4;         // 2 .. 20

    bool eqEnabled = false;
    int highpassHz = 0;        // 0 = off, 40..300 Hz
    int bassDb = 0;            // -15 .. +15 dB @ 120 Hz
    int midDb = 0;             // -15 .. +15 dB @ 1000 Hz
    int trebleDb = 0;          // -15 .. +15 dB @ 6000 Hz
};

struct SceneSubLayer {
    QString layerId;
    QString sourceChannelId;
    QString imagePath;
    float posX = 0.0f;
    float posY = 0.0f;
    float width = 1920.0f;
    float height = 1080.0f;
    float cropLeft = 0.0f;   // 0.0 .. 0.9
    float cropRight = 0.0f;
    float cropTop = 0.0f;
    float cropBottom = 0.0f;
    int alpha = 255;
    int borderSize = 0;
    int borderRadius = 0;
    QString borderColor = QStringLiteral("#FFFFFF");
    int zIndex = 1;
};

struct ResolvedSceneSource {
    QString channelId;
    LObject *object = nullptr;
    QString directImagePath;
};

struct OverlayTransform {
    float posX = 0.0f;       // normalized 0..1 (top-left origin)
    float posY = 0.0f;       // normalized 0..1 (top-left origin)
    float width = 1.0f;      // normalized 0..1
    float height = 1.0f;     // normalized 0..1
    float cropLeft = 0.0f;   // 0.0..0.9
    float cropTop = 0.0f;    // 0.0..0.9
    float cropRight = 0.0f;  // 0.0..0.9
    float cropBottom = 0.0f; // 0.0..0.9
    int borderSize = 0;      // px
    QString borderColor = QStringLiteral("#ffffff");
    int borderRadius = 0;    // 0..50 %
};

struct InputCreationSpec {
    InputType type = InputType::Video;
    QString name;

    // Live / Camera / NetworkCapture / AudioDevice (LLive)
    int deviceIndex = 0;
    int channelIndex = 0;
    int formatIndex = 0;
    QString deviceName;
    QString channelName;
    int networkSubMode = 0; // 0=VTP 2.0, 1=NDI, 2=Desktop
    QString vtpTier = QStringLiteral("full");
    QString vtpTransport = QStringLiteral("tcp");
    bool vtpAutoReconnect = true;
    bool ndiLowBandwidth = false;

    // Video / Image / AudioFile / Gfx
    QString filePath;
    bool loop = true;
    bool deinterlace = true;
    int audioTrackIndex = 0;
    int imageScaleMode = 1; // 0=Stretch, 1=Fit, 2=Fill, 3=Original

    // Playlist (List)
    QStringList playlistFiles;

    // Stream (SRT / RTMP / RTSP / UDP)
    QString streamProtocol = QStringLiteral("srt");
    QString streamUrl;
    bool lowLatency = true;
    int srtLatencyMs = 200;
    QString srtPassphrase;
    QString srtStreamId;
    QString rtspTransport = QStringLiteral("tcp");
    int bufferMb = 3;

    // Audio Input
    int audioInputSubMode = 0; // 0=Audio Device (LLive), 1=Audio File (LFile), 2=System Audio Input (LAudioSource)
    int audioChannels = 2;     // 0=Disabled, 2, 4, 6, 8, 16

    // GFX (.gfxs) & CG (.n2mcg)
    bool emptyGfx = false;
    int cgPresetIndex = 1; // 0=Empty, 1=LowerThird2Line, 2=BreakingCrawlClock, 3=ScorebugTimer, 4=CornerClockBug

    // Matte / Color Bars
    int matteBarsMode = 0; // 0=Color Matte (LSignal), 1=Color Bars (LLive)
    QString solidColorHex = QStringLiteral("#000000");
};

class ChannelStrip {
public:
    ChannelStrip(const QString &id, const InputCreationSpec &spec, const videoFormatProps &masterVf, const audioFormatProps &masterAf);
    ~ChannelStrip();

    QString id() const { return m_id; }
    QString name() const { return m_spec.name; }
    void setName(const QString &name) { m_spec.name = name; }

    InputType type() const { return m_spec.type; }
    QString typeBadgeText() const;
    QString sourceSummaryText() const;
    bool hasAudio() const;
    bool isMediaControllable() const;
    bool isPlaylist() const { return m_spec.type == InputType::List; }
    bool isGfx() const { return m_spec.type == InputType::Gfx; }
    bool isCg() const { return m_spec.type == InputType::Cg; }
    bool isAnimatedGraphic() const { return isGfx() || isCg(); }
    bool isImage() const { return m_spec.type == InputType::Image; }
    bool isScene() const { return m_spec.type == InputType::MixerScene; }
    bool isAudioOnly() const { return m_spec.type == InputType::AudioInput; }
    bool hasVideo() const { return !isAudioOnly(); }
    bool isSwitcherInput() const { return hasVideo() && !isGfx() && !isCg(); }
    bool isColorMatte() const { return m_spec.type == InputType::MatteBars && m_spec.matteBarsMode == 0; }
    bool canOverlay() const { return hasVideo(); }
    bool supportsOverlayTransform() const { return hasVideo() && !isGfx() && !isCg() && !isScene(); }
    const OverlayTransform &overlayTransform() const { return m_overlayTransform; }
    void setOverlayTransform(const OverlayTransform &t) { m_overlayTransform = t; }
    bool supportsColorAndKey() const {
        return m_spec.type == InputType::Video ||
               m_spec.type == InputType::List ||
               m_spec.type == InputType::Camera ||
               m_spec.type == InputType::NetworkCapture ||
               m_spec.type == InputType::Stream ||
               m_spec.type == InputType::Image;
    }
    bool supportsMirror() const { return m_live != nullptr || m_file != nullptr; }
    bool supportsDeinterlace() const { return m_live != nullptr || m_file != nullptr; }
    bool supportsAudioDsp() const { return hasAudio(); }

    const InputCreationSpec &spec() const { return m_spec; }
    void changeSource(const InputCreationSpec &newSpec);

    LLive *liveSource() const { return m_live; }
    LAudioSource *audioInputSource() const { return m_audioSource; }
    LFile *fileSource() const { return m_file; }
    LPlaylist *playlistSource() const { return m_playlist; }
    LStreamPlay *streamSource() const { return m_streamPlay; }
    LCharacter *characterSource() const { return m_character; }
    LSignal *signalSource() const { return m_signal; }
    LMixer *sceneMixer() const { return m_sceneMixer.get(); }

    // Color & keying (created on demand)
    LColor *colorProcessor() const { return m_color.get(); }
    LColor *ensureColorProcessor();
    bool isColorGradingEnabled() const { return m_colorGradingEnabled; }
    void setColorGradingEnabled(bool on);
    void syncColorMasterEnable();
    QString colorMatchRefChannelId() const { return m_colorMatchRefChannelId; }
    void setColorMatchRefChannelId(const QString &channelId) { m_colorMatchRefChannelId = channelId; }
    void clearColorReference();
    static void shutdownBackgroundWorkerPool();

    void setSolidColor(const QString &hex);
    bool isMirrored() const { return m_mirrorHoriz; }
    void setMirrored(bool mirror);
    bool isDeinterlaced() const { return m_spec.deinterlace; }
    void setDeinterlace(bool deinterlace);

    LObject *rawSource() const { return m_rawSource; }
    LObject *audioSource() const;
    LObject *outputObject() const;

    void updateMasterFormat(const videoFormatProps &vf, const audioFormatProps &af);

    // Playback / Media Controls
    void playMedia();
    void restartMedia();
    void pauseMedia();
    void stopMedia();
    void refreshPausedPreviewFrame();
    bool isMediaPlaying() const;
    bool isMediaPaused() const;
    bool isMediaStopped() const;
    void setMediaLoop(bool loop);
    bool isMediaLoop() const { return m_spec.loop; }
    QString mediaTimeStatus() const;

    // Video List (LPlaylist) Navigation & Live Editing
    void nextPlaylistItem();
    void prevPlaylistItem();
    void jumpToPlaylistItem(int index);
    int currentPlaylistIndex() const;
    QStringList playlistFiles() const { return m_spec.playlistFiles; }
    void addPlaylistFiles(const QStringList &paths);
    void removePlaylistItem(int index);
    void movePlaylistItem(int fromIndex, int delta);

    // Transition Automation Flags
    bool autoPlayOnProgram() const { return m_autoPlayOnPgm; }
    void setAutoPlayOnProgram(bool on) { m_autoPlayOnPgm = on; }
    bool autoRestartOnProgram() const { return m_autoRestartOnPgm; }
    void setAutoRestartOnProgram(bool on) { m_autoRestartOnPgm = on; }
    bool autoPauseOffProgram() const { return m_autoPauseOffPgm; }
    void setAutoPauseOffProgram(bool on) { m_autoPauseOffPgm = on; }

    // UI Card Layout State (Collapse / Minimize)
    bool isCardCollapsed() const { return m_cardCollapsed; }
    void setCardCollapsed(bool collapsed) { m_cardCollapsed = collapsed; }
    bool isCardMinimized() const { return m_cardMinimized; }
    void setCardMinimized(bool minimized) { m_cardMinimized = minimized; }

    // GFX (.gfxs) & CG (.n2mcg) Controls & Live Editing
    bool loadGfxFile(const QString &gfxsPath);
    void playGfxIn();
    void playGfxOut();
    bool hasGfxInAnimation() const;
    bool hasGfxOutAnimation() const;
    int graphicOutDurationMs(double masterFps) const;
    bool isGfxPlaybackFinished() const;
    void parkGfxPreview();
    GfxSequenceData &gfxData() { return m_gfxData; }
    const GfxSequenceData &gfxData() const { return m_gfxData; }
    bool updateGfxText(const QString &itemId, const QString &newText);
    bool updateGfxImage(const QString &itemId, const QString &newImagePath);

    // Built-in CG / KJ (.n2mcg) Designer, DateTime & Live Timer
    bool loadCgPackage(const QString &packagePath);
    bool saveCgPackage(const QString &packagePath, const QImage &previewImg = QImage());
    void applyCgData(const CgProjectData &data, bool preservePlayhead = true);
    bool applyGfxFromCgData(const CgProjectData &data, bool preservePlayhead = true, bool saveToFile = false, const QImage &previewImg = QImage());
    CgProjectData &cgData() { return m_cgData; }
    const CgProjectData &cgData() const { return m_cgData; }
    void tickDynamicCg();
    bool hasCgTimer() const { return isCg() && m_cgData.hasTimerItem(); }
    bool isCgTimerRunning() const { return m_cgTimerRunning; }
    void startCgTimer();
    void pauseCgTimer();
    void toggleCgTimer();
    void resetCgTimer();
    int currentCgTimerSeconds() const;
    QString cgTimerStatusText() const;

    // Tally (VTP 2.0) & Live Discovery Rebind
    void updateTally(bool onProgram, bool onPreview);
    void setVtpStreamTier(const QString &tier);
    void pollLiveDiscovery();
    bool hasActiveAudioDsp() const;

    // Scene layer mixer
    const std::vector<SceneSubLayer> &subLayers() const { return m_subLayers; }
    void setSubLayers(const std::vector<SceneSubLayer> &layers,
                      const std::vector<ResolvedSceneSource> &resolvedSources,
                      int animateDurationMs = 0);
    void clearSubLayers();

    // Audio Channel Count (2, 4, 6, 8, 16)
    int audioChannelCount() const { return m_audioChannels; }
    void setAudioChannelCount(int chCount);
    static aF_Type audioFormatForChannels(int chCount);
    static audioFormatProps makeAudioFormatProps(aF_Type fmt);

    // Audio strip state
    AudioActiveMode audioMode() const { return m_audioMode; }
    void setAudioMode(AudioActiveMode mode) { m_audioMode = mode; }

    int userGain() const { return m_userGain; }
    void setUserGain(int g) { m_userGain = g; }
    int userDelayMs() const { return m_userDelayMs; }
    void setUserDelayMs(int ms) { m_userDelayMs = ms; }

    // Per-channel gain (0..15) and stereo pair links
    int sourceChannelGain(int ch) const { return (ch >= 0 && ch < 16) ? m_chGains[ch] : 100; }
    void setSourceChannelGain(int ch, int gain) { if (ch >= 0 && ch < 16) m_chGains[ch] = gain; }
    bool sourceChannelMuted(int ch) const { return (ch >= 0 && ch < 16) ? m_chMutes[ch] : false; }
    void setSourceChannelMuted(int ch, bool mute) { if (ch >= 0 && ch < 16) m_chMutes[ch] = mute; }

    bool isPairLinked(int pairIdx) const { return (pairIdx >= 0 && pairIdx < 8) ? m_pairLinked[pairIdx] : false; }
    void setPairLinked(int pairIdx, bool linked);

    // Crosspoint routing matrix
    const std::vector<std::pair<int, int>> &audioRoutes() const { return m_audioRoutes; }
    bool channelMainSend(int srcCh) const { return (srcCh >= 0 && srcCh < 16) ? m_chMainSend[srcCh] : false; }
    void setChannelMainSend(int srcCh, bool enabled);
    bool hasAudioRoute(int srcCh, int dstCh) const;
    bool hasEffectiveAudioRoute(int srcCh, int dstCh, int masterChannels = 2) const;
    bool hasAnyRouteForSource(int srcCh, int masterChannels) const;
    QString routeSummaryForSource(int srcCh, int masterChannels) const;
    void setAudioRoute(int srcCh, int dstCh, bool enabled);
    void clearAudioRoutes();
    void clearAudioRoutesForSource(int srcCh);
    void resetDefaultAudioRoutes(int masterChannels = 2);

    // Audio DSP (Noise Gate, Compressor, EQ via LAudioFilter)
    const AudioDspConfig &audioDsp() const { return m_audioDsp; }
    void setAudioDsp(const AudioDspConfig &dsp);

    QJsonObject toJson() const;
    static InputCreationSpec specFromJson(const QJsonObject &obj);
    void restoreSettingsFromJson(const QJsonObject &obj);

private:
    friend class FirstFrameCueSink;
    void onFirstCueFrameDelivered();
    void initializeSource();
    void stopAndDestroySource(std::unique_ptr<LColor> detachedColor = nullptr,
                              std::shared_ptr<LAudioFilter> detachedAudioFilter = nullptr);
    void rebuildAudioFilter();
    void rebuildSceneComposition(const std::vector<ResolvedSceneSource> &resolvedSources, int animateDurationMs);

    QString m_id;
    InputCreationSpec m_spec;
    videoFormatProps m_masterVf;
    audioFormatProps m_masterAf;

    LObject *m_rawSource = nullptr;
    LLive *m_live = nullptr;
    LAudioSource *m_audioSource = nullptr;
    LFile *m_file = nullptr;
    LPlaylist *m_playlist = nullptr;
    LStreamPlay *m_streamPlay = nullptr;
    LCharacter *m_character = nullptr;
    LSignal *m_signal = nullptr;
    std::shared_ptr<FirstFrameCueSink> m_cueSink;
    std::atomic<int> m_cueFramesRemaining{0};

    std::shared_ptr<LAudioFilter> m_audioFilter;
    std::unique_ptr<LColor> m_color;
    bool m_colorGradingEnabled = false;
    QString m_colorMatchRefChannelId;
    bool m_mirrorHoriz = false;
    std::shared_ptr<std::mutex> m_sourceGate = std::make_shared<std::mutex>();
    std::shared_ptr<std::atomic<bool>> m_sourceAlive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_liveNeedsDiscoveryBind = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> m_discoveryTaskBusy = std::make_shared<std::atomic<bool>>(false);
    int m_liveDiscoveryPollTick = 0;
    std::unique_ptr<LMixer> m_sceneMixer;

    GfxSequenceData m_gfxData;
    CgProjectData m_cgData;
    mutable bool m_cgTimerRunning = false;
    mutable int m_cgTimerBaseSec = 0;
    std::chrono::steady_clock::time_point m_cgTimerStartPoint{};
    QMap<QString, QString> m_lastCgDynamicStrings;
    std::vector<SceneSubLayer> m_subLayers;
    std::map<std::string, QString> m_sceneLayerImagePaths;
    OverlayTransform m_overlayTransform;

    bool m_autoPlayOnPgm = true;
    bool m_autoRestartOnPgm = false;
    bool m_autoPauseOffPgm = true;
    bool m_cardCollapsed = false;
    bool m_cardMinimized = false;

    int m_audioChannels = 2;
    AudioActiveMode m_audioMode = AudioActiveMode::Apv;
    int m_userGain = 100;
    int m_userDelayMs = 0;

    std::array<int, 16> m_chGains{};
    std::array<bool, 16> m_chMutes{};
    std::array<bool, 16> m_chMainSend{};
    std::array<bool, 8> m_pairLinked{};
    std::vector<std::pair<int, int>> m_audioRoutes;
    AudioDspConfig m_audioDsp;
};

#endif // CHANNELSTRIP_H
