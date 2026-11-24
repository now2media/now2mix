#include "AudioStripWidget.h"
#include "BroadcastEngine.h"
#include "ChannelStrip.h"
#include "LAudioMixer.h"
#include "SoundcraftFaderWell.h"
#include "ui_AudioStripWidget.h"

#include <QFontMetrics>
#include <QPushButton>
#include <algorithm>

static const char *kIconToolDark =
    "QPushButton { background-color: #272a34; color: #e4e4e7; border: 1px solid #3f4454; border-radius: 3px; padding: 0px; }"
    "QPushButton:hover { background-color: #363a48; border-color: #71717a; }";

static const char *kCapOffSilver =
    "QPushButton {"
    " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
    " stop:0 rgba(255, 255, 255, 255),"
    " stop:0.6 rgba(215, 215, 215, 255),"
    " stop:1 rgba(140, 140, 140, 255));"
    " border-top: 2px solid #ffffff;"
    " border-left: 2px solid #c0c0c0;"
    " border-right: 2px solid #a0a0a0;"
    " border-bottom: 2px solid #a0a0a0;"
    " border-radius: 3px;"
    " color: #1a1a1a;"
    " font-size: 9px; font-weight: bold; padding: 0px;"
    "}";

static const char *kCapLitGreen =
    "QPushButton {"
    " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
    " stop:0 rgba(100, 255, 100, 255),"
    " stop:0.5 rgba(0, 190, 0, 255),"
    " stop:1 rgba(0, 50, 0, 255));"
    " border-top: 2px solid #99ff99;"
    " border-left: 2px solid #00cc00;"
    " border-right: 2px solid #009900;"
    " border-bottom: 2px solid #009900;"
    " border-radius: 3px;"
    " color: #111111;"
    " font-size: 9px; font-weight: bold; padding: 0px;"
    "}";

static const char *kCapLitBlue =
    "QPushButton {"
    " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
    " stop:0 rgba(110, 195, 255, 255),"
    " stop:0.5 rgba(0, 115, 230, 255),"
    " stop:1 rgba(0, 35, 95, 255));"
    " border-top: 2px solid #99d6ff;"
    " border-left: 2px solid #0088ee;"
    " border-right: 2px solid #0066bb;"
    " border-bottom: 2px solid #0066bb;"
    " border-radius: 3px;"
    " color: #FFFFFF;"
    " font-size: 9px; font-weight: bold; padding: 0px;"
    "}";

static inline void setStyleIfChanged(QWidget *w, const char *qss) {
    if (w && w->styleSheet() != QLatin1String(qss))
        w->setStyleSheet(QString::fromLatin1(qss));
}

AudioStripWidget::AudioStripWidget(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent)
    : QFrame(parent),
      ui(new Ui::AudioStripWidget),
      m_engine(engine),
      m_strip(strip),
      m_channelId(strip ? strip->id() : QString()) {
    ui->setupUi(this);

    m_faderWell = new SoundcraftFaderWell(true, false, ui->faderWellHost);
    m_faderWell->setOnValueChanged([this](int val) {
        ui->lblDbReadout->setText(SoundcraftFaderWell::formatGainDb(val));
        if (m_engine) {
            m_engine->setChannelGain(m_channelId, val);
        }
    });
    ui->faderWellHostLayout->addWidget(m_faderWell);

    connect(ui->btnAudioSettings, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty())
            emit audioSettingsRequested(m_channelId);
    });
    connect(ui->btnExpandChannels, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty())
            emit subMixerRequested(m_channelId);
    });
    connect(ui->btnModeApv, &QPushButton::clicked, this, [this]() {
        if (m_engine && m_strip) {
            const AudioActiveMode next = (m_strip->audioMode() == AudioActiveMode::Apv)
                                             ? AudioActiveMode::Off
                                             : AudioActiveMode::Apv;
            m_engine->setChannelAudioMode(m_channelId, next);
            syncFromStrip();
        }
    });
    connect(ui->btnModeOn, &QPushButton::clicked, this, [this]() {
        if (m_engine && m_strip) {
            const AudioActiveMode next = (m_strip->audioMode() == AudioActiveMode::On)
                                             ? AudioActiveMode::Off
                                             : AudioActiveMode::On;
            m_engine->setChannelAudioMode(m_channelId, next);
            syncFromStrip();
        }
    });
    connect(ui->btnPvw, &QPushButton::clicked, this, [this]() {
        if (m_engine) {
            m_engine->toggleChannelAudioPreview(m_channelId);
        }
    });

    syncFromStrip();
}

AudioStripWidget::~AudioStripWidget() {
    delete ui;
}

void AudioStripWidget::syncFromStrip() {
    if (!m_strip)
        return;

    const int nCh = std::clamp(m_strip->audioChannelCount(), 2, 16);
    int stripW = 114;
    if (nCh > 8)
        stripW = 160;
    else if (nCh > 6)
        stripW = 142;
    else if (nCh > 4)
        stripW = 134;
    else if (nCh > 2)
        stripW = 122;
    if (width() != stripW) {
        setFixedWidth(stripW);
    }
    if (m_faderWell) {
        m_faderWell->setChannelCount(nCh);
    }

    const QString meta = QString("%1 CH").arg(nCh);
    if (ui->lblChannelMeta->text() != meta)
        ui->lblChannelMeta->setText(meta);

    const QFontMetrics fm(ui->lblStripName->font());
    const QString elided = fm.elidedText(m_strip->name().toUpper(), Qt::ElideRight, std::max(80, stripW - 12));
    if (ui->lblStripName->text() != elided)
        ui->lblStripName->setText(elided);
    ui->lblStripName->setToolTip(QString("%1 (%2 ch)").arg(m_strip->name()).arg(nCh));

    const int g = m_strip->userGain();
    if (m_faderWell)
        m_faderWell->setValue(g);
    const QString dbStr = SoundcraftFaderWell::formatGainDb(g);
    if (ui->lblDbReadout->text() != dbStr)
        ui->lblDbReadout->setText(dbStr);

    const AudioActiveMode mode = m_strip->audioMode();
    if (ui->btnModeApv->isChecked() != (mode == AudioActiveMode::Apv)) {
        ui->btnModeApv->blockSignals(true);
        ui->btnModeApv->setChecked(mode == AudioActiveMode::Apv);
        ui->btnModeApv->blockSignals(false);
    }
    if (ui->btnModeOn->isChecked() != (mode == AudioActiveMode::On)) {
        ui->btnModeOn->blockSignals(true);
        ui->btnModeOn->setChecked(mode == AudioActiveMode::On);
        ui->btnModeOn->blockSignals(false);
    }

    const bool soloHere = m_engine && (m_engine->soloPreviewChannelId() == m_channelId);
    if (ui->btnPvw->isChecked() != soloHere) {
        ui->btnPvw->blockSignals(true);
        ui->btnPvw->setChecked(soloHere);
        ui->btnPvw->blockSignals(false);
    }

    applyButtonAndTallyStyles();
}

void AudioStripWidget::applyButtonAndTallyStyles() {
    if (!m_strip)
        return;

    setStyleIfChanged(ui->btnAudioSettings, kIconToolDark);
    setStyleIfChanged(ui->btnExpandChannels, kIconToolDark);

    const AudioActiveMode mode = m_strip->audioMode();
    setStyleIfChanged(ui->btnModeApv, mode == AudioActiveMode::Apv ? kCapLitBlue : kCapOffSilver);
    setStyleIfChanged(ui->btnModeOn, mode == AudioActiveMode::On ? kCapLitGreen : kCapOffSilver);
    setStyleIfChanged(ui->btnPvw, ui->btnPvw->isChecked() ? kCapLitBlue : kCapOffSilver);

    const bool onPgm = m_engine && (m_engine->programChannelId() == m_channelId);
    const bool onPvw = m_engine && (m_engine->previewChannelId() == m_channelId);

    static const char *kScribblePgm =
        "QFrame#scribbleFrame {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 80, 80, 255),"
        " stop:0.5 rgba(210, 0, 0, 255),"
        " stop:1 rgba(60, 0, 0, 255));"
        " border-top: 2px solid #ff8080;"
        " border-left: 2px solid #cc0000;"
        " border-right: 2px solid #990000;"
        " border-bottom: 2px solid #990000;"
        " border-radius: 3px;"
        "}";
    static const char *kScribblePvw =
        "QFrame#scribbleFrame {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
        " stop:0 rgba(100, 255, 100, 255),"
        " stop:0.5 rgba(0, 190, 0, 255),"
        " stop:1 rgba(0, 50, 0, 255));"
        " border-top: 2px solid #99ff99;"
        " border-left: 2px solid #00cc00;"
        " border-right: 2px solid #009900;"
        " border-bottom: 2px solid #009900;"
        " border-radius: 3px;"
        "}";
    static const char *kScribbleOff =
        "QFrame#scribbleFrame {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 255, 255, 255),"
        " stop:0.6 rgba(215, 215, 215, 255),"
        " stop:1 rgba(140, 140, 140, 255));"
        " border-top: 2px solid #ffffff;"
        " border-left: 2px solid #c0c0c0;"
        " border-right: 2px solid #a0a0a0;"
        " border-bottom: 2px solid #a0a0a0;"
        " border-radius: 3px;"
        "}";

    static const char *kLabelLight =
        "color: #ffffff; font-size: 10px; font-weight: bold; background: transparent; border: none;";
    static const char *kLabelDark =
        "color: #1a1a1a; font-size: 10px; font-weight: bold; background: transparent; border: none;";

    setStyleIfChanged(ui->scribbleFrame, onPgm ? kScribblePgm : (onPvw ? kScribblePvw : kScribbleOff));
    setStyleIfChanged(ui->lblStripName, onPgm ? kLabelLight : kLabelDark);
}

void AudioStripWidget::updateLevels() {
    if (!m_engine || !m_strip || !m_faderWell || m_channelId.isEmpty())
        return;

    LAudioMixer *mixer = m_engine->mainAudioMixer();
    if (!mixer)
        return;

    const std::string sid = m_channelId.toStdString();
    const int nCh = std::clamp(m_strip->audioChannelCount(), 2, 16);
    const int masterCh = std::clamp(m_engine->masterAudioChannels(), 2, 16);
    const bool stripAudible = m_engine->isChannelAudibleOnMain(m_strip);

    float levels[16] = {0.0f};
    bool liveMask[16] = {false};
    for (int c = 0; c < nCh && c < 16; ++c) {
        const bool chMuted = m_strip->sourceChannelMuted(c);
        const bool chRouted = m_strip->hasAnyRouteForSource(c, masterCh);
        liveMask[c] = stripAudible && !chMuted && chRouted;
        if (!chMuted) {
            const float chScale = static_cast<float>(m_strip->sourceChannelGain(c)) / 100.0f;
            levels[c] = std::clamp(mixer->getChannelLevel(sid, c) * chScale, 0.0f, 1.0f);
        }
    }

    m_faderWell->setMultiLevels(levels, liveMask, nCh);
}
