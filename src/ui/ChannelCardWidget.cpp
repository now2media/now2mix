#include "ChannelCardWidget.h"
#include "BroadcastEngine.h"
#include "ChannelStrip.h"
#include "LPreview.h"
#include "ui_ChannelCardWidget.h"

#include <QAbstractButton>
#include <QChildEvent>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QTimer>

static inline void setCardStyleIfChanged(QWidget *w, const QString &qss) {
    if (w && w->styleSheet() != qss) {
        w->setStyleSheet(qss);
    }
}

ChannelCardWidget::ChannelCardWidget(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent)
    : QFrame(parent),
      ui(new Ui::ChannelCardWidget),
      m_engine(engine),
      m_strip(strip),
      m_channelId(strip ? strip->id() : QString()),
      m_preview(std::make_unique<LPreview>()) {
    ui->setupUi(this);

    m_ovButtons = {
        ui->btnOv1, ui->btnOv2, ui->btnOv3, ui->btnOv4,
        ui->btnOv5, ui->btnOv6, ui->btnOv7, ui->btnOv8
    };

    connect(ui->btnPreview, &QPushButton::clicked, this, [this]() {
        if (m_engine && !m_channelId.isEmpty()) {
            m_engine->setPreviewChannel(m_channelId);
        }
    });
    connect(ui->btnCut, &QPushButton::clicked, this, [this]() {
        if (m_engine && !m_channelId.isEmpty()) {
            m_engine->setProgramChannel(m_channelId);
        }
    });
    connect(ui->btnAuto, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty()) {
            emit autoTransitionRequested(m_channelId);
        }
    });
    connect(ui->btnAudioSettings, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty())
            emit audioSettingsRequested(m_channelId);
    });
    connect(ui->btnSettings, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty())
            emit settingsRequested(m_channelId);
    });
    connect(ui->btnRemove, &QPushButton::clicked, this, [this]() {
        const QString name = m_strip ? m_strip->name() : m_channelId;
        if (QMessageBox::question(this, tr("Remove Input"),
                                  tr("Remove '%1'?").arg(name),
                                  QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            emit removeRequested(m_channelId);
        }
    });

    // Overlay 1..8 toggles
    for (int i = 0; i < 8; ++i) {
        connect(m_ovButtons[i], &QPushButton::clicked, this, [this, i]() {
            onOverlayToggleClicked(i);
        });
        m_ovButtons[i]->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_ovButtons[i], &QWidget::customContextMenuRequested, this, [this, i](const QPoint &pos) {
            if (!m_engine || !m_ovButtons[i])
                return;
            const OverlaySlot &s = m_engine->overlaySlot(i);
            if (s.sourceId == m_channelId) {
                QMenu menu(this);
                QAction *act = menu.addAction(tr("Unassign Overlay %1").arg(i + 1));
                connect(act, &QAction::triggered, this, [this, i]() {
                    if (m_engine)
                        m_engine->unassignOverlay(i);
                });
                menu.exec(m_ovButtons[i]->mapToGlobal(pos));
            }
        });
    }

    // Media bar
    connect(ui->btnMediaPrev, &QPushButton::clicked, this, [this]() {
        if (m_strip) {
            m_strip->prevPlaylistItem();
            if (m_engine)
                m_engine->syncChannelAudioState(m_strip);
            refreshTransportButtons();
            refreshTelemetry();
        }
    });
    connect(ui->btnMediaPlay, &QPushButton::clicked, this, [this]() {
        if (m_strip) {
            m_strip->playMedia();
            if (m_engine)
                m_engine->syncChannelAudioState(m_strip);
            refreshTransportButtons();
            refreshTelemetry();
        }
    });
    connect(ui->btnMediaPause, &QPushButton::clicked, this, [this]() {
        if (m_strip) {
            if (m_strip->isMediaPaused())
                m_strip->playMedia();
            else
                m_strip->pauseMedia();
            if (m_engine)
                m_engine->syncChannelAudioState(m_strip);
            refreshTransportButtons();
            refreshTelemetry();
        }
    });
    connect(ui->btnMediaStop, &QPushButton::clicked, this, [this]() {
        if (m_strip) {
            m_strip->stopMedia();
            if (m_engine)
                m_engine->syncChannelAudioState(m_strip);
            refreshTransportButtons();
            refreshTelemetry();
        }
    });
    connect(ui->btnMediaNext, &QPushButton::clicked, this, [this]() {
        if (m_strip) {
            m_strip->nextPlaylistItem();
            if (m_engine)
                m_engine->syncChannelAudioState(m_strip);
            refreshTransportButtons();
            refreshTelemetry();
        }
    });
    connect(ui->btnMediaLoop, &QPushButton::toggled, this, [this](bool on) {
        if (m_strip)
            m_strip->setMediaLoop(on);
        setCardStyleIfChanged(
            ui->btnMediaLoop,
            on ? QStringLiteral("QPushButton { background-color: #1d4ed8; border-color: #60a5fa; }")
               : QString());
    });
    connect(ui->btnPlaylistEdit, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty())
            emit playlistEditRequested(m_channelId);
    });

    // GFX bar
    connect(ui->btnGfxIn, &QPushButton::clicked, this, [this]() {
        if (m_strip)
            m_strip->playGfxIn();
    });
    connect(ui->btnGfxOut, &QPushButton::clicked, this, [this]() {
        if (m_strip)
            m_strip->playGfxOut();
    });
    connect(ui->btnGfxLoad, &QPushButton::clicked, this, &ChannelCardWidget::onLoadGfxClicked);
    connect(ui->btnGfxEdit, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty())
            emit gfxEditRequested(m_channelId);
    });

    // Scene bar
    connect(ui->btnSceneEditLayers, &QPushButton::clicked, this, [this]() {
        if (!m_channelId.isEmpty())
            emit sceneLayersRequested(m_channelId);
    });

    ui->videoContainer->setCursor(Qt::PointingHandCursor);
    installPreviewClickFilters(this);

    refreshState();
    QTimer::singleShot(30, this, &ChannelCardWidget::initPreview);
}

ChannelCardWidget::~ChannelCardWidget() {
    detachPreview();
    delete ui;
}

void ChannelCardWidget::detachPreview() {
    m_detached = true;
    m_strip = nullptr;
    m_boundObject = nullptr;
    if (m_preview) {
        m_preview->previewObject(nullptr);
        m_preview->clear();
        m_preview.reset();
    }
}

void ChannelCardWidget::initPreview() {
    if (m_detached || m_previewReady || !m_preview || !m_strip)
        return;
    m_previewReady = true;
    m_preview->setProps("ui_framework", "qt");
    m_preview->setProps("maintain_ar", "true");
    m_preview->setProps("audio_monitor_mode", "broadcast_pairs");
    m_preview->setProps("audio_meter", m_strip->hasAudio() ? "true" : "false");
    const bool soloHere = m_engine && (m_engine->soloPreviewChannelId() == m_channelId);
    m_preview->previewEnable(ui->videoContainer, soloHere, true);
    installPreviewClickFilters(ui->videoContainer);
    m_boundObject = m_strip->outputObject();
    m_preview->previewObject(m_boundObject);
    if (m_strip->isMediaPaused()) {
        m_strip->refreshPausedPreviewFrame();
    }
}

void ChannelCardWidget::selectIntoPreview() {
    if (!m_detached && m_engine && m_strip && m_strip->hasVideo() && !m_channelId.isEmpty()) {
        if (m_engine->previewChannelId() != m_channelId) {
            m_engine->setPreviewChannel(m_channelId);
        }
    }
}

void ChannelCardWidget::installPreviewClickFilters(QWidget *root) {
    if (!root)
        return;
    if (!qobject_cast<QAbstractButton *>(root)) {
        root->removeEventFilter(this);
        root->installEventFilter(this);
        if (root == ui->videoContainer || ui->videoContainer->isAncestorOf(root)) {
            root->setCursor(Qt::PointingHandCursor);
        }
    }
    const auto children = root->findChildren<QWidget *>();
    for (QWidget *child : children) {
        if (!child || qobject_cast<QAbstractButton *>(child))
            continue;
        child->removeEventFilter(this);
        child->installEventFilter(this);
        if (child == ui->videoContainer || ui->videoContainer->isAncestorOf(child)) {
            child->setCursor(Qt::PointingHandCursor);
        }
    }
}

void ChannelCardWidget::mousePressEvent(QMouseEvent *event) {
    if (event && event->button() == Qt::LeftButton) {
        selectIntoPreview();
    }
    QFrame::mousePressEvent(event);
}

bool ChannelCardWidget::eventFilter(QObject *watched, QEvent *event) {
    if (!event)
        return QFrame::eventFilter(watched, event);

    if (event->type() == QEvent::ChildAdded) {
        auto *ce = static_cast<QChildEvent *>(event);
        if (QWidget *cw = qobject_cast<QWidget *>(ce->child())) {
            installPreviewClickFilters(cw);
        }
    } else if (event->type() == QEvent::MouseButtonPress) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton) {
            QObject *cur = watched;
            bool insideButton = false;
            while (cur && cur != this) {
                if (qobject_cast<QAbstractButton *>(cur)) {
                    insideButton = true;
                    break;
                }
                cur = cur->parent();
            }
            if (!insideButton) {
                selectIntoPreview();
            }
        }
    }
    return QFrame::eventFilter(watched, event);
}

void ChannelCardWidget::setPreviewAudioEnabled(bool enabled) {
    if (!m_detached && m_preview && m_previewReady) {
        m_preview->setAudio(enabled);
    }
}

void ChannelCardWidget::rebindPreviewSource() {
    if (m_detached || !m_preview || !m_previewReady || !m_strip)
        return;
    m_preview->setProps("audio_meter", m_strip->hasAudio() ? "true" : "false");
    LObject *nextObj = m_strip->outputObject();
    if (nextObj != m_boundObject) {
        m_boundObject = nextObj;
        m_preview->previewObject(m_boundObject);
        if (m_strip->isMediaPaused()) {
            m_strip->refreshPausedPreviewFrame();
        }
    }
}

void ChannelCardWidget::refreshOverlayButtons() {
    if (!m_engine)
        return;

    const int ownedSlot = m_engine->findOverlayForChannel(m_channelId);

    for (int i = 0; i < 8; ++i) {
        QPushButton *btn = m_ovButtons[i];
        if (!btn)
            continue;
        const OverlaySlot &s = m_engine->overlaySlot(i);
        const bool assignedHere = (s.sourceId == m_channelId);
        const bool activeHere = assignedHere && m_engine->isOverlayActive(i);
        const bool outPendingHere = assignedHere && m_engine->isOverlayOutPending(i);
        const bool occupiedByOther = !s.sourceId.isEmpty() && !assignedHere;
        const bool lockedToOtherSlot = (ownedSlot >= 0 && ownedSlot != i);
        const bool canInteract = !occupiedByOther && !lockedToOtherSlot;

        if (btn->isEnabled() != canInteract) {
            btn->setEnabled(canInteract);
        }

        if (btn->isChecked() != activeHere) {
            btn->blockSignals(true);
            btn->setChecked(activeHere);
            btn->blockSignals(false);
        }

        if (activeHere) {
            setCardStyleIfChanged(btn, QStringLiteral("QPushButton { background-color: #dc2626; color: #ffffff; font-weight: bold; font-size: 10px; border: 1px solid #f87171; }"));
        } else if (outPendingHere) {
            setCardStyleIfChanged(btn, QStringLiteral("QPushButton { background-color: #b45309; color: #fef3c7; font-weight: bold; font-size: 10px; border: 1px solid #f59e0b; }"));
        } else if (assignedHere) {
            setCardStyleIfChanged(btn, QStringLiteral("QPushButton { background-color: #1e3a8a; color: #dbeafe; font-weight: bold; font-size: 10px; border: 1px solid #3b82f6; }"));
        } else if (!canInteract) {
            setCardStyleIfChanged(btn, QStringLiteral("QPushButton { background-color: #111319; color: #474c5c; font-size: 10px; border: 1px solid #1e222d; }"));
        } else {
            setCardStyleIfChanged(btn, QStringLiteral("QPushButton { background-color: #1b1e28; color: #9da3b4; font-size: 10px; border: 1px solid #2d3242; } QPushButton:hover { background-color: #262b38; color: #ffffff; border-color: #4b5369; }"));
        }
    }
}

void ChannelCardWidget::refreshState() {
    if (m_detached || !m_strip || !m_engine)
        return;

    if (ui->lblChannelName->text() != m_strip->name())
        ui->lblChannelName->setText(m_strip->name());
    ui->lblChannelName->setToolTip(m_strip->sourceSummaryText());
    if (ui->lblTypeBadge->text() != m_strip->typeBadgeText())
        ui->lblTypeBadge->setText(m_strip->typeBadgeText());

    const bool controllable = m_strip->isMediaControllable();
    const bool isList = m_strip->isPlaylist();
    const bool isGfx = m_strip->isGfx();
    const bool isScene = m_strip->isScene();
    const bool showLiveInfo = !controllable && !isGfx && !isScene;
    const bool overlayAllowed = m_strip->canOverlay();

    ui->mediaBarWidget->setVisible(controllable);
    ui->btnMediaPrev->setVisible(isList);
    ui->btnMediaNext->setVisible(isList);
    ui->btnPlaylistEdit->setVisible(isList);
    ui->gfxBarWidget->setVisible(isGfx);
    ui->sceneBarWidget->setVisible(isScene);
    ui->liveInfoBarWidget->setVisible(showLiveInfo);
    ui->btnAudioSettings->setVisible(m_strip->hasAudio());
    ui->overlayRowWidget->setVisible(overlayAllowed);
    ui->overlaySpacerWidget->setVisible(!overlayAllowed);

    if (showLiveInfo) {
        ui->lblLiveInfo->setText(m_strip->sourceSummaryText());
    }

    if (isScene) {
        setCardStyleIfChanged(ui->lblTypeBadge,
            QStringLiteral("background-color: #3b1978; color: #ede9fe; border: 1px solid #6d28d9; border-radius: 3px; padding: 0px 5px; font-size: 9px; font-weight: bold;"));
    } else if (isGfx) {
        setCardStyleIfChanged(ui->lblTypeBadge,
            QStringLiteral("background-color: #154559; color: #cffafe; border: 1px solid #0891b2; border-radius: 3px; padding: 0px 5px; font-size: 9px; font-weight: bold;"));
    } else {
        setCardStyleIfChanged(ui->lblTypeBadge,
            QStringLiteral("background-color: #1f2330; color: #9da3b4; border: 1px solid #32384a; border-radius: 3px; padding: 0px 5px; font-size: 9px; font-weight: bold;"));
    }

    if (width() != 272 || height() != 262) {
        setFixedSize(272, 262);
    }

    if (controllable) {
        if (ui->btnMediaLoop->isChecked() != m_strip->isMediaLoop()) {
            ui->btnMediaLoop->blockSignals(true);
            ui->btnMediaLoop->setChecked(m_strip->isMediaLoop());
            ui->btnMediaLoop->blockSignals(false);
        }
        setCardStyleIfChanged(
            ui->btnMediaLoop,
            m_strip->isMediaLoop() ? QStringLiteral("QPushButton { background-color: #1d4ed8; border-color: #60a5fa; }") : QString());
        refreshTransportButtons();
    }
    if (isGfx) {
        const GfxSequenceData &gd = m_strip->gfxData();
        ui->lblGfxStatus->setText(gd.isLoaded() ? gd.name() : tr("Empty"));
        ui->lblGfxStatus->setToolTip(gd.isLoaded() ? gd.filePath() : tr("Empty GFX (Click Load to choose a .gfxs file)"));
    }
    if (isScene) {
        ui->lblSceneInfo->setText(tr("%1 Layers  •  Alpha").arg(m_strip->subLayers().size()));
    }

    const bool onPgm = (m_engine->programChannelId() == m_channelId);
    const bool onPvw = (m_engine->previewChannelId() == m_channelId);

    QString borderColor = QStringLiteral("#2a2f3d");
    QString bgColor = QStringLiteral("#151821");
    if (onPgm) {
        borderColor = QStringLiteral("#dc2626");
        bgColor = QStringLiteral("#231217");
    } else if (onPvw) {
        borderColor = QStringLiteral("#16a34a");
        bgColor = QStringLiteral("#112118");
    }

    setCardStyleIfChanged(
        this,
        QString("QFrame#ChannelCardWidget { background-color: %1; border: 2px solid %2; border-radius: 6px; }")
            .arg(bgColor, borderColor));

    setCardStyleIfChanged(
        ui->btnPreview,
        onPvw ? QStringLiteral("QPushButton { background-color: #16a34a; color: #ffffff; border: 1px solid #4ade80; font-weight: bold; font-size: 10px; }")
              : QStringLiteral("QPushButton { background-color: #1e222e; color: #cbd5e1; border: 1px solid #313748; font-size: 10px; font-weight: bold; } QPushButton:hover { background-color: #14532d; border-color: #22c55e; color: #ffffff; }"));
    setCardStyleIfChanged(
        ui->btnCut,
        onPgm ? QStringLiteral("QPushButton { background-color: #dc2626; color: #ffffff; border: 1px solid #f87171; font-weight: bold; font-size: 10px; }")
              : QStringLiteral("QPushButton { background-color: #1e222e; color: #cbd5e1; border: 1px solid #313748; font-size: 10px; font-weight: bold; } QPushButton:hover { background-color: #9a3412; border-color: #f59e0b; color: #ffffff; }"));
    setCardStyleIfChanged(
        ui->btnAuto,
        QStringLiteral("QPushButton { background-color: #1e222e; color: #cbd5e1; border: 1px solid #313748; font-size: 10px; font-weight: bold; } QPushButton:hover { background-color: #166534; border-color: #4ade80; color: #ffffff; }"));

    refreshOverlayButtons();
}

void ChannelCardWidget::refreshTransportButtons() {
    if (m_detached || !m_strip || !m_strip->isMediaControllable())
        return;

    const bool playing = m_strip->isMediaPlaying();
    const bool paused = m_strip->isMediaPaused();
    const bool stopped = m_strip->isMediaStopped();
    if (playing != m_lastMediaPlaying) {
        m_lastMediaPlaying = playing;
        if (m_engine) {
            m_engine->syncChannelAudioState(m_strip);
        }
    }

    setCardStyleIfChanged(
        ui->btnMediaPlay,
        playing ? QStringLiteral("QPushButton { background-color: #15803d; border: 1px solid #4ade80; }")
                : QString());
    setCardStyleIfChanged(
        ui->btnMediaPause,
        paused ? QStringLiteral("QPushButton { background-color: #d97706; border: 1px solid #fbbf24; }")
               : QString());
    setCardStyleIfChanged(
        ui->btnMediaStop,
        stopped ? QStringLiteral("QPushButton { background-color: #3f3f46; border: 1px solid #a1a1aa; }")
                : QString());
}

void ChannelCardWidget::refreshTelemetry() {
    if (m_detached || !m_strip)
        return;
    if (m_strip->isMediaControllable()) {
        refreshTransportButtons();
        const QString t = m_strip->mediaTimeStatus();
        if (!t.isEmpty() && ui->lblMediaTime->text() != t)
            ui->lblMediaTime->setText(t);
    }
}

void ChannelCardWidget::onLoadGfxClicked() {
    if (m_detached || !m_strip)
        return;

    QString startDir = QCoreApplication::applicationDirPath() + QStringLiteral("/templates/gfx");
    if (!QDir(startDir).exists()) {
        startDir = QDir::currentPath() + QStringLiteral("/templates/gfx");
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Load GFX Sequence"),
        startDir,
        tr("GFX Sequences (*.gfxs *.n2gfxs);;All Files (*.*)"));
    if (!path.isEmpty() && m_strip->loadGfxFile(path)) {
        refreshState();
    }
}

void ChannelCardWidget::onOverlayToggleClicked(int overlayIndex) {
    if (!m_engine || m_channelId.isEmpty() || overlayIndex < 0 || overlayIndex >= BroadcastEngine::MAX_OVERLAYS)
        return;

    const OverlaySlot &s = m_engine->overlaySlot(overlayIndex);
    const bool assignedHere = (s.sourceId == m_channelId);
    const bool activeHere = assignedHere && m_engine->isOverlayActive(overlayIndex);
    const bool outPendingHere = assignedHere && m_engine->isOverlayOutPending(overlayIndex);

    if (activeHere || outPendingHere) {
        // Play OUT/fade then unassign
        m_engine->setOverlayOnAir(overlayIndex, false, true, true);
    } else if (assignedHere) {
        // Assigned but inactive: unassign slot
        m_engine->unassignOverlay(overlayIndex);
        refreshOverlayButtons();
    } else {
        const int ownedSlot = m_engine->findOverlayForChannel(m_channelId);
        if (!s.sourceId.isEmpty() || (ownedSlot >= 0 && ownedSlot != overlayIndex)) {
            refreshOverlayButtons();
            return;
        }
        m_engine->assignOverlay(overlayIndex, m_channelId, QString(), m_engine->overlayDurationMs());
        m_engine->setOverlayOnAir(overlayIndex, true, true, false);
    }
}
