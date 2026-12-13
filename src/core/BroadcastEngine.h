#ifndef BROADCASTENGINE_H
#define BROADCASTENGINE_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "ChannelStrip.h"
#include "LFormat.h"
#include "LMixer.h"
#include "LMultiview.h"
#include "LOutput.h"
#include "LRecorder.h"
#include "LStream.h"

class DisplayOutputWindow;
class LSwitcher;
class LAudioMixer;
class LObject;
class LSink;
class QTimer;
class QVariantAnimation;

enum class OutputVideoSource {
    ProgramClean = 0,
    Preview = 1,
    Multiview = 2,
    DirectChannel = 3
};

struct OverlaySlot {
    int index = 0; // 0..7 (Overlay 1..8)
    QString sourceId;
    QString keySourceId;
    LObject *fillObject = nullptr;
    LObject *keyObject = nullptr;
    bool onAir = false;
    bool nativeGfxAnim = false;
    int rateMs = 400;
    int alpha = 255;
};

struct InputSequence {
    QString id;
    QString name;
    bool locked = false;
    QStringList channelIds;
};

struct RecordingConfig {
    bool enabled = true;
    int outputBusIndex = 0; // 0..3 -> Output 1..4
    int audioChannels = 0;  // 0 = Follow Main Mixer, or 2, 4, 6, 8, 16
    QString folderPath;
    QString filePrefix = QStringLiteral("now2mix");
    QString container = QStringLiteral("mp4");
    QString videoCodec = QStringLiteral("h264");
    QString audioCodec = QStringLiteral("aac");
    int videoBitrateKbps = 15000;
    int audioBitrateKbps = 192;
    int splitMinutes = 0;
};

struct StreamConfig {
    bool enabled = true;
    QString name;
    int outputBusIndex = 0;
    int audioChannels = 2; // 2 (Default Stereo), 4, 6, 8
    QString platformId = QStringLiteral("youtube");
    QString serverRegionId = QStringLiteral("yt_rtmp");
    QString url = QStringLiteral("rtmp://a.rtmp.youtube.com/live2");
    QString streamKey;
    QString videoCodec = QStringLiteral("libopenh264");
    int videoBitrateKbps = 6000;
    int audioBitrateKbps = 160;
    bool cloneToFile = false;
    QString cloneFilePath;

    // Advanced Encoder Options
    bool advancedEnabled = false;
    QString bitrateMode = QStringLiteral("cbr");         // cbr, vbr
    QString encoderPreset = QStringLiteral("veryfast");  // ultrafast, superfast, veryfast, faster, fast, medium
    QString encoderProfile = QStringLiteral("high");     // high, main, baseline
    QString encoderTune = QStringLiteral("zerolatency"); // zerolatency, film, animation, none
    int keyframeIntervalSec = 2;
    int srtLatencyMs = 200;
    QString srtPassphrase;
    QString srtMode = QStringLiteral("caller");          // caller, listener, rendezvous
    QString rtspTransport = QStringLiteral("tcp");       // tcp, udp
    QString customParams;
};

enum class StreamHealthState {
    Offline = 0,
    WarmingUp,
    Healthy,
    LowBitrate,
    Disconnected
};

struct StreamHealthInfo {
    int slotIndex = 0;
    bool active = false;
    bool connected = false;
    double actualMbps = 0.0;
    double targetMbps = 0.0;
    int healthPercent = 0; // 0..100
    StreamHealthState state = StreamHealthState::Offline;
};

enum class ExternalOutputType {
    Hardware = 0, // DeckLink SDI / HDMI
    Ndi = 1,      // NDI Network Output
    Vtp = 2,      // VTP 2.0 Studio Output
    Srt = 3,      // SRT Contribution Output
    Display = 4   // Fullscreen / Secondary Monitor Output (2nd, 3rd, 4th Screen)
};

struct ExternalOutputConfig {
    QString id;
    QString label;
    bool enabled = true;
    ExternalOutputType type = ExternalOutputType::Ndi;
    int outputBusIndex = 0; // 0..3=Output 1..4, 4=Multiview, 5=Video Scopes, 6=Direct Input Channel
    QString directChannelId;

    // Hardware SDI / HDMI
    int deviceIndex = 0;
    int channelIndex = 0;
    int formatIndex = -1; // -1 = Follow System Format (NDI/VTP), >=0 = explicit mode
    QString keyingMode = QStringLiteral("none"); // none, internal, external, fill, key

    // NDI / VTP 2.0
    QString streamName = QStringLiteral("now2mix_out");
    QString ndiColorFormat = QStringLiteral("UYVY"); // UYVY, BGRA
    QString vtpTransport = QStringLiteral("tcp");
    int vtpQuality = 90;
    bool vtpProxy = true;
    QString vtpAudioCodec = QStringLiteral("pcm");
    bool vtpFec = false;
    bool vtpAlpha = true;

    // SRT Output
    QString srtMode = QStringLiteral("listener"); // listener, caller, rendezvous
    QString srtHost = QStringLiteral("0.0.0.0");
    int srtPort = 9000;
    int srtLatencyMs = 200;
    QString srtPassphrase;
    QString srtStreamId;
    QString srtVideoCodec = QStringLiteral("libopenh264");
    int srtVideoBitrateKbps = 10000;
    int srtAudioBitrateKbps = 192;

    // Display / Secondary Monitor & Scopes Output
    int displayScreenIndex = 1;
    QString displayScreenName;
    bool displayFullscreen = true;
    QString scopeSourceId = QStringLiteral("__pgm__");
    int scopeType = 0; // 0=QuadView, 1=WaveformLuma, 2=WaveformRGB, 3=ParadeRGB, 4=Vectorscope, 5=Histogram
    int scopeIntensity = 120;
    bool scopeGraticule = true;
};

class BroadcastEngine : public QObject {
    Q_OBJECT

public:
    static constexpr int NUM_OUTPUT_BUSES = 4;
    static constexpr int EXT_BUS_MULTIVIEW = 4;
    static constexpr int EXT_BUS_SCOPES = 5;
    static constexpr int EXT_BUS_DIRECT_CHANNEL = 6;
    static constexpr int MAX_OVERLAYS = 8;
    static constexpr int NUM_RECORDERS = 3;
    static constexpr int NUM_STREAMERS = 5;

    explicit BroadcastEngine(QObject *parent = nullptr);
    ~BroadcastEngine() override;

    // Master Format & Stinger
    void applyMasterFormat(vF_Type videoFmt, aF_Type audioFmt = aF::_16B_48K_2CH);
    void setMasterAudioFormat(aF_Type audioFmt);
    void setMasterAudioChannels(int chCount);
    int masterAudioChannels() const;
    vF_Type masterVideoFormat() const { return m_videoFormat.setVideoFormat; }
    aF_Type masterAudioFormat() const { return m_audioFormat.setAudioFormat; }
    const videoFormatProps &videoFormat() const { return m_videoFormat; }
    const audioFormatProps &audioFormat() const { return m_audioFormat; }
    QString masterFormatLabel() const;

    void setStingerConfig(const QString &patternPath, int durationMs);
    QString stingerPath() const { return m_stingerPath; }
    int stingerDurationMs() const { return m_stingerDurationMs; }

    void setOverlayDurationMs(int durationMs);
    int overlayDurationMs() const { return m_overlayDurationMs; }

    // Channels / Inputs
    ChannelStrip *addChannel(const InputCreationSpec &spec, const QString &forcedId = QString());
    bool changeChannelSource(const QString &channelId, const InputCreationSpec &newSpec);
    bool removeChannel(const QString &channelId);
    bool isChannelOnAir(const QString &channelId) const;
    ChannelStrip *findChannel(const QString &channelId) const;
    const std::vector<std::unique_ptr<ChannelStrip>> &channels() const { return m_channels; }
    std::vector<ResolvedSceneSource> resolvedLayerSourcesFor(const ChannelStrip *excludeStrip) const;
    void refreshChannelSceneLayers(ChannelStrip *strip, int animateDurationMs = 0);
    void applyChannelSubLayers(ChannelStrip *strip, const std::vector<SceneSubLayer> &layers, int animateDurationMs = 0);
    void notifyChannelOutputChanged(ChannelStrip *strip);
    void pollLiveDiscovery();

    // Input Sequences (Tab Groups with Lock Protection)
    const std::vector<InputSequence> &sequences() const { return m_sequences; }
    const InputSequence *findSequence(const QString &seqId) const;
    QString activeSequenceId() const { return m_activeSequenceId; }
    void setActiveSequenceId(const QString &seqId);
    QString addSequence(const QString &name = QString());
    bool renameSequence(const QString &seqId, const QString &newName);
    bool setSequenceLocked(const QString &seqId, bool locked);
    bool isSequenceLocked(const QString &seqId) const;
    bool removeSequence(const QString &seqId);
    bool isChannelInSequence(const QString &seqId, const QString &channelId) const;
    bool isChannelLockedByAnySequence(const QString &channelId) const;
    bool addChannelToSequence(const QString &seqId, const QString &channelId);
    bool removeChannelFromSequence(const QString &seqId, const QString &channelId);
    QStringList uiChannelOrder() const;
    bool reorderChannelInActiveView(const QString &draggedChannelId,
                                    const QString &targetChannelId,
                                    bool insertAfter);

    // Preview / Program & Transitions
    QString previewChannelId() const { return m_previewChannelId; }
    QString programChannelId() const { return m_programChannelId; }
    void setPreviewChannel(const QString &channelId);
    void setProgramChannel(const QString &channelId, bool triggerAutomation = true);

    void triggerCut();
    void triggerAutoTransition(double durationMs);
    void setTBarProgress(float progress01);
    void setTransitionType(const QString &type, const QString &arg = QString());
    QString transitionType() const { return m_transitionType; }

    LSwitcher *switcher() const { return m_switcher.get(); }
    LObject *presetPreviewSource() const;
    LObject *programCleanSource() const;
    LObject *programDirtySource();

    // Overlays 1..8 & Direct Output LMixers 1..4
    const OverlaySlot &overlaySlot(int overlayIndex) const;
    int findOverlayForChannel(const QString &channelId) const;
    void assignOverlay(int overlayIndex, const QString &fillChannelId, const QString &keyChannelId = QString(), int rateMs = -1);
    void unassignOverlay(int overlayIndex);
    bool isOverlayActive(int overlayIndex) const;
    bool isOverlayOutPending(int overlayIndex) const;
    void setOverlayOnAir(int overlayIndex, bool wantOnAir, bool smoothFade, bool unassignAfterOff = false);
    bool toggleOverlayCut(int overlayIndex);
    bool toggleOverlayAuto(int overlayIndex);

    LMixer *outputMixer(int index);
    QString outputBusName(int index) const { return (index >= 0 && index < NUM_OUTPUT_BUSES) ? m_outputs[index].name : QString(); }
    OutputVideoSource outputVideoSource(int index) const;
    QString outputDirectChannelId(int index) const;
    bool isOutputOverlayEnabled(int index, int overlayIndex) const;
    void configureOutputMixer(int index, OutputVideoSource mode, const QString &directChannelId, uint8_t overlayMask);
    void refreshOutputRouting();
    void syncAllOutputs(bool animateOverlays = false);

    // Broadcast Discrete Main Audio Console (2, 4, 6, 8, or 16 Channels)
    LAudioMixer *mainAudioMixer() const { return m_mainAudioMixer.get(); }
    bool isChannelLiveOnAir(const ChannelStrip *strip) const;
    bool isChannelAudibleOnMain(const ChannelStrip *strip) const;
    void setChannelGain(const QString &channelId, int gainPercent);
    void setChannelDelayMs(const QString &channelId, int delayMs);
    void setChannelAudioMode(const QString &channelId, AudioActiveMode mode);
    void setSourceAudioChannelCount(const QString &channelId, int chCount);
    void setSourceChannelGain(const QString &channelId, int srcCh, int gainPercent);
    void setSourceChannelMute(const QString &channelId, int srcCh, bool muted);
    void setSourcePairLinked(const QString &channelId, int pairIdx, bool linked);
    void setSourceAudioRoute(const QString &channelId, int srcCh, int dstCh, bool enabled);
    void setSourceStereoPairRoute(const QString &channelId, int srcPairIdx, int dstPairIdx, bool enabled);
    void setSourceMainPairRoute(const QString &channelId, int srcCh, bool enabled);
    void syncChannelAudioState(ChannelStrip *strip);

    int masterGain() const;
    void setMasterGain(int gainPercent);
    float masterChannelLevel(int dstCh) const;
    void setMasterMute(bool muted);
    bool isMasterMuted() const;

    // Audio Preview / Solo Monitoring (via LPreview)
    bool isMainAudioPreviewEnabled() const { return m_mainAudioPreviewEnabled; }
    void setMainAudioPreviewEnabled(bool enabled);
    QString soloPreviewChannelId() const { return m_soloPreviewChannelId; }
    void setSoloPreviewChannelId(const QString &channelId);
    void toggleChannelAudioPreview(const QString &channelId);

    // Recording (3 Independent LRecorder Slots)
    const RecordingConfig &recordingConfig(int recorderIndex = 0) const;
    void setRecordingConfig(int recorderIndex, const RecordingConfig &cfg);
    void setRecordingConfig(const RecordingConfig &cfg) { setRecordingConfig(0, cfg); }
    bool isRecorderActive(int recorderIndex) const;
    QString currentRecordingFile(int recorderIndex = 0) const;
    LRecorder::Stats recordingStats(int recorderIndex = 0);
    bool startRecorder(int recorderIndex, QString &outError);
    void stopRecorder(int recorderIndex);
    bool startRecording(QString &outError);
    void stopRecording();
    void splitRecordingNow();
    bool isRecording() const { return m_isRecording; }

    // Streaming (5 Independent LStream Slots)
    static QStringList availableStreamVideoCodecs();
    static QString defaultStreamVideoCodec();
    const StreamConfig &streamConfig(int streamIndex = 0) const;
    void setStreamConfig(int streamIndex, const StreamConfig &cfg);
    void setStreamConfig(const StreamConfig &cfg) { setStreamConfig(0, cfg); }
    bool isStreamActive(int streamIndex) const;
    bool isStreamSlotReady(int streamIndex) const;
    bool hasReadyEnabledStream() const;
    bool startStreamSlot(int streamIndex, QString &outError);
    void stopStreamSlot(int streamIndex);
    bool startStreaming(QString &outError);
    void stopStreaming();
    bool isStreaming() const { return m_isStreaming; }
    LStream::Stats streamingStats(int streamIndex = 0);
    QString streamDisplayName(int streamIndex) const;
    StreamHealthInfo streamHealth(int streamIndex);
    StreamHealthState overallStreamHealth(int *outWorstSlot = nullptr);

    // Dynamic Outputs (Hardware SDI/HDMI, NDI, VTP 2.0, SRT)
    int externalOutputCount() const { return static_cast<int>(m_extOutputs.size()); }
    const ExternalOutputConfig &externalOutputConfig(int index) const;
    int addExternalOutput(const ExternalOutputConfig &cfg);
    bool updateExternalOutput(int index, const ExternalOutputConfig &cfg);
    bool removeExternalOutput(int index);
    bool isExternalOutputSlotActive(int index) const;
    bool hasEnabledExternalOutput() const;
    bool startExternalOutputSlot(int index, QString &outError);
    void stopExternalOutputSlot(int index);
    bool startAllExternalOutputs(QString &outError);
    void stopAllExternalOutputs();
    bool setExternalOutputEnabled(bool enabled);
    bool isExternalOutputEnabled() const { return m_isExtOutputActive; }
    LOutput *externalOutputProbe() const { return m_extProbe.get(); }
    QString externalOutputDisplayName(int index) const;
    QString externalOutputSourceLabel(int index) const;
    QString externalOutputLiveStatsText(int index);

    // Multiview (Lazy On-Demand LMultiview)
    LMultiview *multiview() const { return m_multiview.get(); }
    LMultiview *ensureMultiview();
    void setMultiviewWindowOpen(bool open);
    MultiviewOrientation multiviewOrientation() const { return m_mvOrientation; }
    void setMultiviewOrientation(MultiviewOrientation orientation);
    int multiviewBaseCount() const { return m_mvBaseCount; }
    void setMultiviewBaseCount(int baseCount);
    int effectiveMultiviewBaseCount() const;
    void multiviewGridDimensions(int &outRows, int &outCols) const;
    bool multiviewSwapPvwPgm() const { return m_mvSwapPvwPgm; }
    void setMultiviewSwapPvwPgm(bool swap);
    QString multiviewSlotSource(int slotIndex) const;
    void setMultiviewSlotSource(int slotIndex, const QString &sourceId);
    void resetMultiviewSlotsToAuto();
    void rebuildMultiviewLayout();

    // Project Persistence (.n2mix)
    void newProject();
    QByteArray serializeProjectJson() const;
    bool writeProjectJsonToFile(const QString &filePath, const QByteArray &jsonBytes) const;
    bool saveProject(const QString &filePath);
    bool loadProject(const QString &filePath);
    bool loadAutoSession(const QString &filePath);
    QString currentProjectPath() const { return m_currentProjectPath; }
    void setCurrentProjectPath(const QString &filePath) { m_currentProjectPath = filePath; }

signals:
    void masterFormatChanged(const QString &formatLabel);
    void masterAudioChannelsChanged(int channels);
    void audioRoutingChanged(const QString &channelId);
    void audioPreviewStateChanged();
    void projectAboutToReset();
    void channelAboutToBeRemoved(const QString &channelId);
    void channelsChanged();
    void sequencesChanged();
    void tallyChanged();
    void dskStateChanged(int dskIndex, bool onAir);
    void recordingStateChanged(bool active);
    void streamingStateChanged(bool active);
    void externalOutputStateChanged(bool active);
    void projectLoaded(const QString &filePath);

private:
    struct PendingOverlayOut {
        bool active = false;
        bool isGfx = false;
        bool unassignWhenDone = false;
        int elapsedMs = 0;
        int maxDurationMs = 0;
    };

    struct PendingOverlayIn {
        bool active = false;
        int elapsedMs = 0;
        int maxWaitMs = 150;
        LObject *watchedSource = nullptr;
        std::shared_ptr<LSink> readySink;
        std::function<void()> cancelSink;
    };

    struct OutputMixerEntry {
        QString name;
        OutputVideoSource baseMode = OutputVideoSource::ProgramClean;
        QString directChannelId;
        uint8_t overlayMask = 0xFF;
        bool active = false;
        std::unique_ptr<LMixer> mixer;
    };

    struct ExternalOutputSlot {
        ExternalOutputConfig config;
        std::unique_ptr<LOutput> output;
        std::unique_ptr<LStream> srtStream;
        std::unique_ptr<DisplayOutputWindow> displayWindow;
        bool active = false;
    };

    void onOverlayAnimTick();
    void clearPendingOverlayIn(int overlayIndex);
    void completePendingOverlayIn(int overlayIndex);
    void syncSingleOutputMixer(int index, bool animateOverlays);
    void rebindChannelConsumers(ChannelStrip *strip);
    bool restartExtSrtSlotById(const QString &slotId);
    void updateMultiviewLifecycle(bool allowDestroy = true);
    void clearColorReferencesTo(const QString &channelId);
    void stopAutoTransitionAnim();
    void updateTallyAndAfv();
    bool isChannelInActiveOverlay(const ChannelStrip *strip) const;
    bool isChannelUsedByBus(const QString &busChannelId, const QString &targetChannelId) const;
    float channelTransitionGainFactor(const ChannelStrip *strip) const;
    void applyTransitionAudioCrossfade();
    void resetTransitionAudioState();
    void handleProgramTransitionEffects(const QString &oldPgmId, const QString &newPgmId);
    LObject *resolveOutputBaseObject(const OutputMixerEntry &entry) const;
    LObject *resolveScopeSourceObject(const QString &scopeSourceId);
    LObject *resolveExternalOutputSourceObject(const ExternalOutputConfig &cfg);
    void syncDisplayOutputSlot(ExternalOutputSlot &slot, bool repositionWindow);
    void syncAllActiveDisplayOutputs();
    void stopExternalOutputById(const QString &slotId);
    bool loadProjectInternal(const QString &filePath, bool updateCurrentPath);

    videoFormatProps m_videoFormat;
    audioFormatProps m_audioFormat;

    QString m_stingerPath;
    QString m_resolvedStingerPath;
    int m_stingerDurationMs = 1000;
    int m_overlayDurationMs = 400;
    QString m_transitionType = QStringLiteral("fade");
    bool m_autoTransitionPending = false;
    bool m_stingerMidpointSwapped = false;
    uint64_t m_transitionToken = 0;
    uint64_t m_autoTransActiveToken = 0;
    QVariantAnimation *m_stingerAnim = nullptr;
    QVariantAnimation *m_autoTransAnim = nullptr;
    QVariantAnimation *m_audioXfadeAnim = nullptr;
    bool m_transitionAudioActive = false;
    float m_transitionProgress = 0.0f;
    QString m_transitionOutChannelId;
    QString m_transitionInChannelId;

    std::unique_ptr<LSwitcher> m_switcher;
    std::unique_ptr<LAudioMixer> m_mainAudioMixer;
    bool m_mainAudioPreviewEnabled = true;
    QString m_soloPreviewChannelId;

    std::array<OverlaySlot, MAX_OVERLAYS> m_overlays{};
    std::array<PendingOverlayIn, MAX_OVERLAYS> m_pendingOverlayIn{};
    std::array<PendingOverlayOut, MAX_OVERLAYS> m_pendingOverlayOut{};
    QTimer *m_overlayAnimTimer = nullptr;
    std::array<OutputMixerEntry, NUM_OUTPUT_BUSES> m_outputs{};
    std::vector<std::unique_ptr<ChannelStrip>> m_channels;

    QString m_previewChannelId;
    QString m_programChannelId;
    int m_nextChannelNumber = 1;
    std::vector<InputSequence> m_sequences;
    QString m_activeSequenceId;
    int m_nextSequenceNumber = 1;
    QStringList m_uiChannelOrder;

    struct RecorderSlotEntry {
        RecordingConfig config;
        std::unique_ptr<LRecorder> recorder;
        bool active = false;
        QString activeFilePath;
    };
    std::array<RecorderSlotEntry, NUM_RECORDERS> m_recorders{};
    bool m_isRecording = false;

    struct StreamSlotEntry {
        StreamConfig config;
        std::unique_ptr<LStream> streamer;
        bool active = false;
        qint64 startedAtMs = 0;
    };
    std::array<StreamSlotEntry, NUM_STREAMERS> m_streamers{};
    bool m_isStreaming = false;

    std::vector<ExternalOutputSlot> m_extOutputs;
    std::unique_ptr<LOutput> m_extProbe;
    int m_nextExtOutputNum = 1;
    bool m_isExtOutputActive = false;

    std::unique_ptr<LMultiview> m_multiview;
    MultiviewOrientation m_mvOrientation = MultiviewOrientation::TOP;
    int m_mvBaseCount = 0; // 0=Auto, 1=2 cells (4-View), 2=8 cells (10-View), 3=18 cells (20-View), 4=32 cells (34-View)
    bool m_mvSwapPvwPgm = false;
    QStringList m_mvSlotAssignments;
    bool m_multiviewWindowOpen = false;

    struct AppliedAudioMixState {
        bool valid = false;
        LObject *trackSource = nullptr;
        int trackGain = -1;
        int trackDelayMs = -1;
        bool effectivelyAudible = false;
        AudioActiveMode audioMode = AudioActiveMode::Apv;
        std::vector<std::pair<int, int>> effectiveRoutes;
        std::array<int, 16> chGains{};
        std::array<bool, 16> chMutes{};
    };
    std::map<QString, AppliedAudioMixState> m_appliedAudioStates;

    QString m_currentProjectPath;
};

#endif // BROADCASTENGINE_H
