#ifndef ADDINPUTDIALOG_H
#define ADDINPUTDIALOG_H

#include <QDialog>
#include <QStringList>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include "ChannelStrip.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class AddInputDialog;
}
QT_END_NAMESPACE

class AddInputDialog : public QDialog {
    Q_OBJECT

public:
    struct ProbedChannelInfo {
        QString name;
        QStringList formats;
    };
    struct ProbedDeviceInfo {
        int realDevIdx = 0;
        bool isSystemAudio = false;
        QString name;
        std::vector<ProbedChannelInfo> channels;
    };
    explicit AddInputDialog(QWidget *parent = nullptr);
    ~AddInputDialog() override;

    void selectCategory(InputType type);
    void setInitialSpec(const InputCreationSpec &spec);
    InputCreationSpec spec() const;

private slots:
    void onCategoryChanged(int row);

    void onBrowseVideo();
    void onAddListFiles();
    void onRemoveListFile();
    void onMoveUpList();
    void onMoveDownList();
    void onShuffleList();

    void populateCameraDevices();
    void onCamDeviceChanged(int comboIdx);
    void onCamChannelChanged(int chIdx);

    void populateNetworkSources();
    void onNetModeChanged(int modeIdx);

    void onStreamProtoChanged(int protoIdx);

    void onBrowseImage();
    void updateImagePreview(const QString &path);

    void populateAudioDevices();
    void onAudDevChanged(int comboIdx);
    void onBrowseAudioFile();

    void populateGfxTemplates();
    void onGfxTemplateSelected(int row);
    void onBrowseGfxFile();

    void populateCgPackages();
    void onCgPackageSelected(int row);
    void onBrowseCgPackage();

    void onPickSolidColor();
    void onAcceptClicked();

private:
    static int comboIndexToChannelCount(int idx, bool hasDisabledAtEnd = true);
    static int channelCountToComboIndex(int chCount, bool hasDisabledAtEnd = true, int maxItems = 6);

    Ui::AddInputDialog *ui;
    std::vector<ProbedDeviceInfo> m_camDevices;
    std::vector<ProbedDeviceInfo> m_audDevices;
    std::vector<GfxTemplateEntry> m_gfxEntries;
    std::vector<CgTemplateEntry> m_cgEntries;
    InputCreationSpec m_pendingInitialSpec;
    bool m_hasPendingInitialSpec = false;
    uint64_t m_camScanToken = 0;
    uint64_t m_netScanToken = 0;
    uint64_t m_audScanToken = 0;
    uint64_t m_gfxScanToken = 0;
    uint64_t m_cgScanToken = 0;
    uint64_t m_mediaProbeToken = 0;
    uint64_t m_imgPreviewToken = 0;
    QString m_selectedGfxPath;
    QString m_selectedCgPath;
    QString m_solidColorHex = QStringLiteral("#1e293b");
    bool m_camPopulated = false;
    bool m_netPopulated = false;
    bool m_audPopulated = false;
    bool m_gfxPopulated = false;
    bool m_cgPopulated = false;
    std::shared_ptr<std::atomic<bool>> m_alive =
        std::make_shared<std::atomic<bool>>(true);
};

#endif // ADDINPUTDIALOG_H
