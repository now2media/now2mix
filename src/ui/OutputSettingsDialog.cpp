#include "OutputSettingsDialog.h"
#include "BroadcastEngine.h"
#include "DisplayOutputWindow.h"
#include "LOutput.h"
#include "LRecorder.h"
#include "LStream.h"
#include "ui_OutputSettingsDialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QPointer>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QScreen>
#include <QTabBar>
#include <QTimer>
#include <thread>

namespace {
// state: 0=off, 1=ready, 2=rec, 3=stream, 4=output
static QIcon makeSlotLedIcon(int state) {
    const int idx = std::clamp(state, 0, 4);
    const QString cacheKey = QStringLiteral("now2mix_slot_led_%1").arg(idx);
    QPixmap pm;
    if (!QPixmapCache::find(cacheKey, &pm)) {
        pm = QPixmap(14, 14);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);

        if (idx == 0) {
            p.setPen(QPen(QColor(0x47, 0x50, 0x66), 1.2));
            p.setBrush(QColor(0x1e, 0x22, 0x2e));
            p.drawEllipse(QRectF(3.0, 3.0, 8.0, 8.0));
        } else {
            QColor halo, core, spec;
            if (idx == 1) {
                halo = QColor(34, 197, 94, 70);
                core = QColor(0x22, 0xc5, 0x5e);
                spec = QColor(0xbb, 0xf7, 0xd0);
            } else if (idx == 2) {
                halo = QColor(239, 68, 68, 95);
                core = QColor(0xef, 0x44, 0x44);
                spec = QColor(0xfe, 0xca, 0xca);
            } else if (idx == 3) {
                halo = QColor(56, 189, 248, 95);
                core = QColor(0x0e, 0xa5, 0xe9);
                spec = QColor(0xba, 0xe6, 0xfd);
            } else {
                halo = QColor(74, 222, 128, 110);
                core = QColor(0x4a, 0xde, 0x80);
                spec = QColor(0xdc, 0xfc, 0xe7);
            }

            p.setPen(Qt::NoPen);
            p.setBrush(halo);
            p.drawEllipse(QRectF(0.5, 0.5, 13.0, 13.0));

            QRadialGradient grad(QPointF(5.6, 5.2), 4.6);
            grad.setColorAt(0.0, spec);
            grad.setColorAt(0.45, core);
            grad.setColorAt(1.0, core.darker(145));
            p.setBrush(grad);
            p.setPen(QPen(core.lighter(120), 0.7));
            p.drawEllipse(QRectF(2.5, 2.5, 9.0, 9.0));
        }
        p.end();
        QPixmapCache::insert(cacheKey, pm);
    }

    QIcon icon;
    icon.addPixmap(pm, QIcon::Normal, QIcon::Off);
    icon.addPixmap(pm, QIcon::Normal, QIcon::On);
    icon.addPixmap(pm, QIcon::Selected, QIcon::Off);
    icon.addPixmap(pm, QIcon::Selected, QIcon::On);
    icon.addPixmap(pm, QIcon::Active, QIcon::Off);
    icon.addPixmap(pm, QIcon::Active, QIcon::On);
    return icon;
}

static constexpr const char *kSubTabBarQss =
    "QTabBar::tab { background: #161922; color: #7c8498; border: 1px solid #282d3c; padding: 6px 12px; margin-right: 3px; border-top-left-radius: 4px; border-top-right-radius: 4px; }"
    "QTabBar::tab:selected { background: #222736; color: #f8fafc; border-top: 2px solid #38bdf8; border-bottom-color: #222736; font-weight: bold; }";
} // namespace

OutputSettingsDialog::OutputSettingsDialog(BroadcastEngine *engine, int initialTab, QWidget *parent)
    : QDialog(parent),
      ui(new Ui::OutputSettingsDialog),
      m_engine(engine),
      m_statsTimer(new QTimer(this)) {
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

    m_ovChecks = {
        ui->chkOutOv1, ui->chkOutOv2, ui->chkOutOv3, ui->chkOutOv4,
        ui->chkOutOv5, ui->chkOutOv6, ui->chkOutOv7, ui->chkOutOv8
    };

    initMasterFormatTab();
    initRoutingTab();
    initRecordingTab();
    initStreamingTab();
    initExternalTab();
    initMultiviewTab();
    refreshActionButtons();

    ui->outputTabs->setCurrentIndex(std::clamp(initialTab, 0, ui->outputTabs->count() - 1));

    connect(ui->buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(ui->buttonBox, &QDialogButtonBox::rejected, this, &QDialog::accept);
    connect(this, &QDialog::finished, this, [this](int) { syncUiToEngine(); });

    connect(m_statsTimer, &QTimer::timeout, this, &OutputSettingsDialog::onStatsTick);
    m_statsTimer->start(250);
    onStatsTick();
}

OutputSettingsDialog::~OutputSettingsDialog() {
    if (m_alive)
        *m_alive = false;
    if (m_extHwScanToken)
        ++(*m_extHwScanToken);
    if (m_statsTimer)
        m_statsTimer->stop();
    delete ui;
}

void OutputSettingsDialog::changeEvent(QEvent *event) {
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

void OutputSettingsDialog::syncUiToEngine() {
    if (!m_engine)
        return;
    const auto selVf = static_cast<vF_Type>(ui->comboMasterVideoFormat->currentData().toInt());
    const auto selAf = static_cast<aF_Type>(ui->comboMasterAudioFormat->currentData().toInt());
    const QString selStinger = ui->editStingerPattern->text().trimmed();
    const int selDur = ui->spinStingerDurationMs->value();
    const int selOvDur = ui->spinOverlayDurationMs->value();
    if (selVf != m_engine->masterVideoFormat() ||
        selAf != m_engine->masterAudioFormat() ||
        selStinger != m_engine->stingerPath() ||
        selDur != m_engine->stingerDurationMs() ||
        selOvDur != m_engine->overlayDurationMs()) {
        onApplyMasterFormat();
    }
    onSaveRecSettings();
    onSaveStreamSettings();
    if (m_selectedExtIndex >= 0) {
        saveExtSlotFromUi(m_selectedExtIndex);
    }
}

void OutputSettingsDialog::setCurrentTab(int tabIndex) {
    ui->outputTabs->setCurrentIndex(std::clamp(tabIndex, 0, ui->outputTabs->count() - 1));
}

void OutputSettingsDialog::selectStreamSubTab(int streamIndex) {
    if (!ui || !ui->streamSubTabs || ui->streamSubTabs->count() <= 0)
        return;
    ui->streamSubTabs->setCurrentIndex(std::clamp(streamIndex, 0, ui->streamSubTabs->count() - 1));
}

void OutputSettingsDialog::initMasterFormatTab() {
    struct VFEntry { const char *label; vF_Type fmt; };
    static const VFEntry kFormats[] = {
        {"1920x1080 50p (Full HD)", vF_HD1080_50p},
        {"1920x1080 60p (Full HD)", vF_HD1080_60p},
        {"1920x1080 59.94p (Full HD)", vF_HD1080_5994p},
        {"1920x1080 30p (Full HD)", vF_HD1080_30p},
        {"1920x1080 29.97p (Full HD)", vF_HD1080_2997p},
        {"1920x1080 25p (Full HD)", vF_HD1080_25p},
        {"1920x1080 24p (Full HD)", vF_HD1080_24p},
        {"1920x1080 50i (Interlaced)", vF_HD1080_50i},
        {"1920x1080 59.94i (Interlaced)", vF_HD1080_5994i},
        {"1280x720 50p (HD)", vF_HD720_50p},
        {"1280x720 60p (HD)", vF_HD720_60p},
        {"3840x2160 50p (4K UHD)", vF__4K_UHD_50p},
        {"3840x2160 60p (4K UHD)", vF__4K_UHD_60p},
        {"3840x2160 30p (4K UHD)", vF__4K_UHD_30p},
        {"3840x2160 25p (4K UHD)", vF__4K_UHD_25p},
    };

    for (const auto &e : kFormats) {
        ui->comboMasterVideoFormat->addItem(QString::fromLatin1(e.label), static_cast<int>(e.fmt));
        if (m_engine && m_engine->masterVideoFormat() == e.fmt) {
            ui->comboMasterVideoFormat->setCurrentIndex(ui->comboMasterVideoFormat->count() - 1);
        }
    }

    struct AFEntry { const char *label; aF_Type fmt; };
    static const AFEntry kAudio[] = {
        {"48 kHz 16-bit Stereo (2 Channels)", aF__16B_48K_2CH},
        {"48 kHz 16-bit Quad (4 Channels)", aF__16B_48K_4CH},
        {"48 kHz 16-bit 6 Channels", aF__16B_48K_6CH},
        {"48 kHz 16-bit 8 Channels", aF__16B_48K_8CH},
        {"48 kHz 16-bit 16 Channels", aF__16B_48K_16CH},
    };
    for (const auto &a : kAudio) {
        ui->comboMasterAudioFormat->addItem(QString::fromLatin1(a.label), static_cast<int>(a.fmt));
        if (m_engine && m_engine->masterAudioFormat() == a.fmt) {
            ui->comboMasterAudioFormat->setCurrentIndex(ui->comboMasterAudioFormat->count() - 1);
        }
    }

    if (m_engine) {
        ui->editStingerPattern->setText(m_engine->stingerPath());
        ui->spinStingerDurationMs->setValue(m_engine->stingerDurationMs());
        ui->spinOverlayDurationMs->setValue(m_engine->overlayDurationMs());
        const int mvIdx = std::clamp(static_cast<int>(m_engine->multiviewOrientation()), 0, 3);
        ui->comboMasterMvLayout->blockSignals(true);
        ui->comboMasterMvLayout->setCurrentIndex(mvIdx);
        ui->comboMasterMvLayout->blockSignals(false);
    }

    connect(ui->comboMasterMvLayout, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_engine)
            return;
        m_engine->setMultiviewOrientation(static_cast<MultiviewOrientation>(std::clamp(idx, 0, 3)));
        if (ui->comboExtMvLayout && ui->comboExtMvLayout->currentIndex() != idx) {
            ui->comboExtMvLayout->blockSignals(true);
            ui->comboExtMvLayout->setCurrentIndex(idx);
            ui->comboExtMvLayout->blockSignals(false);
        }
    });

    connect(ui->spinStingerDurationMs, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int ms) {
        if (m_engine) {
            m_engine->setStingerConfig(ui->editStingerPattern->text().trimmed(), ms);
        }
    });
    connect(ui->editStingerPattern, &QLineEdit::editingFinished, this, [this]() {
        if (m_engine) {
            m_engine->setStingerConfig(ui->editStingerPattern->text().trimmed(), ui->spinStingerDurationMs->value());
        }
    });
    connect(ui->spinOverlayDurationMs, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int ms) {
        if (m_engine) {
            m_engine->setOverlayDurationMs(ms);
        }
    });
    connect(ui->btnBrowseStinger, &QPushButton::clicked, this, &OutputSettingsDialog::onBrowseStinger);
    connect(ui->btnApplyMasterFormat, &QPushButton::clicked, this, &OutputSettingsDialog::onApplyMasterFormat);
}

void OutputSettingsDialog::onBrowseStinger() {
    QString initialDir = ui->editStingerPattern->text().trimmed();
    if (!initialDir.isEmpty()) {
        const QFileInfo fi(initialDir);
        if (fi.exists() && fi.isFile()) {
            initialDir = fi.absolutePath();
        }
    }
    const QString dir = QFileDialog::getExistingDirectory(
        this,
        tr("Select Stinger Sequence Folder"),
        initialDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks | QFileDialog::DontUseNativeDialog);
    if (dir.isEmpty())
        return;

    ui->editStingerPattern->setText(dir);
    if (m_engine) {
        m_engine->setStingerConfig(dir, ui->spinStingerDurationMs->value());
    }
}

void OutputSettingsDialog::onApplyMasterFormat() {
    if (!m_engine)
        return;
    const auto vf = static_cast<vF_Type>(ui->comboMasterVideoFormat->currentData().toInt());
    const auto af = static_cast<aF_Type>(ui->comboMasterAudioFormat->currentData().toInt());
    if (vf != m_engine->masterVideoFormat()) {
        m_engine->applyMasterFormat(vf, af);
    } else if (af != m_engine->masterAudioFormat()) {
        m_engine->setMasterAudioFormat(af);
    }
    m_engine->setStingerConfig(ui->editStingerPattern->text().trimmed(), ui->spinStingerDurationMs->value());
    m_engine->setOverlayDurationMs(ui->spinOverlayDurationMs->value());
}

void OutputSettingsDialog::initRoutingTab() {
    ui->comboOutputBaseSource->addItem(tr("Program (Clean)"), QStringLiteral("__pgm__"));
    ui->comboOutputBaseSource->addItem(tr("Preview"), QStringLiteral("__pvw__"));
    ui->comboOutputBaseSource->addItem(tr("Multiview"), QStringLiteral("__mv__"));

    if (m_engine) {
        for (const auto &ch : m_engine->channels()) {
            if (ch->hasVideo()) {
                ui->comboOutputBaseSource->addItem(tr("Input: %1").arg(ch->name()), ch->id());
            }
        }
    }

    connect(ui->comboSelectOutputBus, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &OutputSettingsDialog::onSelectedOutputBusChanged);
    connect(ui->comboOutputBaseSource, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &OutputSettingsDialog::onOutputRoutingEdited);
    for (QCheckBox *cb : m_ovChecks) {
        connect(cb, &QCheckBox::toggled, this, &OutputSettingsDialog::onOutputRoutingEdited);
    }

    onSelectedOutputBusChanged(0);
}

void OutputSettingsDialog::onSelectedOutputBusChanged(int busIdx) {
    if (!m_engine || busIdx < 0 || busIdx >= BroadcastEngine::NUM_OUTPUT_BUSES)
        return;

    m_loadingUi = true;
    const OutputVideoSource baseMode = m_engine->outputVideoSource(busIdx);
    QString key = QStringLiteral("__pgm__");
    if (baseMode == OutputVideoSource::Preview)
        key = QStringLiteral("__pvw__");
    else if (baseMode == OutputVideoSource::Multiview)
        key = QStringLiteral("__mv__");
    else if (baseMode == OutputVideoSource::DirectChannel)
        key = m_engine->outputDirectChannelId(busIdx);

    const int srcIdx = ui->comboOutputBaseSource->findData(key);
    if (srcIdx >= 0)
        ui->comboOutputBaseSource->setCurrentIndex(srcIdx);

    for (int i = 0; i < 8; ++i) {
        m_ovChecks[i]->setChecked(m_engine->isOutputOverlayEnabled(busIdx, i));
    }
    m_loadingUi = false;
}

void OutputSettingsDialog::onOutputRoutingEdited() {
    if (m_loadingUi || !m_engine)
        return;
    const int busIdx = ui->comboSelectOutputBus->currentIndex();
    if (busIdx < 0 || busIdx >= BroadcastEngine::NUM_OUTPUT_BUSES)
        return;

    const QString key = ui->comboOutputBaseSource->currentData().toString();
    OutputVideoSource mode = OutputVideoSource::ProgramClean;
    QString directId;
    if (key == QLatin1String("__pgm__")) {
        mode = OutputVideoSource::ProgramClean;
    } else if (key == QLatin1String("__pvw__")) {
        mode = OutputVideoSource::Preview;
    } else if (key == QLatin1String("__mv__")) {
        mode = OutputVideoSource::Multiview;
    } else {
        mode = OutputVideoSource::DirectChannel;
        directId = key;
    }

    uint8_t ovMask = 0;
    for (int i = 0; i < 8; ++i) {
        if (m_ovChecks[i]->isChecked()) {
            ovMask |= static_cast<uint8_t>(1u << i);
        }
    }
    m_engine->configureOutputMixer(busIdx, mode, directId, ovMask);
}

void OutputSettingsDialog::initRecordingTab() {
    m_recControls[0] = {
        ui->chkRecEnabled_1, ui->comboRecOutputBus_1, ui->editRecFolder_1, ui->btnBrowseRecFolder_1,
        ui->editRecPrefix_1, ui->comboRecContainer_1, ui->comboRecVideoCodec_1, ui->comboRecAudioCodec_1,
        ui->comboRecAudioChannels_1, ui->spinRecVideoBitrate_1, ui->spinRecAudioBitrate_1, ui->spinRecSplitMinutes_1
    };
    m_recControls[1] = {
        ui->chkRecEnabled_2, ui->comboRecOutputBus_2, ui->editRecFolder_2, ui->btnBrowseRecFolder_2,
        ui->editRecPrefix_2, ui->comboRecContainer_2, ui->comboRecVideoCodec_2, ui->comboRecAudioCodec_2,
        ui->comboRecAudioChannels_2, ui->spinRecVideoBitrate_2, ui->spinRecAudioBitrate_2, ui->spinRecSplitMinutes_2
    };
    m_recControls[2] = {
        ui->chkRecEnabled_3, ui->comboRecOutputBus_3, ui->editRecFolder_3, ui->btnBrowseRecFolder_3,
        ui->editRecPrefix_3, ui->comboRecContainer_3, ui->comboRecVideoCodec_3, ui->comboRecAudioCodec_3,
        ui->comboRecAudioChannels_3, ui->spinRecVideoBitrate_3, ui->spinRecAudioBitrate_3, ui->spinRecSplitMinutes_3
    };

    const auto containers = LRecorder::getAvailableContainers();

    m_loadingUi = true;
    for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
        auto &ctl = m_recControls[r];
        ctl.comboAudioChannels->addItem(tr("Follow Main Mixer"), 0);
        ctl.comboAudioChannels->addItem(tr("2 Channels (Ch 1-2)"), 2);
        ctl.comboAudioChannels->addItem(tr("4 Channels (Ch 1-4)"), 4);
        ctl.comboAudioChannels->addItem(tr("6 Channels (Ch 1-6)"), 6);
        ctl.comboAudioChannels->addItem(tr("8 Channels (Ch 1-8)"), 8);
        ctl.comboAudioChannels->addItem(tr("16 Channels (Ch 1-16)"), 16);

        if (!containers.empty()) {
            for (const auto &c : containers)
                ctl.comboContainer->addItem(QString::fromStdString(c));
        } else {
            ctl.comboContainer->addItems({QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("mov"), QStringLiteral("ts")});
        }

        connect(ctl.comboContainer, &QComboBox::currentTextChanged, this, [this, r](const QString &cont) {
            onRecContainerChanged(r, cont);
            onSaveRecSettings();
        });

        if (m_engine) {
            const RecordingConfig &rc = m_engine->recordingConfig(r);
            ctl.chkEnabled->setChecked(rc.enabled);
            ctl.comboOutputBus->setCurrentIndex(std::clamp(rc.outputBusIndex, 0, 3));
            const int achIdx = ctl.comboAudioChannels->findData(rc.audioChannels);
            if (achIdx >= 0)
                ctl.comboAudioChannels->setCurrentIndex(achIdx);
            ctl.editFolder->setText(rc.folderPath);
            ctl.editPrefix->setText(rc.filePrefix);
            const int cIdx = ctl.comboContainer->findText(rc.container, Qt::MatchFixedString);
            if (cIdx >= 0)
                ctl.comboContainer->setCurrentIndex(cIdx);
            onRecContainerChanged(r, ctl.comboContainer->currentText());

            const int vIdx = ctl.comboVideoCodec->findText(rc.videoCodec, Qt::MatchFixedString);
            if (vIdx >= 0)
                ctl.comboVideoCodec->setCurrentIndex(vIdx);
            const int aIdx = ctl.comboAudioCodec->findText(rc.audioCodec, Qt::MatchFixedString);
            if (aIdx >= 0)
                ctl.comboAudioCodec->setCurrentIndex(aIdx);

            ctl.spinVideoBitrate->setValue(rc.videoBitrateKbps);
            ctl.spinAudioBitrate->setValue(rc.audioBitrateKbps);
            ctl.spinSplitMinutes->setValue(rc.splitMinutes);
        } else {
            onRecContainerChanged(r, ctl.comboContainer->currentText());
        }

        connect(ctl.chkEnabled, &QCheckBox::toggled, this, [this](bool) {
            updateRecorderTabTitles();
            onSaveRecSettings();
        });
        connect(ctl.comboOutputBus, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            updateRecorderTabTitles();
            onSaveRecSettings();
        });
        connect(ctl.editFolder, &QLineEdit::editingFinished, this, [this]() { onSaveRecSettings(); });
        connect(ctl.editPrefix, &QLineEdit::editingFinished, this, [this]() { onSaveRecSettings(); });
        connect(ctl.comboVideoCodec, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveRecSettings(); });
        connect(ctl.comboAudioCodec, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveRecSettings(); });
        connect(ctl.comboAudioChannels, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveRecSettings(); });
        connect(ctl.spinVideoBitrate, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onSaveRecSettings(); });
        connect(ctl.spinAudioBitrate, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onSaveRecSettings(); });
        connect(ctl.spinSplitMinutes, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onSaveRecSettings(); });
        connect(ctl.btnBrowseFolder, &QPushButton::clicked, this, [this, r]() {
            const QString dir = QFileDialog::getExistingDirectory(
                this,
                tr("Select Recording Folder - Recorder %1").arg(r + 1),
                m_recControls[r].editFolder->text(),
                QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks | QFileDialog::DontUseNativeDialog);
            if (!dir.isEmpty()) {
                m_recControls[r].editFolder->setText(dir);
                onSaveRecSettings();
            }
        });
    }
    m_loadingUi = false;

    ui->recorderSubTabs->setStyleSheet(QString::fromLatin1(kSubTabBarQss));
    ui->recorderSubTabs->setIconSize(QSize(14, 14));
    updateRecorderTabTitles();

    connect(ui->btnSaveRecSettings, &QPushButton::clicked, this, &OutputSettingsDialog::onSaveRecSettings);
    connect(ui->btnSplitRecNow, &QPushButton::clicked, this, [this]() {
        if (m_engine)
            m_engine->splitRecordingNow();
    });
    connect(ui->btnStartStopRec, &QPushButton::clicked, this, &OutputSettingsDialog::onStartStopRecClicked);
}

void OutputSettingsDialog::updateRecorderTabTitles() {
    static const char *kShortBusNames[] = {"Main", "Aux 1", "Aux 2", "Aux 3"};
    for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
        const auto &ctl = m_recControls[r];
        if (!ctl.chkEnabled || !ctl.comboOutputBus)
            continue;
        const bool enabled = ctl.chkEnabled->isChecked();
        const bool running = m_engine && m_engine->isRecorderActive(r);
        const int bus = std::clamp(ctl.comboOutputBus->currentIndex(), 0, 3);
        const int ledState = running ? 2 : (enabled ? 1 : 0);
        const QString nextText = running
                                     ? tr("Recorder %1 (%2) [REC]").arg(r + 1).arg(QLatin1String(kShortBusNames[bus]))
                                     : (enabled ? tr("Recorder %1 (%2)").arg(r + 1).arg(QLatin1String(kShortBusNames[bus]))
                                                : tr("Recorder %1 (Off)").arg(r + 1));

        if (ui->recorderSubTabs->tabText(r) != nextText)
            ui->recorderSubTabs->setTabText(r, nextText);
        if (ui->recorderSubTabs->tabBar()->tabData(r).toInt() != ledState + 1) {
            ui->recorderSubTabs->setTabIcon(r, makeSlotLedIcon(ledState));
            ui->recorderSubTabs->tabBar()->setTabData(r, ledState + 1);
        }
    }
}

void OutputSettingsDialog::onRecContainerChanged(int recIdx, const QString &container) {
    if (recIdx < 0 || recIdx >= BroadcastEngine::NUM_RECORDERS)
        return;
    auto &ctl = m_recControls[recIdx];
    ctl.comboVideoCodec->clear();
    ctl.comboAudioCodec->clear();

    const auto vCodecs = LRecorder::getAvailableVideoCodecs(container.toStdString());
    if (!vCodecs.empty()) {
        for (const auto &v : vCodecs)
            ctl.comboVideoCodec->addItem(QString::fromStdString(v));
    } else {
        ctl.comboVideoCodec->addItem(QStringLiteral("h264"));
    }

    const auto aCodecs = LRecorder::getAvailableAudioCodecs(container.toStdString());
    if (!aCodecs.empty()) {
        for (const auto &a : aCodecs)
            ctl.comboAudioCodec->addItem(QString::fromStdString(a));
    } else {
        ctl.comboAudioCodec->addItems({QStringLiteral("aac"), QStringLiteral("pcm_s16le")});
    }
}

void OutputSettingsDialog::onSaveRecSettings() {
    if (m_loadingUi || !m_engine)
        return;
    for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
        const auto &ctl = m_recControls[r];
        if (!ctl.chkEnabled)
            continue;
        RecordingConfig cfg;
        cfg.enabled = ctl.chkEnabled->isChecked();
        cfg.outputBusIndex = std::clamp(ctl.comboOutputBus->currentIndex(), 0, 3);
        cfg.audioChannels = ctl.comboAudioChannels->currentData().toInt();
        cfg.folderPath = ctl.editFolder->text().trimmed();
        cfg.filePrefix = ctl.editPrefix->text().trimmed();
        cfg.container = ctl.comboContainer->currentText();
        cfg.videoCodec = ctl.comboVideoCodec->currentText();
        cfg.audioCodec = ctl.comboAudioCodec->currentText();
        cfg.videoBitrateKbps = ctl.spinVideoBitrate->value();
        cfg.audioBitrateKbps = ctl.spinAudioBitrate->value();
        cfg.splitMinutes = ctl.spinSplitMinutes->value();
        m_engine->setRecordingConfig(r, cfg);
    }
}

void OutputSettingsDialog::onStartStopRecClicked() {
    if (!m_engine)
        return;
    if (m_engine->isRecording()) {
        const auto ans = QMessageBox::question(
            this,
            tr("Stop Recording"),
            tr("Are you sure you want to stop all active recordings?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans == QMessageBox::Yes) {
            m_engine->stopRecording();
        }
    } else {
        onSaveRecSettings();
        QString err;
        if (!m_engine->startRecording(err)) {
            QMessageBox::warning(this, tr("Recording Failed"), err);
        }
    }
    refreshActionButtons();
}

namespace {
struct StreamServerRegion {
    const char *id;
    const char *name;
    const char *url;
};

struct StreamPlatformPreset {
    const char *id;
    const char *name;
    const char *shortName;
    const StreamServerRegion *regions;
    int regionCount;
};

static const StreamServerRegion kYoutubeRegions[] = {
    {"yt_rtmp",         "Primary - RTMP",         "rtmp://a.rtmp.youtube.com/live2"},
    {"yt_rtmps",        "Primary - RTMPS (TLS)",  "rtmps://a.rtmps.youtube.com:443/live2"},
    {"yt_backup_rtmp",  "Backup - RTMP",          "rtmp://b.rtmp.youtube.com/live2?backup=1"},
    {"yt_backup_rtmps", "Backup - RTMPS (TLS)",   "rtmps://b.rtmps.youtube.com:443/live2?backup=1"},
};

static const StreamServerRegion kLivepushRegions[] = {
    {"global",     "Global - RTMP (Auto)",       "rtmp://stream.livepush.io/live/"},
    {"srt_global", "Global - SRT (Port 2000)",   "srt://srt-ingest.livepush.io:2000"},
    {"tr_ist",     "Türkiye - Istanbul",         "rtmp://tr-north-ist.livepush.io/live/"},
    {"dc_global",  "Global DC",                  "rtmp://dc-global.livepush.io/live/"},
    {"eu_ldn",     "Europe - London, UK",        "rtmp://uk-central-ldn.livepush.io/live/"},
    {"eu_par",     "Europe - Paris, FR",         "rtmp://fr-central-par.livepush.io/live/"},
    {"eu_mln",     "Europe - Milan, IT",         "rtmp://it-north-mln.livepush.io/live/"},
    {"eu_fra",     "Europe - Frankfurt, DE",     "rtmp://de-central-fra.livepush.io/live/"},
    {"eu_ams",     "Europe - Amsterdam, NL",     "rtmp://nl-central-ams.livepush.io/live/"},
    {"us_ny",      "US East - New York",         "rtmp://us-east-ny.livepush.io/live/"},
    {"us_ch",      "US Central - Chicago",       "rtmp://us-central-ch.livepush.io/live/"},
    {"us_dal",     "US Central - Dallas",        "rtmp://us-central-dal.livepush.io/live/"},
    {"us_mia",     "US South - Miami",           "rtmp://us-south-mia.livepush.io/live/"},
    {"us_la",      "US West - Los Angeles",      "rtmp://us-west-la.livepush.io/live/"},
    {"ca_tor",     "Canada - Toronto",           "rtmp://ca-south-tor.livepush.io/live/"},
    {"ca_mon",     "Canada - Montreal",          "rtmp://ca-central-mon.livepush.io/live/"},
    {"as_sg",      "Asia - Singapore",           "rtmp://as-southeast-sg.livepush.io/live/"},
    {"as_blr",     "Asia - Bangalore, IN",       "rtmp://in-south-blr.livepush.io/live/"},
    {"au_syd",     "Oceania - Sydney, AU",       "rtmp://au-east-syd.livepush.io/live/"},
};

static const StreamServerRegion kRestreamRegions[] = {
    {"auto",       "Global - RTMP (Autodetect)", "rtmp://live.restream.io/live"},
    {"srt_global", "Global - SRT (Port 2010)",   "srt://live.restream.io:2010"},
    {"tr_ist",     "Türkiye - Istanbul",         "rtmp://istanbul.restream.io/live"},
    {"eu_fra", "Europe - Frankfurt, DE",      "rtmp://frankfurt.restream.io/live"},
    {"eu_ams", "Europe - Amsterdam, NL",      "rtmp://amsterdam.restream.io/live"},
    {"eu_ldn", "Europe - London, UK",         "rtmp://london.restream.io/live"},
    {"eu_par", "Europe - Paris, FR",          "rtmp://paris.restream.io/live"},
    {"eu_mad", "Europe - Madrid, ES",         "rtmp://madrid.restream.io/live"},
    {"us_ny",  "US East - New York",          "rtmp://newyork.restream.io/live"},
    {"us_dc",  "US East - Washington, DC",    "rtmp://washington.restream.io/live"},
    {"us_ch",  "US Central - Chicago",        "rtmp://chicago.restream.io/live"},
    {"us_dal", "US Central - Dallas",         "rtmp://dallas.restream.io/live"},
    {"us_sj",  "US West - San Jose",          "rtmp://sanjose.restream.io/live"},
    {"us_sea", "US West - Seattle",           "rtmp://seattle.restream.io/live"},
    {"ca_tor", "Canada - Toronto",            "rtmp://toronto.restream.io/live"},
    {"sa_gru", "South America - São Paulo",   "rtmp://saopaulo.restream.io/live"},
    {"as_sg",  "Asia - Singapore",            "rtmp://singapore.restream.io/live"},
    {"as_tyo", "Asia - Tokyo",                "rtmp://tokyo.restream.io/live"},
    {"as_sel", "Asia - Seoul",                "rtmp://seoul.restream.io/live"},
    {"as_hkg", "Asia - Hong Kong",            "rtmp://hongkong.restream.io/live"},
    {"as_blr", "Asia - Bangalore",            "rtmp://bangalore.restream.io/live"},
    {"au_syd", "Oceania - Sydney",            "rtmp://sydney.restream.io/live"},
};

static const StreamServerRegion kTwitchRegions[] = {
    {"auto",   "Global (Auto)",               "rtmp://live.twitch.tv/app"},
    {"eu_fra", "Europe - Frankfurt",          "rtmp://euc10.contribute.live-video.net/app/"},
    {"eu_par", "Europe - Paris",              "rtmp://euw30.contribute.live-video.net/app/"},
    {"eu_dub", "Europe - Ireland",            "rtmp://euw10.contribute.live-video.net/app/"},
    {"eu_arn", "Europe - Stockholm",          "rtmp://eun10.contribute.live-video.net/app/"},
    {"us_iad", "US East - Virginia",          "rtmp://use10.contribute.live-video.net/app/"},
    {"us_cmh", "US East - Ohio",              "rtmp://use20.contribute.live-video.net/app/"},
    {"us_pdx", "US West - Oregon",            "rtmp://usw20.contribute.live-video.net/app/"},
    {"sa_gru", "South America - São Paulo",   "rtmp://sae10.contribute.live-video.net/app/"},
    {"as_sg",  "Asia - Singapore",            "rtmp://aps10.contribute.live-video.net/app/"},
    {"as_tyo", "Asia - Tokyo",                "rtmp://apn10.contribute.live-video.net/app/"},
    {"as_sel", "Asia - Seoul",                "rtmp://apn20.contribute.live-video.net/app/"},
    {"as_bom", "Asia - Mumbai",               "rtmp://aps30.contribute.live-video.net/app/"},
    {"au_syd", "Oceania - Sydney",            "rtmp://aps20.contribute.live-video.net/app/"},
};

static const StreamServerRegion kFacebookRegions[] = {{"default", "Default Server", "rtmps://live-api-s.facebook.com:443/rtmp/"}};
static const StreamServerRegion kInstagramRegions[] = {{"default", "Default Server", "rtmps://live-upload.instagram.com:443/rtmp/"}};
static const StreamServerRegion kKickRegions[] = {{"default", "Default Server", "rtmps://fa723fc1b171.global-contribute.live-video.net/app"}};
static const StreamServerRegion kTiktokRegions[] = {{"default", "Default Server", "rtmp://push.tiktok.com/live"}};
static const StreamServerRegion kTwitterXRegions[] = {{"default", "Default Server", "rtmps://va.pscp.tv:443/x"}};
static const StreamServerRegion kLinkedinRegions[] = {{"default", "Default Server", "rtmps://1-edge-upload.linkedin.com:443/rtmp/"}};
static const StreamServerRegion kTelegramRegions[] = {{"default", "Default Server", "rtmps://dc4-1.rtmp.t.me/s/"}};
static const StreamServerRegion kTrovoRegions[] = {{"default", "Default Server", "rtmp://livepush.trovo.live/live/"}};
static const StreamServerRegion kVimeoRegions[] = {{"default", "Default Server", "rtmps://rtmp-global.cloud.vimeo.com:443/live"}};
static const StreamServerRegion kDailymotionRegions[] = {{"default", "Default Server", "rtmp://publish.dailymotion.com/publish-dm"}};
static const StreamServerRegion kRumbleRegions[] = {{"default", "Default Server", "rtmp://live.rumble.com/live/"}};
static const StreamServerRegion kDliveRegions[] = {{"default", "Default Server", "rtmp://stream.dlive.tv/live"}};
static const StreamServerRegion kBigoRegions[] = {{"default", "Default Server", "rtmp://live-push.bigolive.tv/live"}};
static const StreamServerRegion kNimoRegions[] = {{"default", "Default Server", "rtmp://txpush.rtmp.nimo.tv/live/"}};
static const StreamServerRegion kVkRegions[] = {{"default", "Default Server", "rtmp://ovsu.mycdn.me/input/"}};
static const StreamServerRegion kSteamRegions[] = {{"default", "Default Server", "rtmp://ingest-ams.broadcast.steampowered.com/app"}};
static const StreamServerRegion kLivepushSrtRegions[] = {
    {"srt_global", "Global - SRT (Port 2000)", "srt://srt-ingest.livepush.io:2000"},
};
static const StreamServerRegion kRestreamSrtRegions[] = {
    {"srt_global", "Global - SRT (Port 2010)", "srt://live.restream.io:2010"},
};
static const StreamServerRegion kCloudflareRegions[] = {
    {"srt_global",   "Global - SRT (Port 778)",   "srt://live.cloudflare.com:778"},
    {"rtmps_global", "Global - RTMPS (Port 443)", "rtmps://live.cloudflare.com:443/live/"},
};

struct ExtSrtPresetEntry {
    const char *id;
    const char *label;
    const char *mode; // "caller" or "listener"
    const char *host;
    int port;
};

static const ExtSrtPresetEntry kExtSrtPresets[] = {
    {"custom",         "Custom / Manual SRT",                                      "",       "",                       0},
    {"livepush_srt",   "Livepush.io — SRT Ingest (srt-ingest.livepush.io:2000)",   "caller", "srt-ingest.livepush.io", 2000},
    {"restream_srt",   "Restream.io — SRT Ingest (live.restream.io:2010)",         "caller", "live.restream.io",       2010},
    {"cloudflare_srt", "Cloudflare Stream — SRT Ingest (live.cloudflare.com:778)", "caller", "live.cloudflare.com",    778},
};

#define REGION_LIST(arr) arr, static_cast<int>(sizeof(arr) / sizeof((arr)[0]))
static const StreamPlatformPreset kStreamPlatforms[] = {
    {"youtube",      "YouTube Live",                        "YouTube",     REGION_LIST(kYoutubeRegions)},
    {"twitch",       "Twitch",                              "Twitch",      REGION_LIST(kTwitchRegions)},
    {"facebook",     "Facebook Live (RTMPS)",               "Facebook",    REGION_LIST(kFacebookRegions)},
    {"instagram",    "Instagram Live (RTMPS)",              "Instagram",   REGION_LIST(kInstagramRegions)},
    {"kick",         "Kick",                                "Kick",        REGION_LIST(kKickRegions)},
    {"tiktok",       "TikTok Live",                         "TikTok",      REGION_LIST(kTiktokRegions)},
    {"twitter_x",    "X (Twitter / Periscope)",             "X",           REGION_LIST(kTwitterXRegions)},
    {"linkedin",     "LinkedIn Live (RTMPS)",               "LinkedIn",    REGION_LIST(kLinkedinRegions)},
    {"telegram",     "Telegram Live (RTMPS)",               "Telegram",    REGION_LIST(kTelegramRegions)},
    {"trovo",        "Trovo",                               "Trovo",       REGION_LIST(kTrovoRegions)},
    {"vimeo",        "Vimeo Live (RTMPS)",                  "Vimeo",       REGION_LIST(kVimeoRegions)},
    {"dailymotion",  "Dailymotion",                         "Dailymotion", REGION_LIST(kDailymotionRegions)},
    {"rumble",       "Rumble",                              "Rumble",      REGION_LIST(kRumbleRegions)},
    {"dlive",        "DLive",                               "DLive",       REGION_LIST(kDliveRegions)},
    {"bigo",         "Bigo Live",                           "Bigo",        REGION_LIST(kBigoRegions)},
    {"nimo",         "Nimo TV",                             "Nimo",        REGION_LIST(kNimoRegions)},
    {"vk",           "VK Live",                             "VK",          REGION_LIST(kVkRegions)},
    {"steam",        "Steam Broadcast",                     "Steam",       REGION_LIST(kSteamRegions)},
    {"restream",     "Restream.io (RTMP)",                  "Restream",    REGION_LIST(kRestreamRegions)},
    {"restream_srt", "Restream.io (SRT)",                   "Restream SRT", REGION_LIST(kRestreamSrtRegions)},
    {"livepush",     "Livepush.io (RTMP)",                  "Livepush",    REGION_LIST(kLivepushRegions)},
    {"livepush_srt", "Livepush.io (SRT)",                   "Livepush SRT", REGION_LIST(kLivepushSrtRegions)},
    {"cloudflare",   "Cloudflare Stream (SRT / RTMPS)",     "Cloudflare",  REGION_LIST(kCloudflareRegions)},
    {"custom",       "Custom (RTMP / RTMPS / SRT / RTSP)",  "Custom",      nullptr, 0},
};
#undef REGION_LIST

static QString normalizePlatformId(const QString &rawId) {
    if (rawId == QLatin1String("youtube_rtmp") ||
        rawId == QLatin1String("youtube_rtmps") ||
        rawId == QLatin1String("youtube_backup")) {
        return QStringLiteral("youtube");
    }
    return rawId;
}

static QString legacyDefaultRegionId(const QString &rawId) {
    if (rawId == QLatin1String("youtube_rtmp"))
        return QStringLiteral("yt_rtmp");
    if (rawId == QLatin1String("youtube_rtmps"))
        return QStringLiteral("yt_rtmps");
    if (rawId == QLatin1String("youtube_backup"))
        return QStringLiteral("yt_backup_rtmp");
    return QString();
}

static QString normalizeIngestUrl(const QString &url) {
    QString u = url.trimmed();
    while (u.endsWith(QLatin1Char('/'))) {
        u.chop(1);
    }
    return u;
}

static const StreamPlatformPreset *findStreamPlatform(const QString &id) {
    const QString norm = normalizePlatformId(id);
    for (const auto &p : kStreamPlatforms) {
        if (norm == QLatin1String(p.id))
            return &p;
    }
    return nullptr;
}

static const StreamServerRegion *findStreamRegion(const StreamPlatformPreset *preset, const QString &regionId) {
    if (!preset || !preset->regions || regionId.isEmpty())
        return nullptr;
    for (int i = 0; i < preset->regionCount; ++i) {
        if (regionId == QLatin1String(preset->regions[i].id))
            return &preset->regions[i];
    }
    return nullptr;
}

static const StreamServerRegion *findStreamRegionByUrl(const StreamPlatformPreset *preset, const QString &url) {
    if (!preset || !preset->regions || url.trimmed().isEmpty())
        return nullptr;
    const QString trimmed = url.trimmed();
    const QString norm = normalizeIngestUrl(trimmed);
    for (int i = 0; i < preset->regionCount; ++i) {
        const QString regUrl = QString::fromLatin1(preset->regions[i].url);
        if (trimmed.compare(regUrl, Qt::CaseInsensitive) == 0 ||
            norm.compare(normalizeIngestUrl(regUrl), Qt::CaseInsensitive) == 0) {
            return &preset->regions[i];
        }
    }
    return nullptr;
}

static bool isPresetIngestUrl(const QString &url) {
    for (const auto &p : kStreamPlatforms) {
        if (findStreamRegionByUrl(&p, url) != nullptr)
            return true;
    }
    return false;
}
} // namespace

QString OutputSettingsDialog::streamPlatformShortName(const QString &platformId) {
    const StreamPlatformPreset *preset = findStreamPlatform(platformId);
    return preset ? QString::fromLatin1(preset->shortName) : QStringLiteral("Custom");
}

void OutputSettingsDialog::initStreamingTab() {
    m_streamControls[0] = {
        ui->chkStreamEnabled_1, ui->editStreamName_1, ui->comboStreamOutputBus_1, ui->comboStreamPlatform_1, ui->comboStreamRegion_1,
        ui->editStreamOutUrl_1, ui->editStreamOutKey_1, ui->chkShowStreamKey_1,
        ui->comboStreamVideoCodec_1, ui->comboStreamAudioChannels_1,
        ui->spinStreamVideoBitrate_1, ui->spinStreamAudioBitrate_1, ui->spinStreamSrtLatency_1,
        ui->chkStreamLocalCopy_1, ui->editStreamCopyPath_1, ui->btnBrowseStreamCopy_1,
        ui->groupStreamAdvanced_1, ui->comboStreamRateControl_1, ui->comboStreamPreset_1,
        ui->comboStreamProfile_1, ui->comboStreamTune_1, ui->spinStreamKeyframeSec_1,
        ui->editStreamCustomParams_1
    };
    m_streamControls[1] = {
        ui->chkStreamEnabled_2, ui->editStreamName_2, ui->comboStreamOutputBus_2, ui->comboStreamPlatform_2, ui->comboStreamRegion_2,
        ui->editStreamOutUrl_2, ui->editStreamOutKey_2, ui->chkShowStreamKey_2,
        ui->comboStreamVideoCodec_2, ui->comboStreamAudioChannels_2,
        ui->spinStreamVideoBitrate_2, ui->spinStreamAudioBitrate_2, ui->spinStreamSrtLatency_2,
        ui->chkStreamLocalCopy_2, ui->editStreamCopyPath_2, ui->btnBrowseStreamCopy_2,
        ui->groupStreamAdvanced_2, ui->comboStreamRateControl_2, ui->comboStreamPreset_2,
        ui->comboStreamProfile_2, ui->comboStreamTune_2, ui->spinStreamKeyframeSec_2,
        ui->editStreamCustomParams_2
    };
    m_streamControls[2] = {
        ui->chkStreamEnabled_3, ui->editStreamName_3, ui->comboStreamOutputBus_3, ui->comboStreamPlatform_3, ui->comboStreamRegion_3,
        ui->editStreamOutUrl_3, ui->editStreamOutKey_3, ui->chkShowStreamKey_3,
        ui->comboStreamVideoCodec_3, ui->comboStreamAudioChannels_3,
        ui->spinStreamVideoBitrate_3, ui->spinStreamAudioBitrate_3, ui->spinStreamSrtLatency_3,
        ui->chkStreamLocalCopy_3, ui->editStreamCopyPath_3, ui->btnBrowseStreamCopy_3,
        ui->groupStreamAdvanced_3, ui->comboStreamRateControl_3, ui->comboStreamPreset_3,
        ui->comboStreamProfile_3, ui->comboStreamTune_3, ui->spinStreamKeyframeSec_3,
        ui->editStreamCustomParams_3
    };
    m_streamControls[3] = {
        ui->chkStreamEnabled_4, ui->editStreamName_4, ui->comboStreamOutputBus_4, ui->comboStreamPlatform_4, ui->comboStreamRegion_4,
        ui->editStreamOutUrl_4, ui->editStreamOutKey_4, ui->chkShowStreamKey_4,
        ui->comboStreamVideoCodec_4, ui->comboStreamAudioChannels_4,
        ui->spinStreamVideoBitrate_4, ui->spinStreamAudioBitrate_4, ui->spinStreamSrtLatency_4,
        ui->chkStreamLocalCopy_4, ui->editStreamCopyPath_4, ui->btnBrowseStreamCopy_4,
        ui->groupStreamAdvanced_4, ui->comboStreamRateControl_4, ui->comboStreamPreset_4,
        ui->comboStreamProfile_4, ui->comboStreamTune_4, ui->spinStreamKeyframeSec_4,
        ui->editStreamCustomParams_4
    };
    m_streamControls[4] = {
        ui->chkStreamEnabled_5, ui->editStreamName_5, ui->comboStreamOutputBus_5, ui->comboStreamPlatform_5, ui->comboStreamRegion_5,
        ui->editStreamOutUrl_5, ui->editStreamOutKey_5, ui->chkShowStreamKey_5,
        ui->comboStreamVideoCodec_5, ui->comboStreamAudioChannels_5,
        ui->spinStreamVideoBitrate_5, ui->spinStreamAudioBitrate_5, ui->spinStreamSrtLatency_5,
        ui->chkStreamLocalCopy_5, ui->editStreamCopyPath_5, ui->btnBrowseStreamCopy_5,
        ui->groupStreamAdvanced_5, ui->comboStreamRateControl_5, ui->comboStreamPreset_5,
        ui->comboStreamProfile_5, ui->comboStreamTune_5, ui->spinStreamKeyframeSec_5,
        ui->editStreamCustomParams_5
    };

    const QStringList availStreamCodecs = BroadcastEngine::availableStreamVideoCodecs();
    const QString defStreamCodec = BroadcastEngine::defaultStreamVideoCodec();

    m_loadingUi = true;
    for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
        auto &ctl = m_streamControls[s];

        for (const auto &plat : kStreamPlatforms) {
            ctl.comboPlatform->addItem(QString::fromUtf8(plat.name), QString::fromLatin1(plat.id));
        }

        ctl.comboVideoCodec->clear();
        ctl.comboVideoCodec->addItems(availStreamCodecs);

        ctl.comboAudioChannels->addItem(tr("2 Channels (Stereo Ch 1-2)"), 2);
        ctl.comboAudioChannels->addItem(tr("4 Channels (Ch 1-4)"), 4);
        ctl.comboAudioChannels->addItem(tr("6 Channels (Ch 1-6)"), 6);
        ctl.comboAudioChannels->addItem(tr("8 Channels (Ch 1-8)"), 8);

        ctl.comboRateControl->addItem(tr("CBR (Strict)"), QStringLiteral("cbr"));
        ctl.comboRateControl->addItem(tr("VBR"), QStringLiteral("vbr"));

        for (const char *preset : {"veryfast", "ultrafast", "superfast", "faster", "fast", "medium"}) {
            ctl.comboPreset->addItem(QString::fromLatin1(preset), QString::fromLatin1(preset));
        }
        for (const char *prof : {"high", "main", "baseline"}) {
            ctl.comboProfile->addItem(QString::fromLatin1(prof), QString::fromLatin1(prof));
        }
        for (const char *tune : {"zerolatency", "film", "animation", "none"}) {
            ctl.comboTune->addItem(QString::fromLatin1(tune), QString::fromLatin1(tune));
        }

        if (m_engine) {
            const StreamConfig &sc = m_engine->streamConfig(s);
            ctl.chkEnabled->setChecked(sc.enabled);
            ctl.editStreamName->setText(sc.name);
            ctl.comboOutputBus->setCurrentIndex(std::clamp(sc.outputBusIndex, 0, 3));

            QString platId = normalizePlatformId(sc.platformId);
            QString regHint = sc.serverRegionId;
            if (regHint.isEmpty())
                regHint = legacyDefaultRegionId(sc.platformId);

            if (platId.isEmpty()) {
                platId = QStringLiteral("custom");
                for (const auto &plat : kStreamPlatforms) {
                    if (const StreamServerRegion *matchedReg = findStreamRegionByUrl(&plat, sc.url)) {
                        platId = QString::fromLatin1(plat.id);
                        regHint = QString::fromLatin1(matchedReg->id);
                        break;
                    }
                }
            }
            const int pIdx = ctl.comboPlatform->findData(platId);
            ctl.comboPlatform->setCurrentIndex(pIdx >= 0 ? pIdx : (ctl.comboPlatform->count() - 1));

            const int sacIdx = ctl.comboAudioChannels->findData(sc.audioChannels);
            if (sacIdx >= 0)
                ctl.comboAudioChannels->setCurrentIndex(sacIdx);

            ctl.editUrl->setText(sc.url);
            populateStreamRegions(s, regHint, sc.url, true);
            applyStreamRegionSelection(s, false);

            ctl.editKey->setText(sc.streamKey);
            const int vc = ctl.comboVideoCodec->findText(sc.videoCodec, Qt::MatchFixedString);
            if (vc >= 0) {
                ctl.comboVideoCodec->setCurrentIndex(vc);
            } else {
                const int defVc = ctl.comboVideoCodec->findText(defStreamCodec, Qt::MatchFixedString);
                if (defVc >= 0)
                    ctl.comboVideoCodec->setCurrentIndex(defVc);
            }
            ctl.spinVideoBitrate->setValue(sc.videoBitrateKbps);
            ctl.spinAudioBitrate->setValue(sc.audioBitrateKbps);
            if (ctl.spinSrtLatency)
                ctl.spinSrtLatency->setValue(std::clamp(sc.srtLatencyMs, 80, 2000));
            ctl.chkLocalCopy->setChecked(sc.cloneToFile);
            ctl.editCopyPath->setText(sc.cloneFilePath);

            ctl.groupAdvanced->setChecked(sc.advancedEnabled);
            const int rcIdx = ctl.comboRateControl->findData(sc.bitrateMode);
            if (rcIdx >= 0)
                ctl.comboRateControl->setCurrentIndex(rcIdx);
            const int prIdx = ctl.comboPreset->findData(sc.encoderPreset);
            if (prIdx >= 0)
                ctl.comboPreset->setCurrentIndex(prIdx);
            const int pfIdx = ctl.comboProfile->findData(sc.encoderProfile);
            if (pfIdx >= 0)
                ctl.comboProfile->setCurrentIndex(pfIdx);
            const int tnIdx = ctl.comboTune->findData(sc.encoderTune);
            if (tnIdx >= 0)
                ctl.comboTune->setCurrentIndex(tnIdx);
            ctl.spinKeyframeSec->setValue(std::clamp(sc.keyframeIntervalSec, 1, 10));
            ctl.editCustomParams->setText(sc.customParams);
        } else {
            populateStreamRegions(s, QString(), QString(), false);
            applyStreamRegionSelection(s, false);
        }

        connect(ctl.chkEnabled, &QCheckBox::toggled, this, [this](bool) {
            updateStreamTabTitles();
            onSaveStreamSettings();
        });
        connect(ctl.editStreamName, &QLineEdit::textEdited, this, [this](const QString &) {
            updateStreamTabTitles();
        });
        connect(ctl.editStreamName, &QLineEdit::editingFinished, this, [this]() {
            updateStreamTabTitles();
            onSaveStreamSettings();
        });
        connect(ctl.comboOutputBus, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            onSaveStreamSettings();
        });
        connect(ctl.comboPlatform, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, s](int) {
            m_streamControls[s].comboRegion->blockSignals(true);
            populateStreamRegions(s, QString(), QString(), false);
            m_streamControls[s].comboRegion->blockSignals(false);
            applyStreamRegionSelection(s, true);
            updateStreamTabTitles();
            onSaveStreamSettings();
        });
        connect(ctl.comboRegion, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, s](int) {
            applyStreamRegionSelection(s, true);
            onSaveStreamSettings();
        });
        connect(ctl.editUrl, &QLineEdit::editingFinished, this, [this]() { onSaveStreamSettings(); });
        connect(ctl.editKey, &QLineEdit::editingFinished, this, [this]() { onSaveStreamSettings(); });
        connect(ctl.comboVideoCodec, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.comboAudioChannels, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.spinVideoBitrate, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.spinAudioBitrate, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onSaveStreamSettings(); });
        if (ctl.spinSrtLatency) {
            connect(ctl.spinSrtLatency, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onSaveStreamSettings(); });
        }
        connect(ctl.chkLocalCopy, &QCheckBox::toggled, this, [this](bool) { onSaveStreamSettings(); });
        connect(ctl.editCopyPath, &QLineEdit::editingFinished, this, [this]() { onSaveStreamSettings(); });
        connect(ctl.groupAdvanced, &QGroupBox::toggled, this, [this](bool) { onSaveStreamSettings(); });
        connect(ctl.comboRateControl, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.comboPreset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.comboProfile, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.comboTune, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.spinKeyframeSec, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onSaveStreamSettings(); });
        connect(ctl.editCustomParams, &QLineEdit::editingFinished, this, [this]() { onSaveStreamSettings(); });
        connect(ctl.chkShowKey, &QCheckBox::toggled, this, [this, s](bool show) {
            const auto echo = show ? QLineEdit::Normal : QLineEdit::Password;
            m_streamControls[s].editKey->setEchoMode(echo);
        });
        connect(ctl.btnBrowseCopy, &QPushButton::clicked, this, [this, s]() {
            const QString dir = QFileDialog::getExistingDirectory(
                this,
                tr("Select Local Stream Copy Folder - Stream %1").arg(s + 1),
                m_streamControls[s].editCopyPath->text(),
                QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks | QFileDialog::DontUseNativeDialog);
            if (!dir.isEmpty()) {
                m_streamControls[s].editCopyPath->setText(dir);
                onSaveStreamSettings();
            }
        });
    }
    m_loadingUi = false;

    ui->streamSubTabs->setStyleSheet(QString::fromLatin1(kSubTabBarQss));
    ui->streamSubTabs->setIconSize(QSize(14, 14));
    updateStreamTabTitles();

    connect(ui->btnSaveStreamSettings, &QPushButton::clicked, this, &OutputSettingsDialog::onSaveStreamSettings);
    connect(ui->btnStartStopStream, &QPushButton::clicked, this, &OutputSettingsDialog::onStartStopStreamClicked);
}

void OutputSettingsDialog::populateStreamRegions(int strIdx, const QString &preferredRegionId,
                                                 const QString &currentUrl, bool matchUrlIfNoRegion) {
    if (strIdx < 0 || strIdx >= BroadcastEngine::NUM_STREAMERS)
        return;
    auto &ctl = m_streamControls[strIdx];
    const QString platId = ctl.comboPlatform->currentData().toString();
    const StreamPlatformPreset *preset = findStreamPlatform(platId);

    ctl.comboRegion->clear();
    if (!preset || preset->regionCount == 0 || platId == QLatin1String("custom")) {
        ctl.comboRegion->addItem(tr("Custom URL"), QStringLiteral("__custom__"));
        ctl.comboRegion->setEnabled(false);
        ctl.comboRegion->setCurrentIndex(0);
        return;
    }

    for (int i = 0; i < preset->regionCount; ++i) {
        const auto &reg = preset->regions[i];
        ctl.comboRegion->addItem(QString::fromUtf8(reg.name), QString::fromLatin1(reg.id));
    }
    ctl.comboRegion->addItem(tr("Custom Server URL..."), QStringLiteral("__custom__"));
    ctl.comboRegion->setEnabled(true);

    int targetIdx = -1;
    if (!preferredRegionId.isEmpty()) {
        targetIdx = ctl.comboRegion->findData(preferredRegionId);
    }
    if (targetIdx < 0 && matchUrlIfNoRegion && !currentUrl.trimmed().isEmpty()) {
        if (const StreamServerRegion *matched = findStreamRegionByUrl(preset, currentUrl)) {
            targetIdx = ctl.comboRegion->findData(QString::fromLatin1(matched->id));
        } else {
            targetIdx = ctl.comboRegion->findData(QStringLiteral("__custom__"));
        }
    }
    ctl.comboRegion->setCurrentIndex(targetIdx >= 0 ? targetIdx : 0);
}

void OutputSettingsDialog::applyStreamRegionSelection(int strIdx, bool clearCustomIfWasPreset) {
    if (strIdx < 0 || strIdx >= BroadcastEngine::NUM_STREAMERS)
        return;
    auto &ctl = m_streamControls[strIdx];
    const QString platId = ctl.comboPlatform->currentData().toString();
    const QString regId = ctl.comboRegion->currentData().toString();
    const bool isCustom = (platId == QLatin1String("custom")) || (regId == QLatin1String("__custom__"));

    if (isCustom) {
        if (clearCustomIfWasPreset && isPresetIngestUrl(ctl.editUrl->text().trimmed())) {
            ctl.editUrl->clear();
        }
        ctl.editUrl->setReadOnly(false);
        ctl.editUrl->setStyleSheet(QString());
    } else {
        const StreamPlatformPreset *preset = findStreamPlatform(platId);
        const StreamServerRegion *region = findStreamRegion(preset, regId);
        if (!region && preset && preset->regions && preset->regionCount > 0) {
            region = &preset->regions[0];
        }
        if (region && region->url[0] != '\0') {
            ctl.editUrl->setText(QString::fromLatin1(region->url));
        }
        ctl.editUrl->setReadOnly(true);
        ctl.editUrl->setStyleSheet(QStringLiteral(
            "QLineEdit { background-color: #0c0e14; color: #8b93a7; border: 1px solid #232736; }"));
    }
}

void OutputSettingsDialog::updateStreamTabTitles() {
    for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
        const auto &ctl = m_streamControls[s];
        if (!ctl.chkEnabled || !ctl.comboPlatform)
            continue;
        const bool enabled = ctl.chkEnabled->isChecked();
        const bool running = m_engine && m_engine->isStreamActive(s);
        const QString customName = ctl.editStreamName ? ctl.editStreamName->text().trimmed() : QString();
        const QString baseName = customName.isEmpty() ? tr("Stream %1").arg(s + 1) : customName;
        const QString platId = ctl.comboPlatform->currentData().toString();
        const StreamPlatformPreset *preset = findStreamPlatform(platId);
        const QString shortLabel = preset ? QString::fromLatin1(preset->shortName) : QStringLiteral("Custom");
        const int ledState = running ? 3 : (enabled ? 1 : 0);
        const QString nextText = running
                                     ? tr("%1 (%2) [LIVE]").arg(baseName, shortLabel)
                                     : (enabled ? tr("%1 (%2)").arg(baseName, shortLabel)
                                                : tr("%1 (Off)").arg(baseName));

        if (ui->streamSubTabs->tabText(s) != nextText)
            ui->streamSubTabs->setTabText(s, nextText);
        if (ui->streamSubTabs->tabBar()->tabData(s).toInt() != ledState + 1) {
            ui->streamSubTabs->setTabIcon(s, makeSlotLedIcon(ledState));
            ui->streamSubTabs->tabBar()->setTabData(s, ledState + 1);
        }
    }
}

void OutputSettingsDialog::onSaveStreamSettings() {
    if (m_loadingUi || !m_engine)
        return;
    for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
        const auto &ctl = m_streamControls[s];
        if (!ctl.chkEnabled)
            continue;
        StreamConfig cfg = m_engine->streamConfig(s);
        cfg.enabled = ctl.chkEnabled->isChecked();
        cfg.name = ctl.editStreamName ? ctl.editStreamName->text().trimmed() : QString();
        cfg.outputBusIndex = std::clamp(ctl.comboOutputBus->currentIndex(), 0, 3);
        cfg.platformId = ctl.comboPlatform->currentData().toString();
        cfg.serverRegionId = ctl.comboRegion->currentData().toString();
        cfg.audioChannels = ctl.comboAudioChannels->currentData().toInt();
        cfg.url = ctl.editUrl->text().trimmed();
        cfg.streamKey = ctl.editKey->text().trimmed();
        cfg.videoCodec = ctl.comboVideoCodec->currentText();
        cfg.videoBitrateKbps = ctl.spinVideoBitrate->value();
        cfg.audioBitrateKbps = ctl.spinAudioBitrate->value();
        if (ctl.spinSrtLatency)
            cfg.srtLatencyMs = std::clamp(ctl.spinSrtLatency->value(), 80, 2000);
        cfg.cloneToFile = ctl.chkLocalCopy->isChecked();
        cfg.cloneFilePath = ctl.editCopyPath->text().trimmed();
        cfg.advancedEnabled = ctl.groupAdvanced->isChecked();
        cfg.bitrateMode = ctl.comboRateControl->currentData().toString();
        cfg.encoderPreset = ctl.comboPreset->currentData().toString();
        cfg.encoderProfile = ctl.comboProfile->currentData().toString();
        cfg.encoderTune = ctl.comboTune->currentData().toString();
        cfg.keyframeIntervalSec = ctl.spinKeyframeSec->value();
        cfg.customParams = ctl.editCustomParams->text().trimmed();
        m_engine->setStreamConfig(s, cfg);
    }
}

void OutputSettingsDialog::onStartStopStreamClicked() {
    if (!m_engine)
        return;
    if (m_engine->isStreaming()) {
        const auto ans = QMessageBox::question(
            this,
            tr("Stop Live Stream"),
            tr("Are you sure you want to stop all active live streams?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans == QMessageBox::Yes) {
            m_engine->stopStreaming();
        }
    } else {
        onSaveStreamSettings();
        QString err;
        if (!m_engine->startStreaming(err)) {
            QMessageBox::warning(this, tr("Stream Error"), err);
        }
    }
    refreshActionButtons();
}

void OutputSettingsDialog::initExternalTab() {
    ui->comboExtSrtPreset->clear();
    for (const auto &sp : kExtSrtPresets) {
        ui->comboExtSrtPreset->addItem(QString::fromUtf8(sp.label), QString::fromLatin1(sp.id));
    }
    ui->comboExtSrtCodec->clear();
    ui->comboExtSrtCodec->addItems(BroadcastEngine::availableStreamVideoCodecs());
    ui->comboExtNdiFormat->addItem(tr("Follow System Format"), -1);
    for (int f = 0; f < 35; ++f) {
        const vF_Type fmt = static_cast<vF_Type>(f + 2);
        const videoProps p = getVideoProps(fmt);
        const int displayFps = static_cast<int>(p.fps * (p.interlaced ? 2 : 1));
        const QString fName = QString("%1x%2%3%4")
                                  .arg(p.width)
                                  .arg(p.height)
                                  .arg(p.interlaced ? QLatin1Char('i') : QLatin1Char('p'))
                                  .arg(displayFps);
        ui->comboExtNdiFormat->addItem(fName, f);
    }

    bool hasHardwareOut = false;
    if (m_engine) {
        for (int i = 0; i < m_engine->externalOutputCount(); ++i) {
            if (m_engine->externalOutputConfig(i).type == ExternalOutputType::Hardware) {
                hasHardwareOut = true;
                break;
            }
        }
    }
    if (hasHardwareOut) {
        populateExtDevices();
    } else {
        m_loadingExtUi = true;
        ui->comboExtDevice->clear();
        ui->comboExtDevice->addItem(tr("Click Refresh or Add Hardware Output"), -1);
        ui->comboExtChannel->clear();
        ui->comboExtFormat->clear();
        m_loadingExtUi = false;
    }

    populateExtDisplays();
    populateExtScopeSources();

    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this](QScreen *) {
        populateExtDisplays();
        updateExtOutputListLabels();
    });
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) {
        populateExtDisplays();
        updateExtOutputListLabels();
    });
    if (m_engine) {
        connect(m_engine, &BroadcastEngine::channelsChanged, this, [this]() {
            populateExtScopeSources();
            if (m_selectedExtIndex >= 0 && m_selectedExtIndex < m_engine->externalOutputCount()) {
                const auto &ec = m_engine->externalOutputConfig(m_selectedExtIndex);
                rebuildExtSourceCombo(ec.type, ec.outputBusIndex, ec.directChannelId);
            }
            updateExtOutputListLabels();
        });
    }

    connect(ui->btnAddExtOutput, &QPushButton::clicked, this, &OutputSettingsDialog::onAddExtOutputClicked);
    connect(ui->btnRemoveExtOutput, &QPushButton::clicked, this, &OutputSettingsDialog::onRemoveExtOutputClicked);
    connect(ui->btnStartStopSingleExt, &QPushButton::clicked, this, &OutputSettingsDialog::onStartStopSingleExtClicked);
    connect(ui->btnStartStopExt, &QPushButton::clicked, this, &OutputSettingsDialog::onStartStopExtClicked);
    connect(ui->listExtOutputs, &QListWidget::currentRowChanged, this, &OutputSettingsDialog::onExtOutputSelectionChanged);

    connect(ui->btnRefreshExtDevices, &QPushButton::clicked, this, &OutputSettingsDialog::populateExtDevices);
    connect(ui->btnRefreshExtDisplays, &QPushButton::clicked, this, &OutputSettingsDialog::populateExtDisplays);
    connect(ui->comboExtDevice, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        onExtDeviceChanged(idx);
        onExtSlotUiEdited();
    });
    connect(ui->comboExtChannel, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        onExtChannelChanged(idx);
        onExtSlotUiEdited();
    });

    connect(ui->chkExtSlotEnabled, &QCheckBox::toggled, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->editExtSlotLabel, &QLineEdit::editingFinished, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtOutputBus, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        updateExtSourceExtraVisibility();
        onExtSlotUiEdited();
    });
    connect(ui->comboExtMvLayout, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_engine)
            return;
        m_engine->setMultiviewOrientation(static_cast<MultiviewOrientation>(std::clamp(idx, 0, 3)));
        if (ui->comboMasterMvLayout && ui->comboMasterMvLayout->currentIndex() != idx) {
            ui->comboMasterMvLayout->blockSignals(true);
            ui->comboMasterMvLayout->setCurrentIndex(idx);
            ui->comboMasterMvLayout->blockSignals(false);
        }
    });
    connect(ui->comboExtFormat, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtKeying, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);

    connect(ui->comboExtDisplayScreen, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->chkExtDisplayFullscreen, &QCheckBox::toggled, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtScopeSource, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtScopeType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->spinExtScopeIntensity, QOverload<int>::of(&QSpinBox::valueChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->chkExtScopeGraticule, &QCheckBox::toggled, this, &OutputSettingsDialog::onExtSlotUiEdited);

    connect(ui->editExtNdiName, &QLineEdit::editingFinished, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtNdiColor, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtNdiFormat, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);

    connect(ui->editExtVtpName, &QLineEdit::editingFinished, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtVtpTransport, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtVtpAudio, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->spinExtVtpQuality, QOverload<int>::of(&QSpinBox::valueChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->chkExtVtpProxy, &QCheckBox::toggled, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->chkExtVtpAlpha, &QCheckBox::toggled, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->chkExtVtpFec, &QCheckBox::toggled, this, &OutputSettingsDialog::onExtSlotUiEdited);

    connect(ui->comboExtSrtPreset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int pIdx) {
        if (m_loadingExtUi || pIdx <= 0 || pIdx >= static_cast<int>(sizeof(kExtSrtPresets) / sizeof(kExtSrtPresets[0])))
            return;
        const auto &sp = kExtSrtPresets[pIdx];
        m_loadingExtUi = true;
        ui->comboExtSrtMode->setCurrentIndex(QLatin1String(sp.mode) == QLatin1String("listener") ? 0 : 1);
        ui->editExtSrtHost->setText(QString::fromLatin1(sp.host));
        ui->spinExtSrtPort->setValue(sp.port);
        m_loadingExtUi = false;
        onExtSlotUiEdited();
    });
    connect(ui->comboExtSrtMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int modeIdx) {
        if (!m_loadingExtUi && modeIdx == 0 && ui->editExtSrtHost->text().trimmed().isEmpty()) {
            ui->editExtSrtHost->setText(QStringLiteral("0.0.0.0"));
        }
        onExtSlotUiEdited();
    });
    connect(ui->editExtSrtHost, &QLineEdit::editingFinished, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->spinExtSrtPort, QOverload<int>::of(&QSpinBox::valueChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->spinExtSrtLatency, QOverload<int>::of(&QSpinBox::valueChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->comboExtSrtCodec, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->spinExtSrtVideoBitrate, QOverload<int>::of(&QSpinBox::valueChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->spinExtSrtAudioBitrate, QOverload<int>::of(&QSpinBox::valueChanged), this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->editExtSrtPassphrase, &QLineEdit::editingFinished, this, &OutputSettingsDialog::onExtSlotUiEdited);
    connect(ui->editExtSrtStreamId, &QLineEdit::editingFinished, this, &OutputSettingsDialog::onExtSlotUiEdited);

    ui->listExtOutputs->setIconSize(QSize(14, 14));
    rebuildExtOutputList(m_engine && m_engine->externalOutputCount() > 0 ? 0 : -1);
}

void OutputSettingsDialog::populateExtDevices() {
    m_extHwScanning = true;
    m_loadingExtUi = true;
    ui->comboExtDevice->blockSignals(true);
    ui->comboExtDevice->clear();
    ui->comboExtDevice->addItem(tr("Scanning Hardware SDI/HDMI Devices..."), -1);
    ui->comboExtDevice->blockSignals(false);
    ui->comboExtChannel->blockSignals(true);
    ui->comboExtChannel->clear();
    ui->comboExtChannel->blockSignals(false);
    ui->comboExtFormat->blockSignals(true);
    ui->comboExtFormat->clear();
    ui->comboExtFormat->blockSignals(false);
    m_loadingExtUi = false;

    const uint64_t token = ++(*m_extHwScanToken);
    const auto tokenPtr = m_extHwScanToken;
    const auto alive = m_alive;
    QPointer<OutputSettingsDialog> self(this);

    std::thread([self, alive, token, tokenPtr]() {
        std::vector<ProbedExtHwDevice> devices;
        LOutput probe;
        int totalCount = 0;
        probe.DeviceGetCount(totalCount);
        const int dlCount = std::max(0, totalCount - 2);
        for (int i = 0; i < dlCount; ++i) {
            if (!alive->load() || tokenPtr->load() != token)
                return;
            ProbedExtHwDevice dev;
            dev.index = i;
            std::string name, desc;
            probe.DeviceGetByIndex(i, name, desc);
            dev.name = QString::fromStdString(name);

            int chCount = 0;
            probe.DeviceChannelGetCount(i, chCount);
            for (int c = 0; c < chCount; ++c) {
                if (!alive->load() || tokenPtr->load() != token)
                    return;
                ProbedExtHwChannel ch;
                std::string cn, cd;
                probe.DeviceChannelGetByIndex(i, c, cn, cd);
                ch.name = QString::fromStdString(cn);

                int fmtCount = 0;
                probe.DeviceFormatVideoGetCount(i, c, fmtCount);
                for (int f = 0; f < fmtCount; ++f) {
                    std::string fn;
                    videoFormatProps vf;
                    probe.DeviceFormatVideoGetByIndex(i, c, f, fn, vf);
                    ch.formats.append(QString::fromStdString(fn));
                }
                dev.channels.push_back(std::move(ch));
            }
            devices.push_back(std::move(dev));
        }

        if (!alive->load() || tokenPtr->load() != token || !qApp)
            return;

        QMetaObject::invokeMethod(
            qApp,
            [self, alive, token, tokenPtr, devices = std::move(devices)]() mutable {
                if (!alive->load() || !self || tokenPtr->load() != token)
                    return;
                self->m_extHwScanning = false;
                self->m_extHwDevices = std::move(devices);
                self->m_loadingExtUi = true;
                self->ui->comboExtDevice->blockSignals(true);
                self->ui->comboExtDevice->clear();
                for (const auto &d : self->m_extHwDevices) {
                    self->ui->comboExtDevice->addItem(d.name, d.index);
                }
                if (self->ui->comboExtDevice->count() == 0) {
                    self->ui->comboExtDevice->addItem(
                        self->tr("No Hardware SDI/HDMI Device Detected"), -1);
                }
                self->ui->comboExtDevice->blockSignals(false);
                self->m_loadingExtUi = false;

                if (self->m_engine && self->m_selectedExtIndex >= 0 &&
                    self->m_selectedExtIndex < self->m_engine->externalOutputCount() &&
                    self->m_engine->externalOutputConfig(self->m_selectedExtIndex).type ==
                        ExternalOutputType::Hardware) {
                    self->loadExtSlotIntoUi(self->m_selectedExtIndex);
                } else {
                    self->onExtDeviceChanged(self->ui->comboExtDevice->currentIndex());
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

void OutputSettingsDialog::onExtDeviceChanged(int devIdx) {
    ui->comboExtChannel->blockSignals(true);
    ui->comboExtChannel->clear();
    const QVariant v = (devIdx >= 0) ? ui->comboExtDevice->itemData(devIdx) : QVariant();
    const int hwDev = v.isValid() ? v.toInt() : -1;
    if (hwDev >= 0) {
        for (const auto &d : m_extHwDevices) {
            if (d.index == hwDev) {
                for (const auto &ch : d.channels) {
                    ui->comboExtChannel->addItem(ch.name);
                }
                break;
            }
        }
    }
    ui->comboExtChannel->blockSignals(false);
    onExtChannelChanged(ui->comboExtChannel->currentIndex());
}

void OutputSettingsDialog::onExtChannelChanged(int chIdx) {
    ui->comboExtFormat->blockSignals(true);
    ui->comboExtFormat->clear();
    const QVariant v = ui->comboExtDevice->currentData();
    const int hwDev = v.isValid() ? v.toInt() : -1;
    if (hwDev >= 0 && chIdx >= 0) {
        for (const auto &d : m_extHwDevices) {
            if (d.index == hwDev) {
                if (static_cast<size_t>(chIdx) < d.channels.size()) {
                    ui->comboExtFormat->addItems(
                        d.channels[static_cast<size_t>(chIdx)].formats);
                }
                break;
            }
        }
    }
    ui->comboExtFormat->blockSignals(false);
}

void OutputSettingsDialog::populateExtDisplays() {
    m_loadingExtUi = true;
    const QString prevName = ui->comboExtDisplayScreen->currentData().toString();
    const int prevIdx = ui->comboExtDisplayScreen->currentIndex();

    ui->comboExtDisplayScreen->clear();
    const auto screens = DisplayOutputWindow::detectScreens();
    for (const auto &s : screens) {
        ui->comboExtDisplayScreen->addItem(s.label, s.name);
        ui->comboExtDisplayScreen->setItemData(ui->comboExtDisplayScreen->count() - 1, s.index, Qt::UserRole + 1);
    }
    if (ui->comboExtDisplayScreen->count() == 0) {
        ui->comboExtDisplayScreen->addItem(tr("Display 1 (Primary)"), QString());
        ui->comboExtDisplayScreen->setItemData(0, 0, Qt::UserRole + 1);
    }

    int targetIdx = prevName.isEmpty() ? -1 : ui->comboExtDisplayScreen->findData(prevName);
    if (targetIdx < 0 && prevIdx >= 0 && prevIdx < ui->comboExtDisplayScreen->count())
        targetIdx = prevIdx;
    if (targetIdx < 0)
        targetIdx = (ui->comboExtDisplayScreen->count() > 1) ? 1 : 0;
    ui->comboExtDisplayScreen->setCurrentIndex(targetIdx);
    m_loadingExtUi = false;
}

void OutputSettingsDialog::populateExtScopeSources() {
    m_loadingExtUi = true;
    const QString prevKey = ui->comboExtScopeSource->currentData().toString();
    ui->comboExtScopeSource->clear();
    ui->comboExtScopeSource->addItem(tr("Main Out (Output 1)"), QStringLiteral("__pgm__"));
    ui->comboExtScopeSource->addItem(tr("Output 2 (Aux 1)"), QStringLiteral("__out_1__"));
    ui->comboExtScopeSource->addItem(tr("Output 3 (Aux 2)"), QStringLiteral("__out_2__"));
    ui->comboExtScopeSource->addItem(tr("Output 4 (Aux 3)"), QStringLiteral("__out_3__"));
    ui->comboExtScopeSource->addItem(tr("Preview"), QStringLiteral("__pvw__"));

    if (m_engine) {
        for (const auto &ch : m_engine->channels()) {
            if (ch->hasVideo()) {
                ui->comboExtScopeSource->addItem(tr("Input: %1").arg(ch->name()), ch->id());
            }
        }
    }

    const int found = prevKey.isEmpty() ? 0 : ui->comboExtScopeSource->findData(prevKey);
    ui->comboExtScopeSource->setCurrentIndex(std::max(0, found));
    m_loadingExtUi = false;
}

void OutputSettingsDialog::rebuildExtSourceCombo(ExternalOutputType type, int busIdx, const QString &directChId) {
    const bool prevLock = m_loadingExtUi;
    m_loadingExtUi = true;
    ui->comboExtOutputBus->clear();

    ui->comboExtOutputBus->addItem(tr("Output 1 (Main)"), 0);
    ui->comboExtOutputBus->addItem(tr("Output 2 (Aux 1)"), 1);
    ui->comboExtOutputBus->addItem(tr("Output 3 (Aux 2)"), 2);
    ui->comboExtOutputBus->addItem(tr("Output 4 (Aux 3)"), 3);
    ui->comboExtOutputBus->addItem(tr("Multiview"), BroadcastEngine::EXT_BUS_MULTIVIEW);

    if (type == ExternalOutputType::Display) {
        ui->comboExtOutputBus->addItem(tr("Video Scopes"), BroadcastEngine::EXT_BUS_SCOPES);
        if (m_engine) {
            for (const auto &ch : m_engine->channels()) {
                if (ch->hasVideo()) {
                    ui->comboExtOutputBus->addItem(tr("Input: %1").arg(ch->name()),
                                                   QStringLiteral("ch:") + ch->id());
                }
            }
        }
    }

    int targetRow = -1;
    if (type == ExternalOutputType::Display && busIdx == BroadcastEngine::EXT_BUS_DIRECT_CHANNEL && !directChId.isEmpty()) {
        targetRow = ui->comboExtOutputBus->findData(QStringLiteral("ch:") + directChId);
    } else {
        targetRow = ui->comboExtOutputBus->findData(busIdx);
    }
    ui->comboExtOutputBus->setCurrentIndex(std::max(0, targetRow));
    m_loadingExtUi = prevLock;
}

void OutputSettingsDialog::updateExtSourceExtraVisibility() {
    const QVariant data = ui->comboExtOutputBus->currentData();
    const bool isBusInt = (data.typeId() == QMetaType::Int || data.canConvert<int>()) && !data.toString().startsWith(QLatin1String("ch:"));
    const int busVal = isBusInt ? data.toInt() : BroadcastEngine::EXT_BUS_DIRECT_CHANNEL;

    const bool isMultiview = (busVal == BroadcastEngine::EXT_BUS_MULTIVIEW);
    ui->lblExtMvLayout->setVisible(isMultiview);
    ui->comboExtMvLayout->setVisible(isMultiview);
    if (isMultiview && m_engine) {
        const int mvIdx = std::clamp(static_cast<int>(m_engine->multiviewOrientation()), 0, 3);
        ui->comboExtMvLayout->blockSignals(true);
        ui->comboExtMvLayout->setCurrentIndex(mvIdx);
        ui->comboExtMvLayout->blockSignals(false);
    }

    const bool isDisplayPage = (ui->stackExtTypeParams->currentIndex() == 4);
    const bool isScopes = isDisplayPage && (busVal == BroadcastEngine::EXT_BUS_SCOPES);
    ui->groupExtScope->setVisible(isScopes);
}

void OutputSettingsDialog::onAddExtOutputClicked() {
    if (!m_engine)
        return;

    QMenu menu(this);
    QAction *actDisp = menu.addAction(QIcon(QStringLiteral(":/icons/display.svg")),
                                      tr("Display Output (2nd / 3rd / 4th Monitor)"));
    QAction *actMv = menu.addAction(QIcon(QStringLiteral(":/icons/layers.svg")),
                                    tr("Multiview Output (Display)"));
    QAction *actScope = menu.addAction(QIcon(QStringLiteral(":/icons/scope.svg")),
                                       tr("Video Scopes (Display)"));
    menu.addSeparator();
    QAction *actHw = menu.addAction(QIcon(QStringLiteral(":/icons/video.svg")),
                                    tr("Hardware Device (SDI / HDMI)"));
    QAction *actNdi = menu.addAction(QIcon(QStringLiteral(":/icons/live.svg")),
                                     tr("NDI Output"));
    QAction *actVtp = menu.addAction(QIcon(QStringLiteral(":/icons/live.svg")),
                                     tr("VTP 2.0 Output"));
    QAction *actSrt = menu.addAction(QIcon(QStringLiteral(":/icons/stream.svg")),
                                     tr("SRT Output"));

    QAction *chosen = menu.exec(ui->btnAddExtOutput->mapToGlobal(QPoint(0, ui->btnAddExtOutput->height())));
    if (!chosen)
        return;

    if (m_selectedExtIndex >= 0) {
        saveExtSlotFromUi(m_selectedExtIndex);
    }

    const int nextNum = m_engine->externalOutputCount() + 1;
    ExternalOutputConfig cfg;
    cfg.enabled = true;
    cfg.outputBusIndex = 0;

    auto pickDefaultDisplay = [&cfg]() {
        const auto screens = DisplayOutputWindow::detectScreens();
        if (screens.size() > 1) {
            cfg.displayScreenIndex = screens.at(1).index;
            cfg.displayScreenName = screens.at(1).name;
        } else if (!screens.isEmpty()) {
            cfg.displayScreenIndex = screens.first().index;
            cfg.displayScreenName = screens.first().name;
        }
        cfg.displayFullscreen = true;
    };

    if (chosen == actDisp) {
        cfg.type = ExternalOutputType::Display;
        cfg.outputBusIndex = 0;
        pickDefaultDisplay();
    } else if (chosen == actMv) {
        cfg.type = ExternalOutputType::Display;
        cfg.outputBusIndex = BroadcastEngine::EXT_BUS_MULTIVIEW;
        cfg.label = tr("Multiview");
        pickDefaultDisplay();
    } else if (chosen == actScope) {
        cfg.type = ExternalOutputType::Display;
        cfg.outputBusIndex = BroadcastEngine::EXT_BUS_SCOPES;
        cfg.label = tr("Video Scopes");
        cfg.scopeSourceId = QStringLiteral("__pgm__");
        cfg.scopeType = 0;
        cfg.scopeIntensity = 120;
        cfg.scopeGraticule = true;
        pickDefaultDisplay();
    } else if (chosen == actHw) {
        if (ui->comboExtDevice->count() == 1 && ui->comboExtDevice->itemData(0).toInt() < 0) {
            populateExtDevices();
        }
        cfg.type = ExternalOutputType::Hardware;
        cfg.formatIndex = 0;
    } else if (chosen == actNdi) {
        cfg.type = ExternalOutputType::Ndi;
        cfg.streamName = QString("now2mix_ndi%1").arg(nextNum);
        cfg.formatIndex = -1;
    } else if (chosen == actVtp) {
        cfg.type = ExternalOutputType::Vtp;
        cfg.streamName = QString("now2mix_vtp%1").arg(nextNum);
        cfg.formatIndex = -1;
    } else if (chosen == actSrt) {
        cfg.type = ExternalOutputType::Srt;
        cfg.srtMode = QStringLiteral("listener");
        cfg.srtHost = QStringLiteral("0.0.0.0");
        cfg.srtPort = 9000 + m_engine->externalOutputCount();
        cfg.srtVideoCodec = BroadcastEngine::defaultStreamVideoCodec();
    }

    const int newIdx = m_engine->addExternalOutput(cfg);
    rebuildExtOutputList(newIdx);
    refreshActionButtons();
}

void OutputSettingsDialog::onRemoveExtOutputClicked() {
    if (!m_engine || m_selectedExtIndex < 0 || m_selectedExtIndex >= m_engine->externalOutputCount())
        return;

    const int idx = m_selectedExtIndex;
    if (m_engine->isExternalOutputSlotActive(idx)) {
        const auto ans = QMessageBox::question(
            this,
            tr("Remove Active Output"),
            tr("'%1' is currently active. Stop and remove this output?").arg(m_engine->externalOutputDisplayName(idx)),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans != QMessageBox::Yes)
            return;
    }

    m_selectedExtIndex = -1;
    m_engine->removeExternalOutput(idx);
    const int nextSel = std::min(idx, m_engine->externalOutputCount() - 1);
    rebuildExtOutputList(nextSel);
    refreshActionButtons();
}

void OutputSettingsDialog::rebuildExtOutputList(int selectIndex) {
    ui->listExtOutputs->blockSignals(true);
    ui->listExtOutputs->clear();

    const int count = m_engine ? m_engine->externalOutputCount() : 0;
    for (int i = 0; i < count; ++i) {
        ui->listExtOutputs->addItem(QString());
    }
    updateExtOutputListLabels();

    if (count > 0) {
        const int target = std::clamp(selectIndex < 0 ? 0 : selectIndex, 0, count - 1);
        ui->listExtOutputs->setCurrentRow(target);
        ui->listExtOutputs->blockSignals(false);
        onExtOutputSelectionChanged(target);
    } else {
        m_selectedExtIndex = -1;
        ui->listExtOutputs->blockSignals(false);
        ui->stackExtOutputEditor->setCurrentIndex(0);
        ui->btnRemoveExtOutput->setEnabled(false);
        ui->btnStartStopSingleExt->setEnabled(false);
    }
}

void OutputSettingsDialog::updateExtOutputListLabels() {
    if (!m_engine)
        return;
    const int count = m_engine->externalOutputCount();
    for (int i = 0; i < count && i < ui->listExtOutputs->count(); ++i) {
        const ExternalOutputConfig &ec = m_engine->externalOutputConfig(i);
        const bool running = m_engine->isExternalOutputSlotActive(i);
        const QString srcLabel = m_engine->externalOutputSourceLabel(i);
        const QString disp = m_engine->externalOutputDisplayName(i);
        const int ledState = running ? 4 : 2;
        QString text;
        if (running) {
            text = QString("%1 [%2]").arg(disp, srcLabel);
        } else if (ec.enabled) {
            text = QString("%1 [%2]").arg(disp, srcLabel);
        } else {
            text = QString("%1 (Disabled)").arg(disp);
        }
        if (QListWidgetItem *it = ui->listExtOutputs->item(i)) {
            if (it->text() != text)
                it->setText(text);
            if (it->data(Qt::UserRole + 1).toInt() != ledState + 1) {
                it->setIcon(makeSlotLedIcon(ledState));
                it->setData(Qt::UserRole + 1, ledState + 1);
            }
        }
    }
}

void OutputSettingsDialog::onExtOutputSelectionChanged(int row) {
    if (m_selectedExtIndex >= 0 && m_selectedExtIndex != row && m_engine &&
        m_selectedExtIndex < m_engine->externalOutputCount()) {
        saveExtSlotFromUi(m_selectedExtIndex);
    }

    if (!m_engine || row < 0 || row >= m_engine->externalOutputCount()) {
        m_selectedExtIndex = -1;
        ui->stackExtOutputEditor->setCurrentIndex(0);
        ui->btnRemoveExtOutput->setEnabled(false);
        ui->btnStartStopSingleExt->setEnabled(false);
        refreshActionButtons();
        return;
    }

    m_selectedExtIndex = row;
    ui->stackExtOutputEditor->setCurrentIndex(1);
    ui->btnRemoveExtOutput->setEnabled(true);
    ui->btnStartStopSingleExt->setEnabled(true);
    loadExtSlotIntoUi(row);
    refreshActionButtons();
}

void OutputSettingsDialog::loadExtSlotIntoUi(int index) {
    if (!m_engine || index < 0 || index >= m_engine->externalOutputCount())
        return;

    m_loadingExtUi = true;
    const ExternalOutputConfig &ec = m_engine->externalOutputConfig(index);

    ui->chkExtSlotEnabled->setChecked(ec.enabled);
    ui->editExtSlotLabel->setText(ec.label);
    rebuildExtSourceCombo(ec.type, ec.outputBusIndex, ec.directChannelId);

    switch (ec.type) {
        case ExternalOutputType::Hardware: {
            ui->lblExtSlotTypeBadge->setText(tr("HARDWARE SDI/HDMI"));
            ui->stackExtTypeParams->setCurrentIndex(0);
            const int dIdx = ui->comboExtDevice->findData(ec.deviceIndex);
            if (dIdx >= 0)
                ui->comboExtDevice->setCurrentIndex(dIdx);
            onExtDeviceChanged(ui->comboExtDevice->currentIndex());
            if (ec.channelIndex >= 0 && ec.channelIndex < ui->comboExtChannel->count())
                ui->comboExtChannel->setCurrentIndex(ec.channelIndex);
            onExtChannelChanged(ui->comboExtChannel->currentIndex());
            if (ec.formatIndex >= 0 && ec.formatIndex < ui->comboExtFormat->count())
                ui->comboExtFormat->setCurrentIndex(ec.formatIndex);

            static const QStringList kKeys = {
                QStringLiteral("none"), QStringLiteral("internal"),
                QStringLiteral("external"), QStringLiteral("fill"), QStringLiteral("key")
            };
            ui->comboExtKeying->setCurrentIndex(std::max(0, static_cast<int>(kKeys.indexOf(ec.keyingMode))));
            break;
        }
        case ExternalOutputType::Ndi: {
            ui->lblExtSlotTypeBadge->setText(tr("NDI OUTPUT"));
            ui->stackExtTypeParams->setCurrentIndex(1);
            ui->editExtNdiName->setText(ec.streamName);
            ui->comboExtNdiColor->setCurrentIndex(ec.ndiColorFormat == QLatin1String("BGRA") ? 1 : 0);
            const int fIdx = ui->comboExtNdiFormat->findData(ec.formatIndex);
            ui->comboExtNdiFormat->setCurrentIndex(fIdx >= 0 ? fIdx : 0);
            break;
        }
        case ExternalOutputType::Vtp: {
            ui->lblExtSlotTypeBadge->setText(tr("VTP 2.0 OUTPUT"));
            ui->stackExtTypeParams->setCurrentIndex(2);
            ui->editExtVtpName->setText(ec.streamName);
            ui->comboExtVtpTransport->setCurrentIndex(ec.vtpTransport == QLatin1String("udp") ? 1 : 0);
            ui->comboExtVtpAudio->setCurrentIndex(ec.vtpAudioCodec == QLatin1String("opus") ? 1 : 0);
            ui->spinExtVtpQuality->setValue(std::clamp(ec.vtpQuality, 10, 100));
            ui->chkExtVtpProxy->setChecked(ec.vtpProxy);
            ui->chkExtVtpAlpha->setChecked(ec.vtpAlpha);
            ui->chkExtVtpFec->setChecked(ec.vtpFec);
            break;
        }
        case ExternalOutputType::Srt: {
            ui->lblExtSlotTypeBadge->setText(tr("SRT OUTPUT"));
            ui->stackExtTypeParams->setCurrentIndex(3);
            int mIdx = 0;
            if (ec.srtMode == QLatin1String("caller"))
                mIdx = 1;
            else if (ec.srtMode == QLatin1String("rendezvous"))
                mIdx = 2;
            ui->comboExtSrtMode->setCurrentIndex(mIdx);
            ui->editExtSrtHost->setText(ec.srtHost);
            ui->spinExtSrtPort->setValue(std::clamp(ec.srtPort, 1, 65535));
            int presetIdx = 0;
            for (int p = 1; p < static_cast<int>(sizeof(kExtSrtPresets) / sizeof(kExtSrtPresets[0])); ++p) {
                if (ec.srtMode.compare(QLatin1String(kExtSrtPresets[p].mode), Qt::CaseInsensitive) == 0 &&
                    ec.srtHost.trimmed().compare(QLatin1String(kExtSrtPresets[p].host), Qt::CaseInsensitive) == 0 &&
                    ec.srtPort == kExtSrtPresets[p].port) {
                    presetIdx = p;
                    break;
                }
            }
            ui->comboExtSrtPreset->setCurrentIndex(presetIdx);
            ui->spinExtSrtLatency->setValue(std::clamp(ec.srtLatencyMs, 80, 2000));
            const int cIdx = ui->comboExtSrtCodec->findText(ec.srtVideoCodec, Qt::MatchFixedString);
            if (cIdx >= 0) {
                ui->comboExtSrtCodec->setCurrentIndex(cIdx);
            } else {
                const int defC = ui->comboExtSrtCodec->findText(BroadcastEngine::defaultStreamVideoCodec(), Qt::MatchFixedString);
                ui->comboExtSrtCodec->setCurrentIndex(defC >= 0 ? defC : 0);
            }
            ui->spinExtSrtVideoBitrate->setValue(std::max(500, ec.srtVideoBitrateKbps));
            ui->spinExtSrtAudioBitrate->setValue(std::clamp(ec.srtAudioBitrateKbps, 64, 320));
            ui->editExtSrtPassphrase->setText(ec.srtPassphrase);
            ui->editExtSrtStreamId->setText(ec.srtStreamId);
            break;
        }
        case ExternalOutputType::Display: {
            ui->lblExtSlotTypeBadge->setText(tr("MONITOR / DISPLAY OUTPUT"));
            ui->stackExtTypeParams->setCurrentIndex(4);
            populateExtDisplays();
            m_loadingExtUi = true;
            int sRow = ec.displayScreenName.trimmed().isEmpty()
                           ? -1
                           : ui->comboExtDisplayScreen->findData(ec.displayScreenName.trimmed());
            if (sRow < 0 && ec.displayScreenIndex >= 0 && ec.displayScreenIndex < ui->comboExtDisplayScreen->count())
                sRow = ec.displayScreenIndex;
            if (sRow < 0)
                sRow = (ui->comboExtDisplayScreen->count() > 1) ? 1 : 0;
            ui->comboExtDisplayScreen->setCurrentIndex(sRow);
            ui->chkExtDisplayFullscreen->setChecked(ec.displayFullscreen);

            populateExtScopeSources();
            m_loadingExtUi = true;
            const int scSrcIdx = ui->comboExtScopeSource->findData(ec.scopeSourceId);
            ui->comboExtScopeSource->setCurrentIndex(std::max(0, scSrcIdx));
            ui->comboExtScopeType->setCurrentIndex(std::clamp(ec.scopeType, 0, ui->comboExtScopeType->count() - 1));
            ui->spinExtScopeIntensity->setValue(std::clamp(ec.scopeIntensity, 20, 400));
            ui->chkExtScopeGraticule->setChecked(ec.scopeGraticule);
            break;
        }
    }
    updateExtSourceExtraVisibility();
    m_loadingExtUi = false;
}

void OutputSettingsDialog::saveExtSlotFromUi(int index) {
    if (m_loadingExtUi || !m_engine || index < 0 || index >= m_engine->externalOutputCount())
        return;

    ExternalOutputConfig cfg = m_engine->externalOutputConfig(index);
    cfg.enabled = ui->chkExtSlotEnabled->isChecked();
    cfg.label = ui->editExtSlotLabel->text().trimmed();

    const QVariant busVar = ui->comboExtOutputBus->currentData();
    const QString busStr = busVar.toString();
    if (busStr.startsWith(QLatin1String("ch:"))) {
        cfg.outputBusIndex = BroadcastEngine::EXT_BUS_DIRECT_CHANNEL;
        cfg.directChannelId = busStr.mid(3);
    } else {
        cfg.outputBusIndex = std::clamp(busVar.toInt(), 0, BroadcastEngine::EXT_BUS_SCOPES);
        cfg.directChannelId.clear();
    }

    switch (cfg.type) {
        case ExternalOutputType::Hardware: {
            static const QStringList kKeys = {
                QStringLiteral("none"), QStringLiteral("internal"),
                QStringLiteral("external"), QStringLiteral("fill"), QStringLiteral("key")
            };
            const int selDev = ui->comboExtDevice->currentData().toInt();
            if (!m_extHwScanning && selDev >= 0) {
                cfg.deviceIndex = selDev;
                cfg.channelIndex = std::max(0, ui->comboExtChannel->currentIndex());
                cfg.formatIndex = std::max(0, ui->comboExtFormat->currentIndex());
            }
            cfg.keyingMode = kKeys.value(ui->comboExtKeying->currentIndex(), QStringLiteral("none"));
            break;
        }
        case ExternalOutputType::Ndi: {
            cfg.streamName = ui->editExtNdiName->text().trimmed();
            cfg.ndiColorFormat = ui->comboExtNdiColor->currentIndex() == 1
                                     ? QStringLiteral("BGRA")
                                     : QStringLiteral("UYVY");
            cfg.formatIndex = ui->comboExtNdiFormat->currentData().toInt();
            break;
        }
        case ExternalOutputType::Vtp: {
            cfg.streamName = ui->editExtVtpName->text().trimmed();
            cfg.vtpTransport = ui->comboExtVtpTransport->currentIndex() == 1
                                   ? QStringLiteral("udp")
                                   : QStringLiteral("tcp");
            cfg.vtpAudioCodec = ui->comboExtVtpAudio->currentIndex() == 1
                                    ? QStringLiteral("opus")
                                    : QStringLiteral("pcm");
            cfg.vtpQuality = ui->spinExtVtpQuality->value();
            cfg.vtpProxy = ui->chkExtVtpProxy->isChecked();
            cfg.vtpAlpha = ui->chkExtVtpAlpha->isChecked();
            cfg.vtpFec = ui->chkExtVtpFec->isChecked();
            break;
        }
        case ExternalOutputType::Srt: {
            static const char *kModes[] = {"listener", "caller", "rendezvous"};
            cfg.srtMode = QString::fromLatin1(kModes[std::clamp(ui->comboExtSrtMode->currentIndex(), 0, 2)]);
            cfg.srtHost = ui->editExtSrtHost->text().trimmed();
            cfg.srtPort = ui->spinExtSrtPort->value();
            cfg.srtLatencyMs = ui->spinExtSrtLatency->value();
            cfg.srtVideoCodec = ui->comboExtSrtCodec->currentText();
            cfg.srtVideoBitrateKbps = ui->spinExtSrtVideoBitrate->value();
            cfg.srtAudioBitrateKbps = ui->spinExtSrtAudioBitrate->value();
            cfg.srtPassphrase = ui->editExtSrtPassphrase->text().trimmed();
            cfg.srtStreamId = ui->editExtSrtStreamId->text().trimmed();
            break;
        }
        case ExternalOutputType::Display: {
            cfg.displayScreenIndex = std::max(0, ui->comboExtDisplayScreen->currentIndex());
            cfg.displayScreenName = ui->comboExtDisplayScreen->currentData().toString();
            cfg.displayFullscreen = ui->chkExtDisplayFullscreen->isChecked();
            cfg.scopeSourceId = ui->comboExtScopeSource->currentData().toString();
            if (cfg.scopeSourceId.isEmpty())
                cfg.scopeSourceId = QStringLiteral("__pgm__");
            cfg.scopeType = std::clamp(ui->comboExtScopeType->currentIndex(), 0, 5);
            cfg.scopeIntensity = std::clamp(ui->spinExtScopeIntensity->value(), 20, 400);
            cfg.scopeGraticule = ui->chkExtScopeGraticule->isChecked();
            break;
        }
    }

    m_engine->updateExternalOutput(index, cfg);
    updateExtOutputListLabels();
}

void OutputSettingsDialog::onExtSlotUiEdited() {
    if (m_loadingExtUi || m_selectedExtIndex < 0)
        return;
    saveExtSlotFromUi(m_selectedExtIndex);
}

void OutputSettingsDialog::onStartStopSingleExtClicked() {
    if (!m_engine || m_selectedExtIndex < 0 || m_selectedExtIndex >= m_engine->externalOutputCount())
        return;

    const int idx = m_selectedExtIndex;
    saveExtSlotFromUi(idx);

    if (m_engine->isExternalOutputSlotActive(idx)) {
        const auto ans = QMessageBox::question(
            this,
            tr("Stop Output"),
            tr("Are you sure you want to stop '%1'?").arg(m_engine->externalOutputDisplayName(idx)),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans == QMessageBox::Yes) {
            m_engine->stopExternalOutputSlot(idx);
        }
    } else {
        QString err;
        if (!m_engine->startExternalOutputSlot(idx, err)) {
            QMessageBox::warning(this, tr("Output Error"), err);
        }
    }
    updateExtOutputListLabels();
    refreshActionButtons();
}

void OutputSettingsDialog::onStartStopExtClicked() {
    if (!m_engine)
        return;
    if (m_selectedExtIndex >= 0)
        saveExtSlotFromUi(m_selectedExtIndex);

    if (m_engine->isExternalOutputEnabled()) {
        const auto ans = QMessageBox::question(
            this,
            tr("Stop Outputs"),
            tr("Are you sure you want to stop all active outputs?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans == QMessageBox::Yes) {
            m_engine->stopAllExternalOutputs();
        }
    } else {
        QString err;
        if (!m_engine->startAllExternalOutputs(err)) {
            QMessageBox::warning(this, tr("Outputs"), err);
        }
    }
    updateExtOutputListLabels();
    refreshActionButtons();
}

void OutputSettingsDialog::refreshActionButtons() {
    if (!m_engine)
        return;

    const bool rec = m_engine->isRecording();
    ui->btnStartStopRec->setText(rec ? tr("Stop Recording") : tr("Start Recording"));
    ui->btnStartStopRec->setStyleSheet(rec ? "QPushButton { background-color: #b91c1c; color: #ffffff; font-weight: bold; }" : "");
    ui->btnSplitRecNow->setEnabled(rec);

    const bool str = m_engine->isStreaming();
    ui->btnStartStopStream->setText(str ? tr("Stop Stream") : tr("Start Stream"));
    ui->btnStartStopStream->setStyleSheet(str ? "QPushButton { background-color: #1d4ed8; color: #ffffff; font-weight: bold; }" : "");

    const bool ext = m_engine->isExternalOutputEnabled();
    ui->btnStartStopExt->setText(ext ? tr("Stop All Outputs") : tr("Start All Outputs"));
    ui->btnStartStopExt->setStyleSheet(ext ? "QPushButton { background-color: #15803d; color: #ffffff; font-weight: bold; }" : "");

    if (m_selectedExtIndex >= 0 && m_selectedExtIndex < m_engine->externalOutputCount()) {
        const bool slotLive = m_engine->isExternalOutputSlotActive(m_selectedExtIndex);
        ui->btnStartStopSingleExt->setEnabled(true);
        ui->btnStartStopSingleExt->setText(slotLive ? tr("Stop Output") : tr("Start Output"));
        ui->btnStartStopSingleExt->setStyleSheet(slotLive ? "QPushButton { background-color: #b91c1c; color: #ffffff; font-weight: bold; }" : "");
    } else {
        ui->btnStartStopSingleExt->setEnabled(false);
        ui->btnStartStopSingleExt->setText(tr("Start Output"));
        ui->btnStartStopSingleExt->setStyleSheet(QString());
    }
}

void OutputSettingsDialog::onStatsTick() {
    if (!m_engine)
        return;
    refreshActionButtons();
    updateRecorderTabTitles();
    updateStreamTabTitles();
    updateExtOutputListLabels();

    if (m_engine->isRecording()) {
        QStringList lines;
        for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
            if (!m_engine->isRecorderActive(r))
                continue;
            const LRecorder::Stats rs = m_engine->recordingStats(r);
            const double mb = static_cast<double>(rs.fileSizeBytes) / (1024.0 * 1024.0);
            const int totalSec = static_cast<int>(rs.durationWrittenMs / 1000.0);
            lines.append(
                QString("REC %1: %2   |   %3:%4   |   %5 MB   |   Drop: %6")
                    .arg(r + 1)
                    .arg(QFileInfo(m_engine->currentRecordingFile(r)).fileName())
                    .arg(totalSec / 60, 2, 10, QLatin1Char('0'))
                    .arg(totalSec % 60, 2, 10, QLatin1Char('0'))
                    .arg(mb, 0, 'f', 1)
                    .arg(rs.droppedFrames));
        }
        ui->lblRecStats->setText(lines.isEmpty() ? tr("Status: Recording") : lines.join(QLatin1Char('\n')));
    } else {
        int enabledCount = 0;
        for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
            if (m_engine->recordingConfig(r).enabled)
                ++enabledCount;
        }
        ui->lblRecStats->setText(tr("Status: Ready (%1 of 3 recorders active)").arg(enabledCount));
    }

    if (m_engine->isStreaming()) {
        QStringList lines;
        for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
            if (!m_engine->isStreamActive(s))
                continue;
            const LStream::Stats ss = m_engine->streamingStats(s);
            const StreamConfig &sc = m_engine->streamConfig(s);
            const StreamPlatformPreset *preset = findStreamPlatform(sc.platformId);
            const QString platName = preset ? QString::fromLatin1(preset->shortName) : QStringLiteral("Custom");
            const double sentMb = static_cast<double>(ss.totalBytesSent) / (1024.0 * 1024.0);
            lines.append(
                QString("%1 [%2]: %3 Mbps   |   Sent: %4 MB   |   Drop: %5")
                    .arg(m_engine->streamDisplayName(s))
                    .arg(platName)
                    .arg(ss.bitrateMbps, 0, 'f', 2)
                    .arg(sentMb, 0, 'f', 1)
                    .arg(ss.droppedFrames));
        }
        ui->lblStreamStats->setText(lines.isEmpty() ? tr("Stream Status: Live") : lines.join(QLatin1Char('\n')));
    } else {
        int enabledCount = 0;
        for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
            if (m_engine->streamConfig(s).enabled)
                ++enabledCount;
        }
        ui->lblStreamStats->setText(tr("Stream Status: Offline (%1 of 5 streams active)").arg(enabledCount));
    }

    if (m_engine->isExternalOutputEnabled()) {
        QStringList lines;
        for (int i = 0; i < m_engine->externalOutputCount(); ++i) {
            if (!m_engine->isExternalOutputSlotActive(i))
                continue;
            const QString st = m_engine->externalOutputLiveStatsText(i);
            if (!st.isEmpty())
                lines.append(st);
        }
        ui->lblExtStats->setText(lines.isEmpty() ? tr("Outputs: Active") : lines.join(QLatin1Char('\n')));
    } else {
        int enabledCount = 0;
        for (int i = 0; i < m_engine->externalOutputCount(); ++i) {
            if (m_engine->externalOutputConfig(i).enabled)
                ++enabledCount;
        }
        ui->lblExtStats->setText(
            tr("Outputs: Idle (%1 active of %2 configured)").arg(enabledCount).arg(m_engine->externalOutputCount()));
    }
}

void OutputSettingsDialog::initMultiviewTab() {
    if (!m_engine || !ui->comboMvLayout || !ui->comboMvOrientation)
        return;

    ui->comboMvLayout->blockSignals(true);
    ui->comboMvLayout->clear();
    ui->comboMvLayout->addItem(tr("Auto"), 0);
    ui->comboMvLayout->addItem(tr("4-View (PVW/PGM + 2)"), 1);
    ui->comboMvLayout->addItem(tr("10-View (PVW/PGM + 8)"), 2);
    ui->comboMvLayout->addItem(tr("20-View (PVW/PGM + 18)"), 3);
    ui->comboMvLayout->addItem(tr("34-View (PVW/PGM + 32)"), 4);
    const int layIdx = ui->comboMvLayout->findData(m_engine->multiviewBaseCount());
    ui->comboMvLayout->setCurrentIndex(layIdx >= 0 ? layIdx : 0);
    ui->comboMvLayout->blockSignals(false);

    ui->comboMvOrientation->blockSignals(true);
    ui->comboMvOrientation->clear();
    ui->comboMvOrientation->addItem(tr("PVW / PGM Top"), static_cast<int>(MultiviewOrientation::TOP));
    ui->comboMvOrientation->addItem(tr("PVW / PGM Bottom"), static_cast<int>(MultiviewOrientation::BOTTOM));
    ui->comboMvOrientation->addItem(tr("PVW / PGM Left"), static_cast<int>(MultiviewOrientation::LEFT));
    ui->comboMvOrientation->addItem(tr("PVW / PGM Right"), static_cast<int>(MultiviewOrientation::RIGHT));
    const int oriIdx = ui->comboMvOrientation->findData(static_cast<int>(m_engine->multiviewOrientation()));
    ui->comboMvOrientation->setCurrentIndex(oriIdx >= 0 ? oriIdx : 0);
    ui->comboMvOrientation->blockSignals(false);

    ui->btnMvSwapPvwPgm->blockSignals(true);
    ui->btnMvSwapPvwPgm->setChecked(m_engine->multiviewSwapPvwPgm());
    ui->btnMvSwapPvwPgm->blockSignals(false);

    connect(ui->comboMvLayout, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_engine)
            return;
        m_engine->setMultiviewBaseCount(ui->comboMvLayout->currentData().toInt());
        rebuildMultiviewCanvas();
    });

    connect(ui->comboMvOrientation, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_engine)
            return;
        const int ori = ui->comboMvOrientation->currentData().toInt();
        m_engine->setMultiviewOrientation(static_cast<MultiviewOrientation>(std::clamp(ori, 0, 3)));
        rebuildMultiviewCanvas();
    });

    connect(ui->btnMvSwapPvwPgm, &QPushButton::toggled, this, [this](bool checked) {
        if (!m_engine)
            return;
        m_engine->setMultiviewSwapPvwPgm(checked);
        rebuildMultiviewCanvas();
    });

    connect(ui->btnMvResetAuto, &QPushButton::clicked, this, [this]() {
        if (!m_engine)
            return;
        m_engine->resetMultiviewSlotsToAuto();
        rebuildMultiviewCanvas();
    });

    rebuildMultiviewCanvas();
}

void OutputSettingsDialog::rebuildMultiviewCanvas() {
    if (!m_engine || !ui->mvCanvasGrid)
        return;

    while (QLayoutItem *item = ui->mvCanvasGrid->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }

    int gridRows = 2;
    int gridCols = 4;
    m_engine->multiviewGridDimensions(gridRows, gridCols);
    const MultiviewOrientation ori = m_engine->multiviewOrientation();
    const bool swapped = m_engine->multiviewSwapPvwPgm();
    const bool horiz = (ori == MultiviewOrientation::TOP || ori == MultiviewOrientation::BOTTOM);

    const int totalRows = horiz ? (gridRows * 2) : gridRows;
    const int totalCols = horiz ? gridCols : (gridCols * 2);

    for (int r = 0; r < 16; ++r)
        ui->mvCanvasGrid->setRowStretch(r, 0);
    for (int c = 0; c < 16; ++c)
        ui->mvCanvasGrid->setColumnStretch(c, 0);
    for (int r = 0; r < totalRows; ++r)
        ui->mvCanvasGrid->setRowStretch(r, 1);
    for (int c = 0; c < totalCols; ++c)
        ui->mvCanvasGrid->setColumnStretch(c, 1);

    auto makeLargeMonitor = [this](const QString &title, bool isPgm) -> QPushButton * {
        auto *btn = new QPushButton(ui->frameMvCanvas);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        btn->setMinimumSize(60, 48);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setText(title + QStringLiteral("\n⇄"));
        const QString border = isPgm ? QStringLiteral("#dc2626") : QStringLiteral("#16a34a");
        const QString accent = isPgm ? QStringLiteral("#fca5a5") : QStringLiteral("#86efac");
        btn->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: #181c26; color: %1; border: 2px solid %2;"
            " border-radius: 5px; font-size: 13px; font-weight: bold; }"
            "QPushButton:hover { background-color: #202634; }").arg(accent, border));
        btn->setToolTip(tr("Click to swap Preview and Program"));
        connect(btn, &QPushButton::clicked, this, [this]() {
            ui->btnMvSwapPvwPgm->toggle();
        });
        return btn;
    };

    const QString firstTitle = swapped ? tr("Program") : tr("Preview");
    const bool firstIsPgm = swapped;
    const QString secondTitle = swapped ? tr("Preview") : tr("Program");
    const bool secondIsPgm = !swapped;

    int smallRowOffset = 0;
    int smallColOffset = 0;
    if (ori == MultiviewOrientation::TOP) {
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(firstTitle, firstIsPgm), 0, 0, gridRows, gridCols / 2);
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(secondTitle, secondIsPgm), 0, gridCols / 2, gridRows, gridCols / 2);
        smallRowOffset = gridRows;
    } else if (ori == MultiviewOrientation::BOTTOM) {
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(firstTitle, firstIsPgm), gridRows, 0, gridRows, gridCols / 2);
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(secondTitle, secondIsPgm), gridRows, gridCols / 2, gridRows, gridCols / 2);
    } else if (ori == MultiviewOrientation::LEFT) {
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(firstTitle, firstIsPgm), 0, 0, gridRows / 2, gridCols);
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(secondTitle, secondIsPgm), gridRows / 2, 0, gridRows / 2, gridCols);
        smallColOffset = gridCols;
    } else {
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(firstTitle, firstIsPgm), 0, gridCols, gridRows / 2, gridCols);
        ui->mvCanvasGrid->addWidget(makeLargeMonitor(secondTitle, secondIsPgm), gridRows / 2, gridCols, gridRows / 2, gridCols);
    }

    std::vector<ChannelStrip *> videoChannels;
    for (const auto &chPtr : m_engine->channels()) {
        if (chPtr && chPtr->hasVideo())
            videoChannels.push_back(chPtr.get());
    }

    const int maxSlots = gridRows * gridCols;
    const int fontSize = (maxSlots >= 32) ? 9 : (maxSlots >= 18 ? 10 : 11);

    for (int idx = 0; idx < maxSlots; ++idx) {
        const int r = idx / gridCols;
        const int c = idx % gridCols;
        const QString assigned = m_engine->multiviewSlotSource(idx);

        QString title;
        QString borderCol = QStringLiteral("#2c3344");
        QString textCol = QStringLiteral("#e2e8f0");

        if (assigned == QLatin1String("__none__")) {
            title = tr("Empty");
            textCol = QStringLiteral("#64748b");
        } else if (assigned == QLatin1String("__pvw__")) {
            title = tr("Preview");
            borderCol = QStringLiteral("#16a34a");
        } else if (assigned == QLatin1String("__pgm__")) {
            title = tr("Program");
            borderCol = QStringLiteral("#dc2626");
        } else if (assigned.startsWith(QLatin1String("__bus:"))) {
            const int busIdx = assigned.mid(6).toInt();
            title = (busIdx >= 0 && busIdx < BroadcastEngine::NUM_OUTPUT_BUSES)
                        ? m_engine->outputBusName(busIdx)
                        : tr("Output");
            borderCol = QStringLiteral("#0284c7");
        } else if (!assigned.isEmpty() && assigned != QLatin1String("__auto__")) {
            if (ChannelStrip *ch = m_engine->findChannel(assigned)) {
                title = ch->name();
                if (ch->id() == m_engine->programChannelId())
                    borderCol = QStringLiteral("#dc2626");
                else if (ch->id() == m_engine->previewChannelId())
                    borderCol = QStringLiteral("#16a34a");
            } else {
                title = tr("Missing");
                textCol = QStringLiteral("#64748b");
            }
        } else {
            if (idx < static_cast<int>(videoChannels.size())) {
                ChannelStrip *ch = videoChannels[idx];
                title = ch->name();
                if (ch->id() == m_engine->programChannelId())
                    borderCol = QStringLiteral("#dc2626");
                else if (ch->id() == m_engine->previewChannelId())
                    borderCol = QStringLiteral("#16a34a");
            } else {
                title = tr("Auto");
                textCol = QStringLiteral("#64748b");
            }
        }

        auto *tile = new QPushButton(ui->frameMvCanvas);
        tile->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        tile->setMinimumSize(44, (maxSlots >= 32) ? 28 : 38);
        tile->setCursor(Qt::PointingHandCursor);
        const QString shortTitle = (title.size() > 16) ? (title.left(15) + QStringLiteral("…")) : title;
        tile->setText(QString("%1. %2 ▾").arg(idx + 1).arg(shortTitle));
        tile->setToolTip(tr("Window %1: %2\nClick to change source").arg(idx + 1).arg(title));
        tile->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: #161a24; color: %1; border: 1px solid %2;"
            " border-radius: 4px; font-size: %3px; font-weight: bold; padding: 2px 4px; }"
            "QPushButton:hover { background-color: #212737; border-color: #38bdf8; }")
                                .arg(textCol, borderCol)
                                .arg(fontSize));

        connect(tile, &QPushButton::clicked, this, [this, idx, tile]() {
            openMultiviewSlotMenu(idx, tile);
        });

        ui->mvCanvasGrid->addWidget(tile, smallRowOffset + r, smallColOffset + c);
    }

    ui->lblMvHint->setText(
        tr("%1-View Layout (PVW + PGM + %2 Windows, %3x%4)  |  Click any window to assign source")
            .arg(maxSlots + 2)
            .arg(maxSlots)
            .arg(gridRows)
            .arg(gridCols));
}

void OutputSettingsDialog::openMultiviewSlotMenu(int slotIndex, QPushButton *anchorBtn) {
    if (!m_engine || !anchorBtn)
        return;

    const QString current = m_engine->multiviewSlotSource(slotIndex);
    QMenu menu(this);
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background-color: #181a20; border: 1px solid #3f4454; padding: 4px; color: #e4e4e7; font-size: 11px; }"
        "QMenu::item { padding: 5px 14px; border-radius: 3px; }"
        "QMenu::item:selected { background-color: #1d4ed8; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #2f3340; margin: 4px 6px; }"));

    auto addChoice = [&](const QString &label, const QString &value) {
        QAction *act = menu.addAction(label);
        act->setCheckable(true);
        const bool isAuto = (value.isEmpty() && (current.isEmpty() || current == QLatin1String("__auto__")));
        act->setChecked(isAuto || current == value);
        connect(act, &QAction::triggered, this, [this, slotIndex, value]() {
            if (!m_engine)
                return;
            m_engine->setMultiviewSlotSource(slotIndex, value);
            rebuildMultiviewCanvas();
        });
    };

    addChoice(tr("Auto (Default Order)"), QString());
    addChoice(tr("Empty (Black)"), QStringLiteral("__none__"));
    menu.addSeparator();

    addChoice(tr("Preview (PVW)"), QStringLiteral("__pvw__"));
    addChoice(tr("Program (PGM)"), QStringLiteral("__pgm__"));
    for (int b = 0; b < BroadcastEngine::NUM_OUTPUT_BUSES; ++b) {
        addChoice(m_engine->outputBusName(b), QStringLiteral("__bus:%1").arg(b));
    }

    bool addedChannelHeader = false;
    int chNum = 1;
    for (const auto &chPtr : m_engine->channels()) {
        if (!chPtr || !chPtr->hasVideo())
            continue;
        if (!addedChannelHeader) {
            menu.addSeparator();
            addedChannelHeader = true;
        }
        addChoice(QString("%1: %2").arg(chNum++).arg(chPtr->name()), chPtr->id());
    }

    menu.exec(anchorBtn->mapToGlobal(QPoint(0, anchorBtn->height())));
}
