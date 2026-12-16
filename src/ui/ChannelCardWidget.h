#ifndef CHANNELCARDWIDGET_H
#define CHANNELCARDWIDGET_H

#include <QColor>
#include <QFrame>
#include <QPoint>
#include <array>
#include <memory>

QT_BEGIN_NAMESPACE
namespace Ui {
class ChannelCardWidget;
}
QT_END_NAMESPACE

class BroadcastEngine;
class ChannelStrip;
class LObject;
class LPreview;
class QPushButton;

class ChannelCardWidget : public QFrame {
    Q_OBJECT

public:
    ChannelCardWidget(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent = nullptr);
    ~ChannelCardWidget() override;

    QString channelId() const { return m_channelId; }
    ChannelStrip *strip() const { return m_strip; }
    bool isDetached() const { return m_detached; }
    void setDisplayOrdinal(int ordinal1Based);
    void refreshState();
    void refreshOverlayButtons();
    void refreshTransportButtons();
    void refreshTelemetry();
    void rebindPreviewSource();
    void setPreviewAudioEnabled(bool enabled);
    void detachPreview();

signals:
    void settingsRequested(const QString &channelId);
    void playlistEditRequested(const QString &channelId);
    void gfxEditRequested(const QString &channelId);
    void cgEditRequested(const QString &channelId);
    void sceneLayersRequested(const QString &channelId);
    void audioSettingsRequested(const QString &channelId);
    void removeRequested(const QString &channelId);
    void autoTransitionRequested(const QString &channelId);
    void cardLayoutStateChanged();
    void reorderRequested(const QString &draggedChannelId,
                          const QString &targetChannelId,
                          bool insertAfter);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onOverlayToggleClicked(int overlayIndex);
    void onLoadGfxClicked();
    void onLoadCgClicked();

private:
    void initPreview();
    void selectIntoPreview();
    void installPreviewClickFilters(QWidget *root);
    void toggleCollapsed();
    void openCardContextMenu(const QPoint &globalPos);
    void startCardDrag();
    bool canAcceptCardReorder(const class QMimeData *mime) const;
    void updateDropIndicatorFromLocalX(int localX);
    void clearDropIndicator();
    void refreshAudioMuteButton();

    Ui::ChannelCardWidget *ui;
    BroadcastEngine *m_engine = nullptr;
    ChannelStrip *m_strip = nullptr;
    QString m_channelId;
    std::array<QPushButton *, 8> m_ovButtons{};
    std::unique_ptr<LPreview> m_preview;
    LObject *m_boundObject = nullptr;
    bool m_previewReady = false;
    bool m_detached = false;
    bool m_lastMediaPlaying = false;
    int m_displayOrdinal = 0;
    bool m_dragArmed = false;
    QPoint m_dragStartGlobalPos;
    int m_dropIndicatorSide = 0;
    int m_lastActiveAudioMode = -1;
    QColor m_cardBgColor{QStringLiteral("#151821")};
    QColor m_cardBorderColor{QStringLiteral("#2a2f3d")};
    bool m_cardCollapsedStyle = false;
};

#endif // CHANNELCARDWIDGET_H
