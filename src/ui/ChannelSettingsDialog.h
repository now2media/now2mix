#ifndef CHANNELSETTINGSDIALOG_H
#define CHANNELSETTINGSDIALOG_H

#include <QColor>
#include <QDialog>
#include <vector>
#include "ChannelStrip.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class ChannelSettingsDialog;
}
QT_END_NAMESPACE

class BroadcastEngine;
class QSlider;
class QSpinBox;

class ChannelSettingsDialog : public QDialog {
    Q_OBJECT

public:
    enum Section {
        SectionGeneral = 0,
        SectionGfxEditor = 1,
        SectionSceneLayers = 2,
        SectionColor = 3,
        SectionKeying = 4,
        SectionPlaylistEditor = 5
    };

    ChannelSettingsDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent = nullptr);
    ~ChannelSettingsDialog() override;

    void openSection(int sectionIndex);

signals:
    void channelModified();

private slots:
    void onApplyName();
    void onChangeSourceClicked();
    void onOpenAudioSettingsClicked();

    // GFX Editor
    void onLoadGfxFileClicked();
    void onGfxItemSelected(int row);
    void onBrowseGfxItemImage();
    void onUpdateGfxTextClicked();
    void onUpdateGfxImageClicked();

    // Scene layer mixer
    void onAddSubLayer();
    void onAddImageSubLayer();
    void onMoveSubLayerUp();
    void onMoveSubLayerDown();
    void onRemoveSubLayer();
    void onClearSubLayers();
    void onSubLayerSelectionChanged(int row);
    void onSubLayerEdited();

    // Color, LUT & keying
    void onApplyColorSliders();
    void onResetColor();
    void onLoadLut();
    void onClearLut();
    void onMatchColorOnce();
    void onApplyChromaKey();
    void onApplyLumaKey();

private:
    void bindSliderSpinPair(QSlider *slider, QSpinBox *spin, const std::function<void()> &onChange);
    void setSliderSpinValue(QSlider *slider, QSpinBox *spin, int value);
    void syncColorPipelineAndNotify(bool prevActive);
    void updateSectionVisibility();
    void loadFromStrip();
    void refreshGfxPanel();
    void refreshSubLayerList();
    QString nextSubLayerId() const;
    QString subLayerDisplayName(const SceneSubLayer &sl) const;
    double resolveNativeLayerAspect(const SceneSubLayer &sl) const;
    void applyWorkingLayers(int animateDurationMs);
    void applyQuickRect(float nx, float ny, float nw, float nh);
    void updateBorderColorButtons();
    void updateMatteColorButton();
    void updateKeyColorButton();
    void updateGfxImagePreview(const QString &imgPath);
    void refreshPlaylistEditor();

    Ui::ChannelSettingsDialog *ui;
    BroadcastEngine *m_engine = nullptr;
    ChannelStrip *m_strip = nullptr;

    std::vector<SceneSubLayer> m_workingLayers;
    double m_selectedLayerAspect = 16.0 / 9.0;
    bool m_loadingUi = false;
    bool m_updatingLayerControls = false;

    QColor m_chromaColor{0, 255, 0};
};

#endif // CHANNELSETTINGSDIALOG_H
