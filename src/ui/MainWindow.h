#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <array>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
}
QT_END_NAMESPACE

class AudioSettingsDialog;
class AudioStripWidget;
class BroadcastEngine;
enum class InputType;
class ChannelCardWidget;
class LObject;
class LPreview;
class MultiviewScopesDialog;
class ProcessResourceMonitor;
class SoundcraftFaderWell;
class SubChannelMixerDialog;
class QPushButton;
class QSpacerItem;
class QTimer;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    bool openFile(const QString &filePath);

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onNewProject();
    void onOpenProject();
    void onSaveProject();
    void onSaveProjectAs();

    void onAddInputClicked();
    void onOpenChannelSettings(const QString &channelId);
    void onOpenPlaylistEditor(const QString &channelId);
    void onOpenGfxEditor(const QString &channelId);
    void onOpenCgEditor(const QString &channelId);
    void onOpenSceneLayers(const QString &channelId);
    void onOpenAudioSettings(const QString &channelId);
    void onOpenSubChannelMixer(const QString &channelId);
    void onRemoveChannel(const QString &channelId);
    void onCardAutoTransition(const QString &channelId);

    void onOpenOutputSettingsTab(int tabIndex, int streamSubTab = -1);
    void onOpenMultiviewScopes();

    void onCutClicked();
    void onAutoClicked();
    void onTBarMoved(int value);
    void onTransitionTypeChanged(int index);

    void onOverlayButtonClicked(int overlayIndex);
    void onRecToggleClicked(bool checked);
    void onStreamToggleClicked(bool checked);
    void onExtOutToggleClicked(bool checked);
    void onRecDropdownClicked();
    void onStreamDropdownClicked();
    void onExtOutDropdownClicked();
    void onStreamHealthDropdownClicked();
    void onRecStatusDropdownClicked();
    void onExtOutStatusDropdownClicked();
    void onPgmOutputBusChanged(int index);

    void onMasterMuteToggled(bool checked);

    void onShowAboutDialog();
    void onTelemetryTick();

private:
    void bindSignals();
    void initializePreviews();
    void detachAllChannelViews();
    void switchWorkspaceTab(int index);
    void rebuildChannelViews();
    void relayoutChannelGrid();
    void rebuildSequenceBar();
    void rebuildMinimizedTray();
    void onSequenceTabContextMenu(const QString &seqId, const QPoint &globalPos);
    void promptRenameSequence(const QString &seqId);
    bool isChannelVisibleInActiveSequence(const QString &channelId) const;
    void refreshTallyAndLabels();
    void refreshOutputToggleButtons();
    void updateStreamHealthIndicator();
    void updateRecordStatusIndicator();
    void updateExtOutStatusIndicator();
    void balanceBottomBarWings();
    void scheduleAutoSave();
    void flushAutoSave(bool onlyIfDirty = true);
    void shutdownAutoSaveWorker();
    void ensureAutoSaveWorker();
    void restoreAutoSavedSession();
    void syncTransitionControlsFromEngine();
    void openAddInputForCategory(InputType type);
    static QString autoSaveSessionPath();
    void syncMasterBusControls();
    void updateWindowTitle();
    void updateOverlayButtonStyle(int overlayIndex);
    void updateMonitorAspectRatio(bool updateSplitterBounds);
    void syncPreviewMonitorSource();

    Ui::MainWindow *ui;
    std::unique_ptr<BroadcastEngine> m_engine;
    std::unique_ptr<LPreview> m_pstPreview;
    LObject *m_boundPstObject = nullptr;
    std::unique_ptr<LPreview> m_pgmPreview;
    std::unique_ptr<MultiviewScopesDialog> m_multiviewDialog;
    std::unique_ptr<AudioSettingsDialog> m_audioSettingsDialog;
    std::unique_ptr<SubChannelMixerDialog> m_subMixerDialog;

    std::array<QPushButton *, 8> m_dskButtons{};
    std::vector<ChannelCardWidget *> m_channelCards;
    std::vector<QWidget *> m_gridRowWidgets;
    QSpacerItem *m_channelsTrailingSpacer = nullptr;
    std::vector<QPushButton *> m_sequenceButtons;
    std::vector<QPushButton *> m_minimizedButtons;
    std::vector<AudioStripWidget *> m_audioStrips;
    QSpacerItem *m_audioTrailingSpacer = nullptr;
    SoundcraftFaderWell *m_masterFaderWell = nullptr;
    int m_lastGridCols = 0;
    QString m_lastGridSignature;

    QTimer *m_telemetryTimer = nullptr;
    std::unique_ptr<ProcessResourceMonitor> m_resourceMonitor;
    int m_resourceTick = 0;
    QString m_lastResourceText;
    QString m_lastStatusMessage;
    bool m_previewsInitialized = false;
    bool m_initialLayoutApplied = false;
    bool m_tbarReversed = false;
    bool m_streamHealthUnhealthy = false;
    int m_streamHealthTick = 0;
    int m_monitoredPgmBus = 0;
    QTimer *m_autoSaveTimer = nullptr;
    QByteArray m_lastAutoSavedJson;
    bool m_restoringSession = false;
    bool m_isClosing = false;
    int m_autoSaveCheckTick = 0;

    std::mutex m_fileWriteMtx;
    std::mutex m_autoSaveMtx;
    std::condition_variable m_autoSaveCv;
    std::thread m_autoSaveThread;
    bool m_autoSaveStopping = false;
    bool m_autoSavePending = false;
    QString m_pendingAutoSaveSessionPath;
    QString m_pendingAutoSaveProjectPath;
    QByteArray m_pendingAutoSaveBytes;
};

#endif // MAINWINDOW_H
