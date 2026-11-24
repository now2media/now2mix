#ifndef ADDINPUTDIALOG_H
#define ADDINPUTDIALOG_H

#include <QDialog>
#include <memory>
#include <vector>
#include "ChannelStrip.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class AddInputDialog;
}
QT_END_NAMESPACE

class LLive;

class AddInputDialog : public QDialog {
    Q_OBJECT

public:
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

    void onPickSolidColor();
    void onAcceptClicked();

private:
    static int comboIndexToChannelCount(int idx, bool hasDisabledAtEnd = true);
    static int channelCountToComboIndex(int chCount, bool hasDisabledAtEnd = true, int maxItems = 6);
    LLive *ensureLiveProbe();

    Ui::AddInputDialog *ui;
    std::unique_ptr<LLive> m_liveProbe;
    std::vector<GfxTemplateEntry> m_gfxEntries;
    QString m_selectedGfxPath;
    QString m_solidColorHex = QStringLiteral("#1e293b");
    bool m_camPopulated = false;
    bool m_netPopulated = false;
    bool m_audPopulated = false;
    bool m_gfxPopulated = false;
};

#endif // ADDINPUTDIALOG_H
