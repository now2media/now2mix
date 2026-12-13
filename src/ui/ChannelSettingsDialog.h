#ifndef CHANNELSETTINGSDIALOG_H
#define CHANNELSETTINGSDIALOG_H

#include <QColor>
#include <QDialog>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <cstdint>
#include <memory>
#include <vector>
#include "ChannelStrip.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class ChannelSettingsDialog;
}
QT_END_NAMESPACE

class BroadcastEngine;
class LFrame;
class LObject;
class QSlider;
class QSpinBox;
class QTimer;
class QWidget;

class ChannelSettingsDialog : public QDialog {
    Q_OBJECT

public:
    enum Section {
        SectionGeneral = 0,
        SectionGfxEditor = 1,
        SectionSceneLayers = 2,
        SectionColor = 3,
        SectionKeying = 4,
        SectionPlaylistEditor = 5,
        SectionPosition = 6
    };

    ChannelSettingsDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent = nullptr);
    ~ChannelSettingsDialog() override;

    void openSection(int sectionIndex);

signals:
    void channelModified();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;

private slots:
    void onApplyName();
    void onChangeSourceClicked();
    void onOpenAudioSettingsClicked();

    // GFX Editor
    void onLoadGfxFileClicked();
    void onEditGfxInDesignerClicked();
    void onGfxItemSelected(int row);
    void onBrowseGfxItemImage();
    void onUpdateGfxTextClicked();
    void onUpdateGfxImageClicked();

    // Scene layer mixer
    void onAddSubLayer();
    void onAddImageSubLayer();
    void onLayerSourceComboChanged(int index);
    void onAssignLayerImageClicked();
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

    // Input Position / PiP
    void onOverlayTransformEdited();
    void applyOverlayPreset(float nx, float ny, float nw, float nh);
    void onPickOverlayBorderColor();

private:
    void bindSliderSpinPair(QSlider *slider, QSpinBox *spin, const std::function<void()> &onChange);
    void setSliderSpinValue(QSlider *slider, QSpinBox *spin, int value);
    void syncColorPipelineAndNotify(bool prevActive);
    void updateSectionVisibility();
    void loadFromStrip();
    void refreshGfxPanel();
    void refreshSubLayerList();
    void populateLayerSourceCombo(int row);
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
    void initSceneCanvasPreview();
    void detachSceneCanvasPreview();
    void pollSceneCanvasFrame();
    QRectF sceneStageRect() const;
    QRectF layerToWidgetRect(const SceneSubLayer &sl, const QRectF &stageRect, int mw, int mh) const;
    void requestSceneCanvasRepaint();
    void setSceneViewportCursor(Qt::CursorShape shape);
    void paintSceneCanvas(QWidget *viewport);
    int hitTestSceneHandle(const QRectF &layerRect, const QPointF &pt) const;
    int hitTestSceneLayer(const QPointF &pt, const QRectF &stageRect, int mw, int mh) const;
    void updateSceneOverlayCursor(const QPointF &pt);
    void syncControlsAndListForLayer(int row);
    QRectF ovStageRect() const;
    QRectF ovTransformToWidgetRect(const OverlayTransform &ot, const QRectF &stageRect) const;
    void paintOverlayPreviewCanvas(QWidget *viewport);
    int hitTestOvCorner(const QRectF &r, const QPointF &pt) const;

    Ui::ChannelSettingsDialog *ui;
    BroadcastEngine *m_engine = nullptr;
    ChannelStrip *m_strip = nullptr;

    std::vector<SceneSubLayer> m_workingLayers;
    double m_selectedLayerAspect = 16.0 / 9.0;
    bool m_loadingUi = false;
    bool m_updatingLayerControls = false;

    std::unique_ptr<LFrame> m_sceneFrameReader;
    LObject *m_boundSceneObject = nullptr;
    QTimer *m_sceneFrameTimer = nullptr;
    std::vector<uint8_t> m_scenePixelBuffer;
    QImage m_sceneFrameImage;
    int m_canvasDragMode = 0; // 0=None, 1=Move, 2..9=Resize handles (TL,T,TR,R,BR,B,BL,L)
    int m_canvasHoverHandle = -1;
    int m_canvasHoverLayer = -1;
    QPointF m_canvasDragStartMouse;
    SceneSubLayer m_canvasDragStartLayer;
    double m_canvasDragAspect = 16.0 / 9.0;
    bool m_snapActiveX = false;
    bool m_snapActiveY = false;
    float m_snapCanvasX = 0.0f;
    float m_snapCanvasY = 0.0f;

    QColor m_chromaColor{0, 255, 0};
    QString m_overlayBorderColor = QStringLiteral("#ffffff");
    bool m_revertingWindowState = false;

    std::vector<uint8_t> m_ovPixelBuffer;
    QImage m_ovFrameImage;
    bool m_ovFrameFlipped = false;
    int m_ovDragMode = 0; // 0=None, 1=Move, 2=TL, 3=TR, 4=BR, 5=BL
    QPointF m_ovDragStartMouse;
    OverlayTransform m_ovDragStartTransform;
};

#endif // CHANNELSETTINGSDIALOG_H
