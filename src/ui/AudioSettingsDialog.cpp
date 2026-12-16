#include "AudioSettingsDialog.h"
#include "BroadcastEngine.h"
#include "ChannelStrip.h"
#include "LAudioMixer.h"
#include "ui_AudioSettingsDialog.h"

#include <QCheckBox>
#include <QEvent>
#include <QHeaderView>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <algorithm>
#include <cmath>

AudioSettingsDialog::AudioSettingsDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent)
    : QDialog(parent),
      ui(new Ui::AudioSettingsDialog),
      m_engine(engine),
      m_strip(strip),
      m_channelId(strip ? strip->id() : QString()),
      m_meterTimer(new QTimer(this)) {
    ui->setupUi(this);
    setWindowFlags((windowFlags() & ~(Qt::WindowMinimizeButtonHint |
                                      Qt::WindowMaximizeButtonHint |
                                      Qt::WindowFullscreenButtonHint |
                                      Qt::WindowContextHelpButtonHint)) |
                   Qt::CustomizeWindowHint |
                   Qt::WindowTitleHint |
                   Qt::WindowCloseButtonHint |
                   Qt::MSWindowsFixedSizeDialogHint);
    setSizeGripEnabled(false);
    setFixedSize(size().expandedTo(minimumSizeHint()));

    if (m_strip) {
        setWindowTitle(tr("Audio Matrix & Settings - %1").arg(m_strip->name()));
    }

    ui->tableChannelMixer->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    ui->tableChannelMixer->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    ui->tableChannelMixer->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    ui->tableChannelMixer->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    ui->tableChannelMixer->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);

    loadFromStrip();

    connect(ui->buttonBox, &QDialogButtonBox::rejected, this, &QDialog::accept);
    connect(ui->buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);

    connect(ui->comboChannelCount, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AudioSettingsDialog::onChannelCountChanged);

    connect(ui->sliderTrackGain, &QSlider::valueChanged, this, [this](int val) {
        ui->lblTrackGainVal->setText(QString("%1%").arg(val));
        if (m_engine && m_strip) {
            m_updatingFromUi = true;
            m_engine->setChannelGain(m_strip->id(), val);
            m_updatingFromUi = false;
            emit audioModified();
        }
    });
    connect(ui->spinTrackDelayMs, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int ms) {
        if (m_engine && m_strip) {
            m_updatingFromUi = true;
            m_engine->setChannelDelayMs(m_strip->id(), ms);
            m_updatingFromUi = false;
            emit audioModified();
        }
    });

    // Crosspoint Matrix
    connect(ui->tableChannelMatrix, &QTableWidget::itemChanged, this, &AudioSettingsDialog::onMatrixCellChanged);
    connect(ui->btnClearMatrix, &QPushButton::clicked, this, &AudioSettingsDialog::onClearMatrix);

    if (m_engine) {
        connect(m_engine, &BroadcastEngine::audioRoutingChanged, this, [this](const QString &cid) {
            if (!m_updatingFromUi && cid == m_channelId) {
                syncFromStrip();
            }
        });
        connect(m_engine, &BroadcastEngine::masterAudioChannelsChanged, this, [this](int) {
            if (!m_updatingFromUi) {
                syncFromStrip();
            }
        });
    }

    // DSP
    connect(ui->groupNoiseGate, &QGroupBox::toggled, this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinGateThresholdDb, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        if (val > ui->spinGateOpenThresholdDb->value()) {
            ui->spinGateOpenThresholdDb->blockSignals(true);
            ui->spinGateOpenThresholdDb->setValue(val);
            ui->spinGateOpenThresholdDb->blockSignals(false);
        }
        onDspEdited();
    });
    connect(ui->spinGateOpenThresholdDb, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        if (val < ui->spinGateThresholdDb->value()) {
            ui->spinGateThresholdDb->blockSignals(true);
            ui->spinGateThresholdDb->setValue(val);
            ui->spinGateThresholdDb->blockSignals(false);
        }
        onDspEdited();
    });
    connect(ui->spinGateHoldMs, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->groupNoiseReduction, &QGroupBox::toggled, this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinNrAmountDb, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinNrFloorDb, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->groupCompressor, &QGroupBox::toggled, this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinCompThresholdDb, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinCompRatio, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->groupEq, &QGroupBox::toggled, this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinHighPassHz, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinBassDb, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinMidDb, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);
    connect(ui->spinTrebleDb, QOverload<int>::of(&QSpinBox::valueChanged), this, &AudioSettingsDialog::onDspEdited);

    connect(m_meterTimer, &QTimer::timeout, this, &AudioSettingsDialog::onMeterTick);
    m_meterTimer->start(100);
}

AudioSettingsDialog::~AudioSettingsDialog() {
    if (m_meterTimer)
        m_meterTimer->stop();
    delete ui;
}

void AudioSettingsDialog::changeEvent(QEvent *event) {
    QDialog::changeEvent(event);
    if (!event || event->type() != QEvent::WindowStateChange || m_revertingWindowState)
        return;
    const Qt::WindowStates st = windowState();
    if (st & (Qt::WindowMaximized | Qt::WindowFullScreen)) {
        m_revertingWindowState = true;
        QTimer::singleShot(0, this, [this]() {
            setWindowState(windowState() & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
            m_revertingWindowState = false;
        });
    }
}

int AudioSettingsDialog::destinationChannelCount() const {
    return m_engine ? std::clamp(m_engine->masterAudioChannels(), 2, 16) : 2;
}

void AudioSettingsDialog::loadFromStrip() {
    if (!m_strip)
        return;

    int chIdx = 0;
    switch (m_strip->audioChannelCount()) {
        case 4: chIdx = 1; break;
        case 6: chIdx = 2; break;
        case 8: chIdx = 3; break;
        case 16: chIdx = 4; break;
        default: chIdx = 0; break;
    }
    ui->comboChannelCount->setCurrentIndex(chIdx);

    ui->sliderTrackGain->setValue(m_strip->userGain());
    ui->lblTrackGainVal->setText(QString("%1%").arg(m_strip->userGain()));
    ui->spinTrackDelayMs->setValue(m_strip->userDelayMs());

    const bool dspOk = m_strip->supportsAudioDsp();
    ui->groupNoiseGate->setEnabled(dspOk);
    ui->groupNoiseReduction->setEnabled(dspOk);
    ui->groupCompressor->setEnabled(dspOk);
    ui->groupEq->setEnabled(dspOk);
    if (!dspOk) {
        ui->lblDspNotice->setText(tr("Note: Noise/Gate/Compressor/EQ filters apply to Video, Audio File, and Camera/Live inputs."));
    }

    const AudioDspConfig &dsp = m_strip->audioDsp();
    ui->groupNoiseGate->setChecked(dsp.gateEnabled);
    ui->spinGateThresholdDb->setValue(dsp.gateThresholdDb);
    ui->spinGateOpenThresholdDb->setValue(std::max(dsp.gateThresholdDb, dsp.gateOpenThresholdDb));
    ui->spinGateHoldMs->setValue(dsp.gateHoldMs);
    ui->groupNoiseReduction->setChecked(dsp.nrEnabled);
    ui->spinNrAmountDb->setValue(dsp.nrAmountDb);
    ui->spinNrFloorDb->setValue(dsp.nrFloorDb);
    ui->groupCompressor->setChecked(dsp.compEnabled);
    ui->spinCompThresholdDb->setValue(dsp.compThresholdDb);
    ui->spinCompRatio->setValue(dsp.compRatio);
    ui->groupEq->setChecked(dsp.eqEnabled);
    ui->spinHighPassHz->setValue(dsp.highpassHz);
    ui->spinBassDb->setValue(dsp.bassDb);
    ui->spinMidDb->setValue(dsp.midDb);
    ui->spinTrebleDb->setValue(dsp.trebleDb);

    rebuildChannelMixerTable();
    rebuildChannelMatrixTable();
}

void AudioSettingsDialog::syncFromStrip() {
    if (!m_engine)
        return;
    m_strip = m_engine->findChannel(m_channelId);
    if (!m_strip) {
        close();
        return;
    }

    const int srcCount = std::clamp(m_strip->audioChannelCount(), 2, 16);
    const int dstCount = destinationChannelCount();

    int chIdx = 0;
    switch (srcCount) {
        case 4: chIdx = 1; break;
        case 6: chIdx = 2; break;
        case 8: chIdx = 3; break;
        case 16: chIdx = 4; break;
        default: chIdx = 0; break;
    }
    if (ui->comboChannelCount->currentIndex() != chIdx) {
        ui->comboChannelCount->blockSignals(true);
        ui->comboChannelCount->setCurrentIndex(chIdx);
        ui->comboChannelCount->blockSignals(false);
    }

    if (ui->sliderTrackGain->value() != m_strip->userGain()) {
        ui->sliderTrackGain->blockSignals(true);
        ui->sliderTrackGain->setValue(m_strip->userGain());
        ui->sliderTrackGain->blockSignals(false);
        ui->lblTrackGainVal->setText(QString("%1%").arg(m_strip->userGain()));
    }
    if (ui->spinTrackDelayMs->value() != m_strip->userDelayMs()) {
        ui->spinTrackDelayMs->blockSignals(true);
        ui->spinTrackDelayMs->setValue(m_strip->userDelayMs());
        ui->spinTrackDelayMs->blockSignals(false);
    }

    if (ui->tableChannelMixer->rowCount() != srcCount) {
        rebuildChannelMixerTable();
    } else {
        for (int c = 0; c < srcCount; ++c) {
            if ((c % 2) == 0 && c + 1 < srcCount) {
                if (auto *btnLink = qobject_cast<QPushButton *>(ui->tableChannelMixer->cellWidget(c, 1))) {
                    const bool linked = m_strip->isPairLinked(c / 2);
                    if (btnLink->isChecked() != linked) {
                        btnLink->blockSignals(true);
                        btnLink->setChecked(linked);
                        btnLink->blockSignals(false);
                    }
                    btnLink->setText(linked ? QString("LINK %1-%2").arg(c + 1).arg(c + 2)
                                            : QString("%1 | %2").arg(c + 1).arg(c + 2));
                }
            }
            if (c < static_cast<int>(m_channelSliders.size()) && m_channelSliders[c]) {
                const int g = m_strip->sourceChannelGain(c);
                if (m_channelSliders[c]->value() != g) {
                    m_channelSliders[c]->blockSignals(true);
                    m_channelSliders[c]->setValue(g);
                    m_channelSliders[c]->blockSignals(false);
                }
            }
            if (c < static_cast<int>(m_channelMutes.size()) && m_channelMutes[c]) {
                const bool m = m_strip->sourceChannelMuted(c);
                if (m_channelMutes[c]->isChecked() != m) {
                    m_channelMutes[c]->blockSignals(true);
                    m_channelMutes[c]->setChecked(m);
                    m_channelMutes[c]->blockSignals(false);
                }
            }
        }
    }

    if (ui->tableChannelMatrix->rowCount() != dstCount ||
        ui->tableChannelMatrix->columnCount() != srcCount) {
        rebuildChannelMatrixTable();
    } else {
        m_buildingMatrix = true;
        for (int r = 0; r < dstCount; ++r) {
            for (int c = 0; c < srcCount; ++c) {
                if (QTableWidgetItem *it = ui->tableChannelMatrix->item(r, c)) {
                    const Qt::CheckState want =
                        m_strip->hasEffectiveAudioRoute(c, r, dstCount) ? Qt::Checked : Qt::Unchecked;
                    if (it->checkState() != want)
                        it->setCheckState(want);
                }
            }
        }
        m_buildingMatrix = false;
    }
}

void AudioSettingsDialog::onChannelCountChanged(int comboIdx) {
    if (!m_strip || !m_engine)
        return;
    static const int kCounts[] = {2, 4, 6, 8, 16};
    const int count = kCounts[std::clamp(comboIdx, 0, 4)];
    if (count == m_strip->audioChannelCount())
        return;
    m_updatingFromUi = true;
    m_engine->setSourceAudioChannelCount(m_strip->id(), count);
    m_updatingFromUi = false;
    rebuildChannelMixerTable();
    rebuildChannelMatrixTable();
    emit audioModified();
}

void AudioSettingsDialog::rebuildChannelMixerTable() {
    m_channelMeters.clear();
    m_channelSliders.clear();
    m_channelMutes.clear();
    ui->tableChannelMixer->setRowCount(0);
    if (!m_strip)
        return;

    const int n = std::clamp(m_strip->audioChannelCount(), 2, 16);
    ui->tableChannelMixer->setRowCount(n);
    m_channelMeters.resize(static_cast<size_t>(n), nullptr);
    m_channelSliders.resize(static_cast<size_t>(n), nullptr);
    m_channelMutes.resize(static_cast<size_t>(n), nullptr);

    for (int c = 0; c < n; ++c) {
        ui->tableChannelMixer->setItem(c, 0, new QTableWidgetItem(QString("In Ch %1").arg(c + 1)));

        if ((c % 2) == 0 && c + 1 < n) {
            const int pairIdx = c / 2;
            auto *btnLink = new QPushButton(m_strip->isPairLinked(pairIdx)
                                                ? QString("LINK %1-%2").arg(c + 1).arg(c + 2)
                                                : QString("%1 | %2").arg(c + 1).arg(c + 2));
            btnLink->setCheckable(true);
            btnLink->setChecked(m_strip->isPairLinked(pairIdx));
            connect(btnLink, &QPushButton::toggled, this, [this, pairIdx, c, btnLink](bool linked) {
                btnLink->setText(linked ? QString("LINK %1-%2").arg(c + 1).arg(c + 2)
                                        : QString("%1 | %2").arg(c + 1).arg(c + 2));
                if (m_engine && m_strip) {
                    m_updatingFromUi = true;
                    m_engine->setSourcePairLinked(m_strip->id(), pairIdx, linked);
                    m_updatingFromUi = false;
                    syncFromStrip();
                    emit audioModified();
                }
            });
            ui->tableChannelMixer->setCellWidget(c, 1, btnLink);
        } else {
            ui->tableChannelMixer->setItem(c, 1, new QTableWidgetItem(QString()));
        }

        auto *bar = new QProgressBar();
        bar->setRange(0, 100);
        bar->setValue(0);
        bar->setTextVisible(false);
        bar->setStyleSheet(
            "QProgressBar { background-color: #09090b; border: 1px solid #27272a; }"
            "QProgressBar::chunk { background-color: #22c55e; }");
        ui->tableChannelMixer->setCellWidget(c, 2, bar);
        m_channelMeters[static_cast<size_t>(c)] = bar;

        auto *slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, 100);
        slider->setValue(m_strip->sourceChannelGain(c));
        m_channelSliders[static_cast<size_t>(c)] = slider;
        connect(slider, &QSlider::valueChanged, this, [this, c](int g) {
            if (!m_strip || !m_engine)
                return;
            m_updatingFromUi = true;
            m_engine->setSourceChannelGain(m_strip->id(), c, g);
            m_updatingFromUi = false;
            if (m_strip->isPairLinked(c / 2)) {
                const int partner = c ^ 1;
                if (partner >= 0 && partner < static_cast<int>(m_channelSliders.size()) && m_channelSliders[partner]) {
                    m_channelSliders[partner]->blockSignals(true);
                    m_channelSliders[partner]->setValue(g);
                    m_channelSliders[partner]->blockSignals(false);
                }
            }
            emit audioModified();
        });
        ui->tableChannelMixer->setCellWidget(c, 3, slider);

        auto *chk = new QCheckBox(tr("Mute"));
        chk->setChecked(m_strip->sourceChannelMuted(c));
        m_channelMutes[static_cast<size_t>(c)] = chk;
        connect(chk, &QCheckBox::toggled, this, [this, c](bool m) {
            if (!m_strip || !m_engine)
                return;
            m_updatingFromUi = true;
            m_engine->setSourceChannelMute(m_strip->id(), c, m);
            m_updatingFromUi = false;
            if (m_strip->isPairLinked(c / 2)) {
                const int partner = c ^ 1;
                if (partner >= 0 && partner < static_cast<int>(m_channelMutes.size()) && m_channelMutes[partner]) {
                    m_channelMutes[partner]->blockSignals(true);
                    m_channelMutes[partner]->setChecked(m);
                    m_channelMutes[partner]->blockSignals(false);
                }
            }
            emit audioModified();
        });
        ui->tableChannelMixer->setCellWidget(c, 4, chk);
    }
}

void AudioSettingsDialog::rebuildChannelMatrixTable() {
    if (!m_strip)
        return;

    m_buildingMatrix = true;
    const int srcCount = std::clamp(m_strip->audioChannelCount(), 2, 16);
    const int dstCount = destinationChannelCount();

    ui->tableChannelMatrix->clear();
    ui->tableChannelMatrix->setRowCount(dstCount);
    ui->tableChannelMatrix->setColumnCount(srcCount);

    QStringList colHeaders, rowHeaders;
    for (int s = 0; s < srcCount; ++s)
        colHeaders << QString("In %1").arg(s + 1);
    for (int d = 0; d < dstCount; ++d) {
        if (d == 0)
            rowHeaders << QStringLiteral("Main Out 1 (L)");
        else if (d == 1)
            rowHeaders << QStringLiteral("Main Out 2 (R)");
        else
            rowHeaders << QString("Main Out %1").arg(d + 1);
    }
    ui->tableChannelMatrix->setHorizontalHeaderLabels(colHeaders);
    ui->tableChannelMatrix->setVerticalHeaderLabels(rowHeaders);
    ui->tableChannelMatrix->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);

    for (int r = 0; r < dstCount; ++r) {
        for (int c = 0; c < srcCount; ++c) {
            auto *it = new QTableWidgetItem();
            it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            it->setCheckState(m_strip->hasEffectiveAudioRoute(c, r, dstCount) ? Qt::Checked : Qt::Unchecked);
            ui->tableChannelMatrix->setItem(r, c, it);
        }
    }
    m_buildingMatrix = false;
}

void AudioSettingsDialog::onMatrixCellChanged(QTableWidgetItem *item) {
    if (m_buildingMatrix || !item || !m_strip || !m_engine)
        return;
    const int dstCh = item->row();
    const int srcCh = item->column();
    const bool checked = (item->checkState() == Qt::Checked);

    m_updatingFromUi = true;
    if (m_strip->channelMainSend(srcCh)) {
        const QTableWidgetItem *it0 = ui->tableChannelMatrix->item(0, srcCh);
        const QTableWidgetItem *it1 = (ui->tableChannelMatrix->rowCount() > 1)
                                          ? ui->tableChannelMatrix->item(1, srcCh)
                                          : nullptr;
        const bool want0 = it0 && (it0->checkState() == Qt::Checked);
        const bool want1 = it1 && (it1->checkState() == Qt::Checked);
        m_strip->setChannelMainSend(srcCh, false);
        m_strip->setAudioRoute(srcCh, 0, want0);
        if (it1)
            m_strip->setAudioRoute(srcCh, 1, want1);
        if (dstCh != 0 && dstCh != 1)
            m_strip->setAudioRoute(srcCh, dstCh, checked);
        m_engine->syncChannelAudioState(m_strip);
    } else {
        m_engine->setSourceAudioRoute(m_strip->id(), srcCh, dstCh, checked);
    }
    m_updatingFromUi = false;
    emit audioModified();
}

void AudioSettingsDialog::onClearMatrix() {
    if (!m_strip || !m_engine)
        return;
    m_updatingFromUi = true;
    m_strip->clearAudioRoutes();
    m_engine->syncChannelAudioState(m_strip);
    m_updatingFromUi = false;
    syncFromStrip();
    emit audioModified();
}

void AudioSettingsDialog::onDspEdited() {
    if (!m_strip)
        return;
    AudioDspConfig dsp;
    dsp.nrEnabled = ui->groupNoiseReduction->isChecked();
    dsp.nrAmountDb = ui->spinNrAmountDb->value();
    dsp.nrFloorDb = ui->spinNrFloorDb->value();
    dsp.gateEnabled = ui->groupNoiseGate->isChecked();
    dsp.gateThresholdDb = ui->spinGateThresholdDb->value();
    dsp.gateOpenThresholdDb = ui->spinGateOpenThresholdDb->value();
    dsp.gateHoldMs = ui->spinGateHoldMs->value();
    dsp.compEnabled = ui->groupCompressor->isChecked();
    dsp.compThresholdDb = ui->spinCompThresholdDb->value();
    dsp.compRatio = ui->spinCompRatio->value();
    dsp.eqEnabled = ui->groupEq->isChecked();
    dsp.highpassHz = ui->spinHighPassHz->value();
    dsp.bassDb = ui->spinBassDb->value();
    dsp.midDb = ui->spinMidDb->value();
    dsp.trebleDb = ui->spinTrebleDb->value();
    m_strip->setAudioDsp(dsp);
}

void AudioSettingsDialog::onMeterTick() {
    if (!m_engine || m_channelMeters.empty())
        return;
    m_strip = m_engine->findChannel(m_channelId);
    if (!m_strip)
        return;
    LAudioMixer *mixer = m_engine->mainAudioMixer();
    if (!mixer)
        return;

    const std::string sid = m_strip->id().toStdString();
    const bool stripAudible = m_engine->isChannelAudibleOnMain(m_strip);
    const int masterCh = destinationChannelCount();

    for (size_t c = 0; c < m_channelMeters.size(); ++c) {
        QProgressBar *bar = m_channelMeters[c];
        if (!bar)
            continue;
        const int ch = static_cast<int>(c);
        const bool isLiveGreen = stripAudible &&
                                 !m_strip->sourceChannelMuted(ch) &&
                                 m_strip->hasAnyRouteForSource(ch, masterCh);
        const QString wantColor = isLiveGreen ? QStringLiteral("#22c55e") : QStringLiteral("#71717a");
        if (bar->property("chunkColor").toString() != wantColor) {
            bar->setProperty("chunkColor", wantColor);
            bar->setStyleSheet(QString("QProgressBar { background-color: #09090b; border: 1px solid #27272a; } QProgressBar::chunk { background-color: %1; }").arg(wantColor));
        }

        const float faderScale = static_cast<float>(m_strip->sourceChannelGain(ch)) / 100.0f;
        const float lv = std::clamp(mixer->getChannelLevel(sid, ch) * faderScale, 0.0f, 1.0f);
        int pct = 0;
        if (lv > 0.0001f) {
            const float db = 20.0f * std::log10(lv);
            pct = std::clamp(static_cast<int>(((db + 60.0f) / 60.0f) * 100.0f), 0, 100);
        }
        bar->setValue(pct);
    }
}
