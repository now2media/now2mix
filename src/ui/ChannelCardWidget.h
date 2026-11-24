#ifndef CHANNELCARDWIDGET_H
#define CHANNELCARDWIDGET_H

#include <QFrame>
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
    void sceneLayersRequested(const QString &channelId);
    void audioSettingsRequested(const QString &channelId);
    void removeRequested(const QString &channelId);
    void autoTransitionRequested(const QString &channelId);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onOverlayToggleClicked(int overlayIndex);
    void onLoadGfxClicked();

private:
    void initPreview();
    void selectIntoPreview();
    void installPreviewClickFilters(QWidget *root);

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
};

#endif // CHANNELCARDWIDGET_H
