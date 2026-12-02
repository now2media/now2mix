#ifndef AUDIOSTRIPWIDGET_H
#define AUDIOSTRIPWIDGET_H

#include <QFrame>

QT_BEGIN_NAMESPACE
namespace Ui {
class AudioStripWidget;
}
QT_END_NAMESPACE

class BroadcastEngine;
class ChannelStrip;
class SoundcraftFaderWell;

class AudioStripWidget : public QFrame {
    Q_OBJECT

public:
    AudioStripWidget(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent = nullptr);
    ~AudioStripWidget() override;

    QString channelId() const { return m_channelId; }
    ChannelStrip *strip() const { return m_strip; }
    void detachStrip() { m_strip = nullptr; }
    void syncFromStrip();
    void updateLevels();

signals:
    void audioSettingsRequested(const QString &channelId);
    void subMixerRequested(const QString &channelId);

private:
    void applyButtonAndTallyStyles();

    Ui::AudioStripWidget *ui;
    BroadcastEngine *m_engine = nullptr;
    ChannelStrip *m_strip = nullptr;
    QString m_channelId;
    SoundcraftFaderWell *m_faderWell = nullptr;
};

#endif // AUDIOSTRIPWIDGET_H
