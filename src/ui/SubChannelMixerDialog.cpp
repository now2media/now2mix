#include "SubChannelMixerDialog.h"
#include "BroadcastEngine.h"
#include "ChannelStrip.h"
#include "LAudioMixer.h"
#include "SoundcraftFaderWell.h"
#include "ui_SubChannelMixerDialog.h"

#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QSpacerItem>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace {

static const char *kPopupCapOff =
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

static const char *kPopupCapRed =
    "QPushButton {"
    " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
    " stop:0 rgba(255, 80, 80, 255),"
    " stop:0.5 rgba(210, 0, 0, 255),"
    " stop:1 rgba(60, 0, 0, 255));"
    " border-top: 2px solid #ff8080;"
    " border-left: 2px solid #cc0000;"
    " border-right: 2px solid #990000;"
    " border-bottom: 2px solid #990000;"
    " border-radius: 3px;"
    " color: #FFFFFF;"
    " font-size: 9px; font-weight: bold; padding: 0px;"
    "}";

static const char *kPopupCapGreen =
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

static inline void applyPopupStyle(QWidget *w, const char *qss) {
    if (w && w->styleSheet() != QLatin1String(qss))
        w->setStyleSheet(QString::fromLatin1(qss));
}

} // namespace

SubChannelMixerDialog::SubChannelMixerDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent)
    : QDialog(parent),
      ui(new Ui::SubChannelMixerDialog),
      m_engine(engine),
      m_strip(strip),
      m_channelId(strip ? strip->id() : QString()),
      m_meterTimer(new QTimer(this)) {
    ui->setupUi(this);
    setSizeGripEnabled(false);
    setWindowFlag(Qt::MSWindowsFixedSizeDialogHint, true);

    if (m_strip) {
        setWindowTitle(tr("Sub-Channel Mixer - %1").arg(m_strip->name()));
        ui->lblPopupTitle->setText(QString("INPUT CHANNELS - %1").arg(m_strip->name()));
    }

    if (m_engine) {
        connect(m_engine, &BroadcastEngine::audioRoutingChanged, this, [this](const QString &cid) {
            if (!m_updatingFromUi && cid == m_channelId) {
                syncControls();
            }
        });
        connect(m_engine, &BroadcastEngine::masterAudioChannelsChanged, this, [this](int) {
            if (!m_updatingFromUi) {
                syncControls();
            }
        });
    }

    rebuildSubStrips();
    syncControls();

    connect(m_meterTimer, &QTimer::timeout, this, &SubChannelMixerDialog::onMeterTick);
    m_meterTimer->start(80);
}

SubChannelMixerDialog::~SubChannelMixerDialog() {
    if (m_meterTimer)
        m_meterTimer->stop();
    delete ui;
}

void SubChannelMixerDialog::rebuildSubStrips() {
    for (QFrame *box : m_pairBoxes) {
        if (box) {
            box->hide();
            ui->stripsRackLayout->removeWidget(box);
            box->deleteLater();
        }
    }
    m_pairBoxes.clear();
    m_pairLinkButtons.clear();
    m_subStrips.clear();

    if (m_trailingSpacer) {
        ui->stripsRackLayout->removeItem(m_trailingSpacer);
        delete m_trailingSpacer;
        m_trailingSpacer = nullptr;
    }

    if (!m_engine)
        return;
    m_strip = m_engine->findChannel(m_channelId);
    if (!m_strip)
        return;

    const int masterCh = std::clamp(m_engine->masterAudioChannels(), 2, 16);
    const int nCh = std::clamp(m_strip->audioChannelCount(), 2, 16);
    m_builtChCount = nCh;
    m_builtMasterCh = masterCh;

    const int nPairs = std::max(1, (nCh + 1) / 2);
    const bool twoOutSubCols = (masterCh > 8);
    const int stripW = twoOutSubCols ? 142 : 122;

    m_pairLinkButtons.resize(static_cast<size_t>(nPairs), nullptr);
    m_subStrips.resize(static_cast<size_t>(nCh));

    for (int p = 0; p < nPairs; ++p) {
        const int chA = 2 * p;
        const int chB = chA + 1;

        auto *pairBox = new QFrame(ui->stripsScrollContents);
        pairBox->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        pairBox->setStyleSheet("QFrame { background-color: #171920; border: 1px solid #2d313d; border-radius: 4px; }");
        auto *pairV = new QVBoxLayout(pairBox);
        pairV->setContentsMargins(5, 5, 5, 5);
        pairV->setSpacing(5);

        auto *btnLink = new QPushButton(pairBox);
        btnLink->setCheckable(true);
        btnLink->setFixedHeight(20);
        btnLink->setToolTip(tr("Link / Unlink Faders for Channels %1-%2").arg(chA + 1).arg(chB + 1));
        connect(btnLink, &QPushButton::toggled, this, [this, p](bool linked) {
            if (!m_engine)
                return;
            m_updatingFromUi = true;
            m_engine->setSourcePairLinked(m_channelId, p, linked);
            m_updatingFromUi = false;
            syncControls();
            emit mixerModified();
        });
        pairV->addWidget(btnLink);
        m_pairLinkButtons[static_cast<size_t>(p)] = btnLink;

        auto *colsRow = new QHBoxLayout();
        colsRow->setContentsMargins(0, 0, 0, 0);
        colsRow->setSpacing(5);

        for (int offset = 0; offset < 2; ++offset) {
            const int c = chA + offset;
            if (c >= nCh)
                break;

            auto *stripCard = new QFrame(pairBox);
            stripCard->setFixedWidth(stripW);
            stripCard->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
            stripCard->setStyleSheet(
                "QFrame { background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #23262f, stop:0.5 #1b1d24, stop:1 #171920);"
                " border: 1px solid #353946; border-radius: 4px; }");

            auto *cardV = new QVBoxLayout(stripCard);
            cardV->setContentsMargins(5, 5, 5, 0);
            cardV->setSpacing(4);

            const int initGain = m_strip->sourceChannelGain(c);
            auto *lblDb = new QLabel(SoundcraftFaderWell::formatGainDb(initGain), stripCard);
            lblDb->setFixedHeight(22);
            lblDb->setAlignment(Qt::AlignCenter);
            lblDb->setStyleSheet(
                "QLabel { background-color: #070b10; border: 1px solid #1e3a4c; border-radius: 3px;"
                " color: #22d3ee; font-family: monospace; font-size: 11px; font-weight: bold; }");
            cardV->addWidget(lblDb);

            SubStripUi sUi;
            sUi.lblDb = lblDb;

            auto *bodyRow = new QHBoxLayout();
            bodyRow->setContentsMargins(0, 0, 0, 0);
            bodyRow->setSpacing(3);

            auto *well = new SoundcraftFaderWell(false, false, stripCard);
            well->setValue(initGain);
            well->setOnValueChanged([this, c](int val) {
                if (!m_engine || !m_strip)
                    return;
                m_updatingFromUi = true;
                m_engine->setSourceChannelGain(m_channelId, c, val);
                m_updatingFromUi = false;
                if (c < static_cast<int>(m_subStrips.size()) && m_subStrips[c].lblDb)
                    m_subStrips[c].lblDb->setText(SoundcraftFaderWell::formatGainDb(val));
                if (m_strip->isPairLinked(c / 2)) {
                    const int partner = c ^ 1;
                    if (partner >= 0 && partner < static_cast<int>(m_subStrips.size())) {
                        if (m_subStrips[partner].faderWell)
                            m_subStrips[partner].faderWell->setValue(val);
                        if (m_subStrips[partner].lblDb)
                            m_subStrips[partner].lblDb->setText(SoundcraftFaderWell::formatGainDb(val));
                    }
                }
                emit mixerModified();
            });
            bodyRow->addWidget(well, 1);
            sUi.faderWell = well;

            auto *routeCol = new QVBoxLayout();
            routeCol->setContentsMargins(0, 4, 0, 0);
            routeCol->setSpacing(4);
            routeCol->setAlignment(Qt::AlignTop);

            auto *btnMain = new QPushButton(QStringLiteral("M"), stripCard);
            btnMain->setCheckable(true);
            btnMain->setFixedSize(22, 22);
            btnMain->setToolTip(tr("Send Ch %1 -> Main Bus (1-2)").arg(c + 1));
            connect(btnMain, &QPushButton::toggled, this, [this, c](bool on) {
                if (m_engine) {
                    m_updatingFromUi = true;
                    m_engine->setSourceMainPairRoute(m_channelId, c, on);
                    m_updatingFromUi = false;
                    refreshButtonStyles();
                    emit mixerModified();
                }
            });
            routeCol->addWidget(btnMain);
            routeCol->addSpacing(2);
            sUi.btnMainRoute = btnMain;

            std::vector<QPushButton *> outBtns(static_cast<size_t>(masterCh), nullptr);
            if (twoOutSubCols) {
                auto *grid = new QGridLayout();
                grid->setContentsMargins(0, 0, 0, 0);
                grid->setHorizontalSpacing(2);
                grid->setVerticalSpacing(3);
                for (int d = 0; d < masterCh; ++d) {
                    auto *b = new QPushButton(QString::number(d + 1), stripCard);
                    b->setCheckable(true);
                    b->setFixedSize(20, 20);
                    b->setToolTip(tr("Send Ch %1 -> Main Out %2").arg(c + 1).arg(d + 1));
                    connect(b, &QPushButton::toggled, this, [this, c, d](bool on) {
                        if (m_engine) {
                            m_updatingFromUi = true;
                            m_engine->setSourceAudioRoute(m_channelId, c, d, on);
                            m_updatingFromUi = false;
                            refreshButtonStyles();
                            emit mixerModified();
                        }
                    });
                    outBtns[static_cast<size_t>(d)] = b;
                    grid->addWidget(b, d % 8, d / 8);
                }
                routeCol->addLayout(grid);
            } else {
                for (int d = 0; d < masterCh; ++d) {
                    auto *b = new QPushButton(QString::number(d + 1), stripCard);
                    b->setCheckable(true);
                    b->setFixedSize(22, 22);
                    b->setToolTip(tr("Send Ch %1 -> Main Out %2").arg(c + 1).arg(d + 1));
                    connect(b, &QPushButton::toggled, this, [this, c, d](bool on) {
                        if (m_engine) {
                            m_updatingFromUi = true;
                            m_engine->setSourceAudioRoute(m_channelId, c, d, on);
                            m_updatingFromUi = false;
                            refreshButtonStyles();
                            emit mixerModified();
                        }
                    });
                    outBtns[static_cast<size_t>(d)] = b;
                    routeCol->addWidget(b);
                }
            }
            sUi.outButtons = std::move(outBtns);
            bodyRow->addLayout(routeCol);
            cardV->addLayout(bodyRow, 1);

            const QString scribbleText = QString("CH %1").arg(c + 1, 2, 10, QLatin1Char('0'));
            auto *lblBottom = new QLabel(scribbleText, stripCard);
            lblBottom->setFixedHeight(22);
            lblBottom->setAlignment(Qt::AlignCenter);
            lblBottom->setStyleSheet(
                "QLabel { background-color: #13151b; border: none; border-top: 2px solid #f59e0b;"
                " border-bottom-left-radius: 3px; border-bottom-right-radius: 3px;"
                " color: #f4f4f5; font-size: 10px; font-weight: bold; }");
            cardV->addWidget(lblBottom);

            m_subStrips[static_cast<size_t>(c)] = std::move(sUi);
            colsRow->addWidget(stripCard);
        }

        pairV->addLayout(colsRow, 1);
        ui->stripsRackLayout->addWidget(pairBox);
        m_pairBoxes.push_back(pairBox);
    }

    m_trailingSpacer = new QSpacerItem(10, 10, QSizePolicy::Expanding, QSizePolicy::Minimum);
    ui->stripsRackLayout->addItem(m_trailingSpacer);

    const int pairBoxW = stripW * 2 + 17;
    const int contentW = nPairs * pairBoxW + (nPairs - 1) * 6 + 34;
    QScreen *scr = screen() ? screen() : QGuiApplication::primaryScreen();
    const int maxScreenW = scr ? std::max(400, scr->availableGeometry().width() - 40) : 1860;
    const int fixedDialogW = std::clamp(contentW, 300, maxScreenW);
    const int fixedDialogH = 470;
    setFixedSize(fixedDialogW, fixedDialogH);
}

void SubChannelMixerDialog::syncControls() {
    if (!m_engine)
        return;
    m_strip = m_engine->findChannel(m_channelId);
    if (!m_strip) {
        close();
        return;
    }

    ui->lblPopupTitle->setText(QString("INPUT CHANNELS - %1").arg(m_strip->name()));

    const int masterCh = std::clamp(m_engine->masterAudioChannels(), 2, 16);
    const int wantCh = std::clamp(m_strip->audioChannelCount(), 2, 16);
    if (wantCh != m_builtChCount || masterCh != m_builtMasterCh) {
        rebuildSubStrips();
    }

    for (size_t c = 0; c < m_subStrips.size(); ++c) {
        const int ch = static_cast<int>(c);
        const int g = m_strip->sourceChannelGain(ch);
        if (m_subStrips[c].faderWell)
            m_subStrips[c].faderWell->setValue(g);
        if (m_subStrips[c].lblDb)
            m_subStrips[c].lblDb->setText(SoundcraftFaderWell::formatGainDb(g));
    }

    refreshButtonStyles();
}

void SubChannelMixerDialog::refreshButtonStyles() {
    if (!m_engine || !m_strip)
        return;

    for (size_t p = 0; p < m_pairLinkButtons.size(); ++p) {
        QPushButton *pb = m_pairLinkButtons[p];
        if (!pb)
            continue;
        const int chA = static_cast<int>(2 * p) + 1;
        const int chB = chA + 1;
        const bool linked = m_strip->isPairLinked(static_cast<int>(p));
        if (pb->isChecked() != linked) {
            pb->blockSignals(true);
            pb->setChecked(linked);
            pb->blockSignals(false);
        }
        const QString txt = linked ? QString("LINK %1-%2").arg(chA).arg(chB)
                                   : QString("%1 | %2").arg(chA).arg(chB);
        if (pb->text() != txt)
            pb->setText(txt);
        applyPopupStyle(pb, linked ? kPopupCapGreen : kPopupCapOff);
    }

    for (size_t c = 0; c < m_subStrips.size(); ++c) {
        const int ch = static_cast<int>(c);
        if (QPushButton *bMain = m_subStrips[c].btnMainRoute) {
            const bool on = m_strip->channelMainSend(ch);
            if (bMain->isChecked() != on) {
                bMain->blockSignals(true);
                bMain->setChecked(on);
                bMain->blockSignals(false);
            }
            applyPopupStyle(bMain, on ? kPopupCapRed : kPopupCapOff);
        }
        for (size_t d = 0; d < m_subStrips[c].outButtons.size(); ++d) {
            QPushButton *bo = m_subStrips[c].outButtons[d];
            if (!bo)
                continue;
            const bool routed = m_strip->hasAudioRoute(ch, static_cast<int>(d));
            if (bo->isChecked() != routed) {
                bo->blockSignals(true);
                bo->setChecked(routed);
                bo->blockSignals(false);
            }
            applyPopupStyle(bo, routed ? kPopupCapGreen : kPopupCapOff);
        }
    }
}

void SubChannelMixerDialog::onMeterTick() {
    if (!m_engine || !isVisible())
        return;

    m_strip = m_engine->findChannel(m_channelId);
    LAudioMixer *mixer = m_engine->mainAudioMixer();
    if (!m_strip || !mixer)
        return;

    const std::string sid = m_channelId.toStdString();
    const bool stripAudible = m_engine->isChannelAudibleOnMain(m_strip);
    const int masterCh = std::clamp(m_engine->masterAudioChannels(), 2, 16);

    for (size_t c = 0; c < m_subStrips.size(); ++c) {
        if (!m_subStrips[c].faderWell)
            continue;
        const int ch = static_cast<int>(c);
        const float faderScale = static_cast<float>(m_strip->sourceChannelGain(ch)) / 100.0f;
        const float lv = std::clamp(mixer->getChannelLevel(sid, ch) * faderScale, 0.0f, 1.0f);
        const bool live = stripAudible &&
                          !m_strip->sourceChannelMuted(ch) &&
                          m_strip->hasAnyRouteForSource(ch, masterCh);
        m_subStrips[c].faderWell->setLevels(lv, lv, live);
    }
}
