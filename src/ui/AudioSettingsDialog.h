#ifndef AUDIOSETTINGSDIALOG_H
#define AUDIOSETTINGSDIALOG_H

#include <QDialog>
#include <vector>

QT_BEGIN_NAMESPACE
namespace Ui {
class AudioSettingsDialog;
}
QT_END_NAMESPACE

class BroadcastEngine;
class ChannelStrip;
class QCheckBox;
class QEvent;
class QProgressBar;
class QSlider;
class QTableWidgetItem;
class QTimer;

class AudioSettingsDialog : public QDialog {
    Q_OBJECT

public:
    AudioSettingsDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent = nullptr);
    ~AudioSettingsDialog() override;

    QString channelId() const { return m_channelId; }
    void syncFromStrip();

signals:
    void audioModified();

protected:
    void changeEvent(QEvent *event) override;

private slots:
    void onChannelCountChanged(int comboIdx);
    void onMatrixCellChanged(QTableWidgetItem *item);
    void onClearMatrix();
    void onDspEdited();
    void onMeterTick();

private:
    void loadFromStrip();
    void rebuildChannelMixerTable();
    void rebuildChannelMatrixTable();
    int destinationChannelCount() const;

    Ui::AudioSettingsDialog *ui;
    BroadcastEngine *m_engine = nullptr;
    ChannelStrip *m_strip = nullptr;
    QString m_channelId;
    std::vector<QProgressBar *> m_channelMeters;
    std::vector<QSlider *> m_channelSliders;
    std::vector<QCheckBox *> m_channelMutes;
    QTimer *m_meterTimer = nullptr;
    bool m_buildingMatrix = false;
    bool m_updatingFromUi = false;
    bool m_revertingWindowState = false;
};

#endif // AUDIOSETTINGSDIALOG_H
