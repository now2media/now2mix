#ifndef SUBCHANNELMIXERDIALOG_H
#define SUBCHANNELMIXERDIALOG_H

#include <QDialog>
#include <vector>

QT_BEGIN_NAMESPACE
namespace Ui {
class SubChannelMixerDialog;
}
QT_END_NAMESPACE

class BroadcastEngine;
class ChannelStrip;
class QFrame;
class QLabel;
class QPushButton;
class QSpacerItem;
class QTimer;
class SoundcraftFaderWell;

class SubChannelMixerDialog : public QDialog {
    Q_OBJECT

public:
    SubChannelMixerDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent = nullptr);
    ~SubChannelMixerDialog() override;

    QString channelId() const { return m_channelId; }
    void syncControls();

signals:
    void openAudioDspRequested(const QString &channelId);
    void mixerModified();

private slots:
    void onMeterTick();

private:
    struct SubStripUi {
        QLabel *lblDb = nullptr;
        SoundcraftFaderWell *faderWell = nullptr;
        QPushButton *btnMainRoute = nullptr;
        std::vector<QPushButton *> outButtons;
    };

    void rebuildSubStrips();
    void refreshButtonStyles();

    Ui::SubChannelMixerDialog *ui;
    BroadcastEngine *m_engine = nullptr;
    ChannelStrip *m_strip = nullptr;
    QString m_channelId;

    int m_builtChCount = 0;
    int m_builtMasterCh = 0;
    std::vector<QFrame *> m_pairBoxes;
    std::vector<QPushButton *> m_pairLinkButtons;
    std::vector<SubStripUi> m_subStrips;
    QSpacerItem *m_trailingSpacer = nullptr;
    QTimer *m_meterTimer = nullptr;
    bool m_updatingFromUi = false;
};

#endif // SUBCHANNELMIXERDIALOG_H
