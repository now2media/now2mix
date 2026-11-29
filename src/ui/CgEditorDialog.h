#ifndef CGEDITORDIALOG_H
#define CGEDITORDIALOG_H

#include <QDialog>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <cstdint>
#include <memory>
#include <vector>
#include "CgPackage.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class CgEditorDialog;
}
QT_END_NAMESPACE

class BroadcastEngine;
class ChannelStrip;
class LCharacter;
class LFrame;
class QPushButton;
class QTimer;

class CgEditorDialog : public QDialog {
    Q_OBJECT

public:
    CgEditorDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent = nullptr);
    ~CgEditorDialog() override;

signals:
    void cgModified();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    void onApplyStarterPreset();
    void onAddBoxClicked();
    void onAddTextClicked();
    void onAddImageClicked();
    void onAddCrawlClicked();
    void onAddDateTimeClicked();
    void onAddTimerClicked();

    void onMoveItemUp();
    void onMoveItemDown();
    void onDuplicateItem();
    void onRemoveItem();
    void onSelectedRowChanged(int row);

    void onInspectorEdited();
    void onPickImageAsset();
    void onTestInClicked();
    void onTestOutClicked();
    void onLoadPackageClicked();
    void onSavePackageClicked();
    void onApplyToChannelClicked();

private:
    void syncUiFromWorkingData(int selectRow = -1);
    void populateInspectorForRow(int row);
    void updateColorSwatchButton(QPushButton *btn, const QString &hex);
    QString typeBadgeForItem(CgItemType t) const;
    QString itemListLabel(int idx, const CgLayerItem &it) const;

    void rebuildPreviewEngine(bool parkAtInStop = true);
    void scheduleChannelLiveSync();
    void pushWorkingDataToChannel();
    void pollPreviewFrame();
    void updatePackageStatusLabel();
    void updateTimerControlButtons();

    QRectF canvasStageRect() const;
    QRectF itemToWidgetRect(const CgLayerItem &it, const QRectF &stageRect) const;
    int hitTestHandle(const QRectF &itemRect, const QPointF &pt) const;
    int hitTestItem(const QPointF &pt, const QRectF &stageRect) const;
    void updateCanvasCursor(const QPointF &pt);
    void paintCanvas(QWidget *viewport);
    QImage buildPackageThumbnailImage() const;

    Ui::CgEditorDialog *ui;
    BroadcastEngine *m_engine = nullptr;
    ChannelStrip *m_strip = nullptr;

    CgProjectData m_working;
    bool m_updatingUi = false;
    bool m_previewAnimating = false;

    std::unique_ptr<LCharacter> m_previewCg;
    std::unique_ptr<LFrame> m_frameReader;
    QTimer *m_framePollTimer = nullptr;
    QTimer *m_previewRebuildTimer = nullptr;
    QTimer *m_liveSyncTimer = nullptr;
    std::vector<uint8_t> m_pixelBuffer;
    QImage m_frameImage;
    QMap<QString, QString> m_lastPreviewDynText;

    int m_dragMode = 0; // 0=None, 1=Move, 2..9=Resize handles
    int m_hoverHandle = -1;
    int m_hoverItem = -1;
    QPointF m_dragStartMouse;
    CgLayerItem m_dragStartItem;
    double m_dragStartAspect = 1.0;
    bool m_snapX = false;
    bool m_snapY = false;
    float m_snapCanvasX = 0.0f;
    float m_snapCanvasY = 0.0f;
};

#endif // CGEDITORDIALOG_H
