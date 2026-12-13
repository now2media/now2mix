#ifndef OUTPUTSETTINGSDIALOG_H
#define OUTPUTSETTINGSDIALOG_H

#include <QDialog>
#include <QStringList>
#include <array>
#include <atomic>
#include <memory>
#include <vector>

QT_BEGIN_NAMESPACE
namespace Ui {
class OutputSettingsDialog;
}
QT_END_NAMESPACE

enum class ExternalOutputType;
class BroadcastEngine;
class QCheckBox;
class QComboBox;
class QEvent;
class QGroupBox;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTimer;

class OutputSettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit OutputSettingsDialog(BroadcastEngine *engine, int initialTab = 0, QWidget *parent = nullptr);
    ~OutputSettingsDialog() override;

    void setCurrentTab(int tabIndex);
    void selectStreamSubTab(int streamIndex);
    static QString streamPlatformShortName(const QString &platformId);

protected:
    void changeEvent(QEvent *event) override;

private slots:
    void onApplyMasterFormat();
    void onBrowseStinger();

    void onSelectedOutputBusChanged(int busIdx);
    void onOutputRoutingEdited();

    void onRecContainerChanged(int recIdx, const QString &container);
    void onSaveRecSettings();
    void onStartStopRecClicked();

    void onSaveStreamSettings();
    void onStartStopStreamClicked();

    void populateExtDevices();
    void populateExtDisplays();
    void onExtDeviceChanged(int devIdx);
    void onExtChannelChanged(int chIdx);
    void onAddExtOutputClicked();
    void onRemoveExtOutputClicked();
    void onExtOutputSelectionChanged(int row);
    void onExtSlotUiEdited();
    void onStartStopSingleExtClicked();
    void onStartStopExtClicked();

    void onStatsTick();

private:
    struct RecorderTabControls {
        QCheckBox *chkEnabled = nullptr;
        QComboBox *comboOutputBus = nullptr;
        QLineEdit *editFolder = nullptr;
        QPushButton *btnBrowseFolder = nullptr;
        QLineEdit *editPrefix = nullptr;
        QComboBox *comboContainer = nullptr;
        QComboBox *comboVideoCodec = nullptr;
        QComboBox *comboAudioCodec = nullptr;
        QComboBox *comboAudioChannels = nullptr;
        QSpinBox *spinVideoBitrate = nullptr;
        QSpinBox *spinAudioBitrate = nullptr;
        QSpinBox *spinSplitMinutes = nullptr;
    };

    struct StreamTabControls {
        QCheckBox *chkEnabled = nullptr;
        QLineEdit *editStreamName = nullptr;
        QComboBox *comboOutputBus = nullptr;
        QComboBox *comboPlatform = nullptr;
        QComboBox *comboRegion = nullptr;
        QLineEdit *editUrl = nullptr;
        QLineEdit *editKey = nullptr;
        QCheckBox *chkShowKey = nullptr;
        QComboBox *comboVideoCodec = nullptr;
        QComboBox *comboAudioChannels = nullptr;
        QSpinBox *spinVideoBitrate = nullptr;
        QSpinBox *spinAudioBitrate = nullptr;
        QSpinBox *spinSrtLatency = nullptr;
        QCheckBox *chkLocalCopy = nullptr;
        QLineEdit *editCopyPath = nullptr;
        QPushButton *btnBrowseCopy = nullptr;

        // Advanced Encoder Controls
        QGroupBox *groupAdvanced = nullptr;
        QComboBox *comboRateControl = nullptr;
        QComboBox *comboPreset = nullptr;
        QComboBox *comboProfile = nullptr;
        QComboBox *comboTune = nullptr;
        QSpinBox *spinKeyframeSec = nullptr;
        QLineEdit *editCustomParams = nullptr;
    };

    void syncUiToEngine();
    void initMasterFormatTab();
    void initRoutingTab();
    void initRecordingTab();
    void updateRecorderTabTitles();
    void initStreamingTab();
    void populateStreamRegions(int strIdx, const QString &preferredRegionId,
                               const QString &currentUrl, bool matchUrlIfNoRegion);
    void applyStreamRegionSelection(int strIdx, bool clearCustomIfWasPreset);
    void updateStreamTabTitles();
    void initExternalTab();
    void initMultiviewTab();
    void rebuildMultiviewCanvas();
    void openMultiviewSlotMenu(int slotIndex, QPushButton *anchorBtn);
    void populateExtScopeSources();
    void rebuildExtSourceCombo(ExternalOutputType type, int busIdx, const QString &directChId);
    void updateExtSourceExtraVisibility();
    void rebuildExtOutputList(int selectIndex = -1);
    void updateExtOutputListLabels();
    void loadExtSlotIntoUi(int index);
    void saveExtSlotFromUi(int index);
    void refreshActionButtons();

    Ui::OutputSettingsDialog *ui;
    BroadcastEngine *m_engine = nullptr;
    std::array<QCheckBox *, 8> m_ovChecks{};
    std::array<RecorderTabControls, 3> m_recControls{};
    std::array<StreamTabControls, 5> m_streamControls{};
    QTimer *m_statsTimer = nullptr;
    int m_selectedExtIndex = -1;
    bool m_loadingUi = false;
    bool m_loadingExtUi = false;

    struct ProbedExtHwChannel {
        QString name;
        QStringList formats;
    };
    struct ProbedExtHwDevice {
        int index = -1;
        QString name;
        std::vector<ProbedExtHwChannel> channels;
    };
    std::vector<ProbedExtHwDevice> m_extHwDevices;
    std::shared_ptr<std::atomic<uint64_t>> m_extHwScanToken =
        std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<bool>> m_alive =
        std::make_shared<std::atomic<bool>>(true);
    bool m_extHwScanning = false;
    bool m_revertingWindowState = false;
};

#endif // OUTPUTSETTINGSDIALOG_H
