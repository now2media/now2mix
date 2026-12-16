#include "ChannelCardWidget.h"
#include "BroadcastEngine.h"
#include "ChannelStrip.h"
#include "LPreview.h"
#include "ui_ChannelCardWidget.h"

#include <QAbstractButton>
#include <QApplication>
#include <QChildEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPixmap>
#include <QTimer>

#include <algorithm>
#include <cmath>

static constexpr const char *kChannelDragMime = "application/x-now2mix-channel";

static int projectPreviewFps(const BroadcastEngine *engine) {
  if (!engine)
    return 50;
  const videoFormatProps &vf = engine->videoFormat();
  double fps = vf.fps > 0.0 ? vf.fps : getVideoProps(vf.setVideoFormat).fps;
  return std::clamp(static_cast<int>(std::lround(fps > 0.0 ? fps : 50.0)), 1, 240);
}

static inline void setCardStyleIfChanged(QWidget *w, const QString &qss) {
  if (w && w->styleSheet() != qss) {
    w->setStyleSheet(qss);
  }
}

ChannelCardWidget::ChannelCardWidget(BroadcastEngine *engine,
                                     ChannelStrip *strip, QWidget *parent)
    : QFrame(parent), ui(new Ui::ChannelCardWidget), m_engine(engine),
      m_strip(strip), m_channelId(strip ? strip->id() : QString()),
      m_preview(std::make_unique<LPreview>()) {
  ui->setupUi(this);
  setFrameShape(QFrame::NoFrame);

  m_ovButtons = {ui->btnOv1, ui->btnOv2, ui->btnOv3, ui->btnOv4,
                 ui->btnOv5, ui->btnOv6, ui->btnOv7, ui->btnOv8};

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
  connect(ui->btnAudioMute, &QPushButton::clicked, this, [this]() {
    if (m_detached || !m_engine || !m_strip || m_channelId.isEmpty() ||
        !m_strip->hasAudio()) {
      return;
    }
    const AudioActiveMode cur = m_strip->audioMode();
    if (cur != AudioActiveMode::Off) {
      m_lastActiveAudioMode = static_cast<int>(cur);
      m_engine->setChannelAudioMode(m_channelId, AudioActiveMode::Off);
    } else {
      AudioActiveMode target =
          m_strip->isAudioOnly() ? AudioActiveMode::On : AudioActiveMode::Apv;
      if (m_lastActiveAudioMode == static_cast<int>(AudioActiveMode::On)) {
        target = AudioActiveMode::On;
      } else if (m_lastActiveAudioMode ==
                 static_cast<int>(AudioActiveMode::Apv)) {
        target = AudioActiveMode::Apv;
      }
      m_engine->setChannelAudioMode(m_channelId, target);
    }
    refreshAudioMuteButton();
  });
  connect(ui->btnRemove, &QPushButton::clicked, this, [this]() {
    if (m_engine &&
        (m_engine->isChannelOnAir(m_channelId) ||
         m_engine->isChannelLockedByAnySequence(m_channelId) ||
         (!m_engine->activeSequenceId().isEmpty() &&
          m_engine->isSequenceLocked(m_engine->activeSequenceId())))) {
      return;
    }
    const QString name = m_strip ? m_strip->name() : m_channelId;
    if (QMessageBox::question(
            this, tr("Remove Input"), tr("Remove '%1'?").arg(name),
            QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
      emit removeRequested(m_channelId);
    }
  });
  connect(ui->btnMinimize, &QPushButton::clicked, this, [this]() {
    if (m_strip) {
      m_strip->setCardMinimized(true);
      emit cardLayoutStateChanged();
    }
  });
  connect(ui->btnCardMenu, &QPushButton::clicked, this, [this]() {
    if (ui->btnCardMenu) {
      openCardContextMenu(
          ui->btnCardMenu->mapToGlobal(QPoint(0, ui->btnCardMenu->height())));
    }
  });
  setContextMenuPolicy(Qt::CustomContextMenu);
  connect(this, &QWidget::customContextMenuRequested, this,
          [this](const QPoint &pos) { openCardContextMenu(mapToGlobal(pos)); });

  // Overlay 1..8 toggles
  for (int i = 0; i < 8; ++i) {
    connect(m_ovButtons[i], &QPushButton::clicked, this,
            [this, i]() { onOverlayToggleClicked(i); });
    m_ovButtons[i]->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_ovButtons[i], &QWidget::customContextMenuRequested, this,
            [this, i](const QPoint &pos) {
              if (!m_engine || !m_ovButtons[i])
                return;
              const OverlaySlot &s = m_engine->overlaySlot(i);
              if (s.sourceId == m_channelId) {
                QMenu menu(this);
                QAction *act =
                    menu.addAction(tr("Unassign Overlay %1").arg(i + 1));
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
        on ? QStringLiteral("QPushButton { background-color: #1d4ed8; "
                            "border-color: #60a5fa; }")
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
  connect(ui->btnGfxLoad, &QPushButton::clicked, this,
          &ChannelCardWidget::onLoadGfxClicked);
  connect(ui->btnGfxEdit, &QPushButton::clicked, this, [this]() {
    if (!m_channelId.isEmpty())
      emit gfxEditRequested(m_channelId);
  });

  // CG / KJ (.n2mcg) bar
  connect(ui->btnCgIn, &QPushButton::clicked, this, [this]() {
    if (m_strip)
      m_strip->playGfxIn();
  });
  connect(ui->btnCgOut, &QPushButton::clicked, this, [this]() {
    if (m_strip)
      m_strip->playGfxOut();
  });
  connect(ui->btnCgEdit, &QPushButton::clicked, this, [this]() {
    if (!m_channelId.isEmpty())
      emit cgEditRequested(m_channelId);
  });
  connect(ui->btnCgLoad, &QPushButton::clicked, this,
          &ChannelCardWidget::onLoadCgClicked);
  connect(ui->btnCgTimerToggle, &QPushButton::clicked, this, [this]() {
    if (m_strip) {
      m_strip->toggleCgTimer();
      refreshTelemetry();
      refreshState();
    }
  });
  connect(ui->btnCgTimerReset, &QPushButton::clicked, this, [this]() {
    if (m_strip) {
      m_strip->resetCgTimer();
      refreshTelemetry();
      refreshState();
    }
  });

  // Scene bar
  connect(ui->btnSceneEditLayers, &QPushButton::clicked, this, [this]() {
    if (!m_channelId.isEmpty())
      emit sceneLayersRequested(m_channelId);
  });

  ui->videoContainer->setCursor(Qt::PointingHandCursor);
  setAcceptDrops(true);
  installPreviewClickFilters(this);

  refreshState();
  if (m_engine) {
    connect(m_engine, &BroadcastEngine::masterFormatChanged, this,
            [this](const QString &) {
              if (!m_detached && m_preview) {
                m_preview->setProps(
                    "preview_fps", std::to_string(projectPreviewFps(m_engine)));
              }
            });
    connect(m_engine, &BroadcastEngine::audioRoutingChanged, this,
            [this](const QString &cid) {
              if (!m_detached && cid == m_channelId) {
                refreshAudioMuteButton();
              }
            });
  }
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
  m_preview->setProps("preview_fps", std::to_string(projectPreviewFps(m_engine)));
  m_preview->setProps("preview_max_width", "0");
  m_preview->setProps("audio_monitor_mode", "broadcast_pairs");
  m_preview->setProps("audio_meter", m_strip->hasAudio() ? "true" : "false");
  const bool soloHere =
      m_engine && (m_engine->soloPreviewChannelId() == m_channelId);
  m_preview->previewEnable(ui->videoContainer, soloHere, true);
  installPreviewClickFilters(ui->videoContainer);
  m_boundObject = m_strip->outputObject();
  m_preview->previewObject(m_boundObject);
  if (m_strip->isMediaPaused()) {
    m_strip->refreshPausedPreviewFrame();
  }
}

void ChannelCardWidget::selectIntoPreview() {
  if (!m_detached && m_engine && m_strip && m_strip->isSwitcherInput() &&
      !m_channelId.isEmpty()) {
    if (m_engine->previewChannelId() != m_channelId) {
      m_engine->setPreviewChannel(m_channelId);
    }
  }
}

void ChannelCardWidget::installPreviewClickFilters(QWidget *root) {
  if (!root)
    return;
  if (root != this) {
    root->setAcceptDrops(true);
  }
  if (!qobject_cast<QAbstractButton *>(root)) {
    root->removeEventFilter(this);
    root->installEventFilter(this);
    if (root == ui->videoContainer || ui->videoContainer->isAncestorOf(root)) {
      root->setCursor(Qt::PointingHandCursor);
    }
  } else {
    root->removeEventFilter(this);
    root->installEventFilter(this);
  }
  const auto children = root->findChildren<QWidget *>();
  for (QWidget *child : children) {
    if (!child)
      continue;
    child->setAcceptDrops(true);
    child->removeEventFilter(this);
    child->installEventFilter(this);
    if (!qobject_cast<QAbstractButton *>(child) &&
        (child == ui->videoContainer ||
         ui->videoContainer->isAncestorOf(child))) {
      child->setCursor(Qt::PointingHandCursor);
    }
  }
}

void ChannelCardWidget::setDisplayOrdinal(int ordinal1Based) {
  if (m_displayOrdinal == ordinal1Based)
    return;
  m_displayOrdinal = ordinal1Based;
  if (ui && m_displayOrdinal > 0) {
    const QString ordText = QString::number(m_displayOrdinal);
    if (ui->lblSpineIndex && ui->lblSpineIndex->text() != ordText) {
      ui->lblSpineIndex->setText(ordText);
    }
    if (ui->lblHeaderIndex && ui->lblHeaderIndex->text() != ordText) {
      ui->lblHeaderIndex->setText(ordText);
    }
  }
}

void ChannelCardWidget::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event);
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const qreal borderW = m_cardCollapsedStyle ? 1.0 : 2.0;
  const qreal radius = m_cardCollapsedStyle ? 3.0 : 6.0;
  const qreal half = borderW * 0.5;
  p.setBrush(m_cardBgColor);
  p.setPen(QPen(m_cardBorderColor, borderW));
  p.drawRoundedRect(
      QRectF(half, half, std::max(1.0, width() - borderW),
             std::max(1.0, height() - borderW)),
      radius, radius);

  if (m_dropIndicatorSide != 0) {
    p.setRenderHint(QPainter::Antialiasing, false);
    const int barW = 4;
    const int x = (m_dropIndicatorSide < 0) ? 0 : std::max(0, width() - barW);
    p.fillRect(QRect(x, 2, barW, std::max(4, height() - 4)),
               QColor(249, 115, 22));
  }
}

void ChannelCardWidget::startCardDrag() {
  if (m_detached || !m_strip || m_channelId.isEmpty())
    return;

  auto *drag = new QDrag(this);
  auto *mime = new QMimeData();
  mime->setData(QLatin1String(kChannelDragMime), m_channelId.toUtf8());
  drag->setMimeData(mime);

  const qreal dpr = devicePixelRatioF() > 0.0 ? devicePixelRatioF() : 1.0;
  const QSize badgeSize(188, 30);
  QPixmap pm(qRound(badgeSize.width() * dpr), qRound(badgeSize.height() * dpr));
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);

  {
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(QColor(24, 28, 40, 235));
    p.setPen(QPen(QColor(249, 115, 22), 1.5));
    p.drawRoundedRect(
        QRectF(1.0, 1.0, badgeSize.width() - 2.0, badgeSize.height() - 2.0),
        5.0, 5.0);

    QFont f = font();
    f.setPixelSize(11);
    f.setBold(true);
    p.setFont(f);
    p.setPen(QColor(249, 115, 22));
    p.drawText(QRect(8, 0, 16, badgeSize.height()),
               Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("⠿"));

    p.setPen(QColor(244, 244, 245));
    const QString elided = p.fontMetrics().elidedText(
        m_strip->name(), Qt::ElideRight, badgeSize.width() - 32);
    p.drawText(QRect(24, 0, badgeSize.width() - 30, badgeSize.height()),
               Qt::AlignVCenter | Qt::AlignLeft, elided);
  }

  drag->setPixmap(pm);
  drag->setHotSpot(QPoint(20, badgeSize.height() / 2));
  drag->exec(Qt::MoveAction);
}

bool ChannelCardWidget::canAcceptCardReorder(const QMimeData *mime) const {
  if (m_detached || !m_engine || !mime ||
      !mime->hasFormat(QLatin1String(kChannelDragMime)))
    return false;
  if (!m_engine->activeSequenceId().isEmpty() &&
      m_engine->isSequenceLocked(m_engine->activeSequenceId())) {
    return false;
  }
  return true;
}

void ChannelCardWidget::updateDropIndicatorFromLocalX(int localX) {
  const int nextSide = (localX >= width() / 2) ? 1 : -1;
  if (m_dropIndicatorSide != nextSide) {
    m_dropIndicatorSide = nextSide;
    update();
  }
}

void ChannelCardWidget::clearDropIndicator() {
  if (m_dropIndicatorSide != 0) {
    m_dropIndicatorSide = 0;
    update();
  }
}

void ChannelCardWidget::mousePressEvent(QMouseEvent *event) {
  if (event && event->button() == Qt::LeftButton) {
    m_dragArmed = true;
    m_dragStartGlobalPos = event->globalPosition().toPoint();
  }
  QFrame::mousePressEvent(event);
}

void ChannelCardWidget::mouseMoveEvent(QMouseEvent *event) {
  if (event && m_dragArmed && (event->buttons() & Qt::LeftButton)) {
    if ((event->globalPosition().toPoint() - m_dragStartGlobalPos)
            .manhattanLength() >= QApplication::startDragDistance()) {
      m_dragArmed = false;
      startCardDrag();
      return;
    }
  }
  QFrame::mouseMoveEvent(event);
}

void ChannelCardWidget::mouseReleaseEvent(QMouseEvent *event) {
  m_dragArmed = false;
  QFrame::mouseReleaseEvent(event);
}

void ChannelCardWidget::dragEnterEvent(QDragEnterEvent *event) {
  if (event && canAcceptCardReorder(event->mimeData())) {
    const QString draggedId = QString::fromUtf8(
        event->mimeData()->data(QLatin1String(kChannelDragMime)));
    if (draggedId != m_channelId) {
      updateDropIndicatorFromLocalX(qRound(event->position().x()));
    } else {
      clearDropIndicator();
    }
    event->acceptProposedAction();
    return;
  }
  QFrame::dragEnterEvent(event);
}

void ChannelCardWidget::dragMoveEvent(QDragMoveEvent *event) {
  if (event && canAcceptCardReorder(event->mimeData())) {
    const QString draggedId = QString::fromUtf8(
        event->mimeData()->data(QLatin1String(kChannelDragMime)));
    if (draggedId != m_channelId) {
      updateDropIndicatorFromLocalX(qRound(event->position().x()));
    } else {
      clearDropIndicator();
    }
    event->acceptProposedAction();
    return;
  }
  QFrame::dragMoveEvent(event);
}

void ChannelCardWidget::dragLeaveEvent(QDragLeaveEvent *event) {
  clearDropIndicator();
  QFrame::dragLeaveEvent(event);
}

void ChannelCardWidget::dropEvent(QDropEvent *event) {
  const int side =
      (event ? qRound(event->position().x()) >= width() / 2 : false) ? 1 : -1;
  clearDropIndicator();
  if (event && canAcceptCardReorder(event->mimeData())) {
    const QString draggedId = QString::fromUtf8(
        event->mimeData()->data(QLatin1String(kChannelDragMime)));
    event->acceptProposedAction();
    if (!draggedId.isEmpty() && draggedId != m_channelId) {
      emit reorderRequested(draggedId, m_channelId, side > 0);
    }
    return;
  }
  QFrame::dropEvent(event);
}

void ChannelCardWidget::mouseDoubleClickEvent(QMouseEvent *event) {
  if (event && event->button() == Qt::LeftButton && m_strip) {
    if (m_strip->isCardCollapsed() ||
        (ui->headerBarWidget &&
         event->pos().y() <= ui->headerBarWidget->geometry().bottom() + 4)) {
      toggleCollapsed();
      event->accept();
      return;
    }
  }
  QFrame::mouseDoubleClickEvent(event);
}

bool ChannelCardWidget::eventFilter(QObject *watched, QEvent *event) {
  if (!event)
    return QFrame::eventFilter(watched, event);

  if (watched == ui->spineTitleArea && event->type() == QEvent::Paint) {
    QPainter p(ui->spineTitleArea);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    QFont f = font();
    f.setPixelSize(11);
    f.setBold(true);
    p.setFont(f);
    p.setPen(QColor(243, 244, 246));

    const int w = ui->spineTitleArea->width();
    const int h = ui->spineTitleArea->height();
    const int availLen = std::max(16, h - 14);
    const QString title = m_strip ? m_strip->name() : m_channelId;
    const QString elided =
        p.fontMetrics().elidedText(title, Qt::ElideRight, availLen);

    p.save();
    p.translate(0, h);
    p.rotate(-90.0);
    p.drawText(QRect(7, 0, availLen, w), Qt::AlignLeft | Qt::AlignVCenter,
               elided);
    p.restore();
    return true;
  }

  if (event->type() == QEvent::ChildAdded) {
    auto *ce = static_cast<QChildEvent *>(event);
    if (QWidget *cw = qobject_cast<QWidget *>(ce->child())) {
      installPreviewClickFilters(cw);
    }
  } else if (event->type() == QEvent::MouseButtonDblClick) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() == Qt::LeftButton && m_strip) {
      const bool onHeader =
          (watched == ui->headerBarWidget || watched == ui->lblHeaderIndex ||
           watched == ui->lblChannelName || watched == ui->lblTypeBadge);
      const bool onSpine =
          (watched == ui->collapsedSpineWidget ||
           watched == ui->lblSpineIndex || watched == ui->spineTitleArea);
      if (onHeader || onSpine) {
        m_dragArmed = false;
        toggleCollapsed();
        return true;
      }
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
        m_dragArmed = true;
        m_dragStartGlobalPos = me->globalPosition().toPoint();
        auto *watchedWidget = qobject_cast<QWidget *>(watched);
        if (watchedWidget && ui->videoContainer &&
            (watchedWidget == ui->videoContainer ||
             ui->videoContainer->isAncestorOf(watchedWidget))) {
          selectIntoPreview();
        }
      } else {
        m_dragArmed = false;
      }
    }
  } else if (event->type() == QEvent::MouseMove) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (m_dragArmed && (me->buttons() & Qt::LeftButton)) {
      if ((me->globalPosition().toPoint() - m_dragStartGlobalPos)
              .manhattanLength() >= QApplication::startDragDistance()) {
        m_dragArmed = false;
        startCardDrag();
        return true;
      }
    }
  } else if (event->type() == QEvent::MouseButtonRelease) {
    m_dragArmed = false;
  } else if (watched != this && (event->type() == QEvent::DragEnter ||
                                 event->type() == QEvent::DragMove)) {
    auto *de = static_cast<QDragMoveEvent *>(event);
    if (canAcceptCardReorder(de->mimeData())) {
      int localX = width() / 2;
      if (auto *w = qobject_cast<QWidget *>(watched)) {
        localX = w->mapTo(this, de->position().toPoint()).x();
      }
      const QString draggedId = QString::fromUtf8(
          de->mimeData()->data(QLatin1String(kChannelDragMime)));
      if (draggedId != m_channelId) {
        updateDropIndicatorFromLocalX(localX);
      } else {
        clearDropIndicator();
      }
      de->acceptProposedAction();
      return true;
    }
  } else if (watched != this && event->type() == QEvent::DragLeave) {
    clearDropIndicator();
  } else if (watched != this && event->type() == QEvent::Drop) {
    auto *de = static_cast<QDropEvent *>(event);
    int localX = width() / 2;
    if (auto *w = qobject_cast<QWidget *>(watched)) {
      localX = w->mapTo(this, de->position().toPoint()).x();
    }
    const bool after = (localX >= width() / 2);
    clearDropIndicator();
    if (canAcceptCardReorder(de->mimeData())) {
      const QString draggedId = QString::fromUtf8(
          de->mimeData()->data(QLatin1String(kChannelDragMime)));
      de->acceptProposedAction();
      if (!draggedId.isEmpty() && draggedId != m_channelId) {
        emit reorderRequested(draggedId, m_channelId, after);
      }
      return true;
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
    const bool outPendingHere =
        assignedHere && m_engine->isOverlayOutPending(i);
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
      setCardStyleIfChanged(
          btn, QStringLiteral("QPushButton { background-color: #dc2626; color: "
                              "#ffffff; font-weight: bold; font-size: 10px; "
                              "border: 1px solid #f87171; }"));
    } else if (outPendingHere) {
      setCardStyleIfChanged(
          btn, QStringLiteral("QPushButton { background-color: #b45309; color: "
                              "#fef3c7; font-weight: bold; font-size: 10px; "
                              "border: 1px solid #f59e0b; }"));
    } else if (assignedHere) {
      setCardStyleIfChanged(
          btn, QStringLiteral("QPushButton { background-color: #1e3a8a; color: "
                              "#dbeafe; font-weight: bold; font-size: 10px; "
                              "border: 1px solid #3b82f6; }"));
    } else if (!canInteract) {
      setCardStyleIfChanged(
          btn, QStringLiteral(
                   "QPushButton { background-color: #111319; color: #474c5c; "
                   "font-size: 10px; border: 1px solid #1e222d; }"));
    } else {
      setCardStyleIfChanged(
          btn,
          QStringLiteral("QPushButton { background-color: #1b1e28; color: "
                         "#9da3b4; font-size: 10px; border: 1px solid #2d3242; "
                         "} QPushButton:hover { background-color: #262b38; "
                         "color: #ffffff; border-color: #4b5369; }"));
    }
  }
}

void ChannelCardWidget::refreshState() {
  if (m_detached || !m_strip || !m_engine)
    return;

  const QString summaryTip =
      tr("%1\n%2\n(Double-click header to collapse / expand)")
          .arg(m_strip->name(), m_strip->sourceSummaryText());
  if (ui->lblChannelName->text() != m_strip->name())
    ui->lblChannelName->setText(m_strip->name());
  ui->lblChannelName->setToolTip(summaryTip);
  if (ui->lblHeaderIndex)
    ui->lblHeaderIndex->setToolTip(summaryTip);
  if (ui->headerBarWidget)
    ui->headerBarWidget->setToolTip(summaryTip);
  if (ui->collapsedSpineWidget)
    ui->collapsedSpineWidget->setToolTip(summaryTip);
  if (ui->lblTypeBadge->text() != m_strip->typeBadgeText())
    ui->lblTypeBadge->setText(m_strip->typeBadgeText());

  int channelOrdinal = m_displayOrdinal;
  if (channelOrdinal <= 0) {
    channelOrdinal = 1;
    const auto &allCh = m_engine->channels();
    for (size_t idx = 0; idx < allCh.size(); ++idx) {
      if (allCh[idx] && allCh[idx]->id() == m_channelId) {
        channelOrdinal = static_cast<int>(idx) + 1;
        break;
      }
    }
  }
  const QString ordText = QString::number(channelOrdinal);
  if (ui->lblSpineIndex && ui->lblSpineIndex->text() != ordText) {
    ui->lblSpineIndex->setText(ordText);
  }
  if (ui->lblHeaderIndex && ui->lblHeaderIndex->text() != ordText) {
    ui->lblHeaderIndex->setText(ordText);
  }

  const bool collapsed = m_strip->isCardCollapsed();
  const bool controllable = m_strip->isMediaControllable();
  const bool isList = m_strip->isPlaylist();
  const bool isGfx = m_strip->isGfx();
  const bool isCg = m_strip->isCg();
  const bool isScene = m_strip->isScene();
  const bool showLiveInfo = !controllable && !isGfx && !isCg && !isScene;
  const bool overlayAllowed = m_strip->canOverlay();

  if (collapsed) {
    ui->cardLayout->setContentsMargins(0, 0, 0, 0);
    ui->cardLayout->setSpacing(0);
  } else {
    ui->cardLayout->setContentsMargins(2, 2, 2, 2);
    ui->cardLayout->setSpacing(0);
  }

  ui->collapsedSpineWidget->setVisible(collapsed);
  ui->headerBarWidget->setVisible(!collapsed);
  ui->cardBodyWidget->setVisible(!collapsed);
  ui->videoContainer->setVisible(!collapsed);
  ui->mediaBarWidget->setVisible(!collapsed && controllable);
  ui->btnMediaPrev->setVisible(isList);
  ui->btnMediaNext->setVisible(isList);
  ui->btnPlaylistEdit->setVisible(isList);
  ui->gfxBarWidget->setVisible(!collapsed && isGfx);
  ui->cgBarWidget->setVisible(!collapsed && isCg);
  ui->sceneBarWidget->setVisible(!collapsed && isScene);
  ui->liveInfoBarWidget->setVisible(!collapsed && showLiveInfo);
  ui->actionsBarWidget->setVisible(!collapsed);
  const bool canSwitch = m_strip->isSwitcherInput();
  ui->btnCut->setVisible(canSwitch);
  ui->btnAuto->setVisible(canSwitch);
  const bool hasAud = m_strip->hasAudio();
  ui->btnAudioSettings->setVisible(hasAud);
  ui->btnAudioMute->setVisible(hasAud);
  ui->overlayRowWidget->setVisible(!collapsed && overlayAllowed);
  ui->overlaySpacerWidget->setVisible(!collapsed && !overlayAllowed);

  if (!collapsed && showLiveInfo) {
    ui->lblLiveInfo->setText(m_strip->sourceSummaryText());
  }

  if (isScene) {
    setCardStyleIfChanged(
        ui->lblTypeBadge,
        QStringLiteral("background-color: #3b1978; color: #ede9fe; border: 1px "
                       "solid #6d28d9; border-radius: 3px; padding: 0px 4px; "
                       "font-size: 9px; font-weight: bold;"));
  } else if (isCg) {
    setCardStyleIfChanged(
        ui->lblTypeBadge,
        QStringLiteral("background-color: #7c2d12; color: #ffedd5; border: 1px "
                       "solid #f97316; border-radius: 3px; padding: 0px 4px; "
                       "font-size: 9px; font-weight: bold;"));
  } else if (isGfx) {
    setCardStyleIfChanged(
        ui->lblTypeBadge,
        QStringLiteral("background-color: #154559; color: #cffafe; border: 1px "
                       "solid #0891b2; border-radius: 3px; padding: 0px 4px; "
                       "font-size: 9px; font-weight: bold;"));
  } else {
    setCardStyleIfChanged(
        ui->lblTypeBadge,
        QStringLiteral("background-color: #1f2330; color: #9da3b4; border: 1px "
                       "solid #32384a; border-radius: 3px; padding: 0px 4px; "
                       "font-size: 9px; font-weight: bold;"));
  }

  const int targetW = collapsed ? 28 : 240;
  if (width() != targetW || height() != 234) {
    setFixedSize(targetW, 234);
  }
  if (collapsed && ui->spineTitleArea) {
    ui->spineTitleArea->update();
  }

  const bool onAirNow = m_engine->isChannelOnAir(m_channelId);
  const bool activeSeqLocked =
      !m_engine->activeSequenceId().isEmpty() &&
      m_engine->isSequenceLocked(m_engine->activeSequenceId());
  const bool lockedAnywhere =
      m_engine->isChannelLockedByAnySequence(m_channelId);
  const bool blockDelete = onAirNow || activeSeqLocked || lockedAnywhere;
  if (ui->btnRemove->isEnabled() != !blockDelete) {
    ui->btnRemove->setEnabled(!blockDelete);
  }
  ui->btnRemove->setToolTip(
      onAirNow
          ? tr("Cannot remove while On Air (PGM)")
          : (blockDelete ? tr("Locked in Sequence (Unlock sequence to remove)")
                         : tr("Remove Input")));

  if (controllable) {
    if (ui->btnMediaLoop->isChecked() != m_strip->isMediaLoop()) {
      ui->btnMediaLoop->blockSignals(true);
      ui->btnMediaLoop->setChecked(m_strip->isMediaLoop());
      ui->btnMediaLoop->blockSignals(false);
    }
    setCardStyleIfChanged(
        ui->btnMediaLoop,
        m_strip->isMediaLoop()
            ? QStringLiteral("QPushButton { background-color: #1d4ed8; "
                             "border-color: #60a5fa; }")
            : QString());
    refreshTransportButtons();
  }
  if (isGfx) {
    const GfxSequenceData &gd = m_strip->gfxData();
    ui->lblGfxStatus->setText(gd.isLoaded() ? gd.name() : tr("Empty"));
    ui->lblGfxStatus->setToolTip(
        gd.isLoaded() ? gd.filePath()
                      : tr("Empty GFX (Click Load to choose a .gfxs file)"));
  }
  if (isCg) {
    const bool hasTmr = m_strip->hasCgTimer();
    ui->btnCgTimerToggle->setVisible(hasTmr);
    ui->btnCgTimerReset->setVisible(hasTmr);
    if (hasTmr) {
      const bool run = m_strip->isCgTimerRunning();
      ui->btnCgTimerToggle->setText(run ? QStringLiteral("⏸")
                                        : QStringLiteral("▶"));
      setCardStyleIfChanged(
          ui->btnCgTimerToggle,
          run ? QStringLiteral(
                    "QPushButton { background-color: #d97706; color: #ffffff; "
                    "font-size: 10px; font-weight: bold; padding: 0px; }")
              : QStringLiteral("QPushButton { font-size: 10px; font-weight: "
                               "bold; padding: 0px; }"));
      ui->lblCgStatus->setText(m_strip->cgTimerStatusText());
    } else {
      const auto &cd = m_strip->cgData();
      ui->lblCgStatus->setText(
          cd.items().empty() ? tr("Empty")
                             : QStringLiteral("%1L").arg(cd.items().size()));
    }
    ui->lblCgStatus->setToolTip(m_strip->sourceSummaryText());
  }
  if (isScene) {
    ui->lblSceneInfo->setText(
        tr("%1 Layers  •  Alpha").arg(m_strip->subLayers().size()));
  }

  const bool onPgm = (m_engine->programChannelId() == m_channelId);
  const bool onPvw = (m_engine->previewChannelId() == m_channelId);

  QString borderColor =
      collapsed ? QStringLiteral("#2e436e") : QStringLiteral("#2a2f3d");
  QString bgColor =
      collapsed ? QStringLiteral("#1b2845") : QStringLiteral("#151821");
  if (onPgm) {
    borderColor = QStringLiteral("#ef4444");
    bgColor = collapsed ? QStringLiteral("#b91c1c") : QStringLiteral("#231217");
  } else if (onPvw) {
    borderColor = QStringLiteral("#22c55e");
    bgColor = collapsed ? QStringLiteral("#15803d") : QStringLiteral("#112118");
  }

  const QColor nextBg(bgColor);
  const QColor nextBorder(borderColor);
  if (m_cardBgColor != nextBg || m_cardBorderColor != nextBorder ||
      m_cardCollapsedStyle != collapsed) {
    m_cardBgColor = nextBg;
    m_cardBorderColor = nextBorder;
    m_cardCollapsedStyle = collapsed;
    update();
  }

  setCardStyleIfChanged(
      ui->btnCut,
      onPgm ? QStringLiteral("QPushButton { background-color: #dc2626; color: "
                             "#ffffff; border: 1px solid #f87171; font-weight: "
                             "bold; font-size: 10px; }")
            : QStringLiteral(
                  "QPushButton { background-color: #1e222e; color: #cbd5e1; "
                  "border: 1px solid #313748; font-size: 10px; font-weight: "
                  "bold; } QPushButton:hover { background-color: #9a3412; "
                  "border-color: #f59e0b; color: #ffffff; }"));
  setCardStyleIfChanged(
      ui->btnAuto,
      QStringLiteral("QPushButton { background-color: #1e222e; color: #cbd5e1; "
                     "border: 1px solid #313748; font-size: 10px; font-weight: "
                     "bold; } QPushButton:hover { background-color: #166534; "
                     "border-color: #4ade80; color: #ffffff; }"));

  refreshAudioMuteButton();
  refreshOverlayButtons();
}

void ChannelCardWidget::refreshAudioMuteButton() {
  if (m_detached || !m_strip || !ui || !ui->btnAudioMute)
    return;

  const AudioActiveMode mode = m_strip->audioMode();
  if (mode != AudioActiveMode::Off) {
    m_lastActiveAudioMode = static_cast<int>(mode);
  }
  const bool muted = (mode == AudioActiveMode::Off);

  if (ui->btnAudioMute->isChecked() != muted) {
    ui->btnAudioMute->blockSignals(true);
    ui->btnAudioMute->setChecked(muted);
    ui->btnAudioMute->blockSignals(false);
  }

  ui->btnAudioMute->setIcon(QIcon(
      muted ? QStringLiteral(":/icons/speaker_mute.svg")
            : QStringLiteral(":/icons/speaker_on.svg")));

  setCardStyleIfChanged(
      ui->btnAudioMute,
      muted
          ? QStringLiteral(
                "QPushButton { background-color: #dc2626; color: #ffffff; "
                "border: 1px solid #f87171; padding: 0px; } "
                "QPushButton:hover { background-color: #ef4444; "
                "border-color: #fca5a5; }")
          : QStringLiteral(
                "QPushButton { background-color: #1e222e; color: #e2e8f0; "
                "border: 1px solid #313748; padding: 0px; } "
                "QPushButton:hover { background-color: #2d3448; "
                "border-color: #60a5fa; }"));

  if (muted) {
    ui->btnAudioMute->setToolTip(tr("Audio Muted (Click to Unmute)"));
  } else if (mode == AudioActiveMode::On) {
    ui->btnAudioMute->setToolTip(tr("Audio ON (Click to Mute)"));
  } else {
    ui->btnAudioMute->setToolTip(tr("Audio AFV (Click to Mute)"));
  }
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
      playing ? QStringLiteral("QPushButton { background-color: #15803d; "
                               "border: 1px solid #4ade80; }")
              : QString());
  setCardStyleIfChanged(
      ui->btnMediaPause,
      paused ? QStringLiteral("QPushButton { background-color: #d97706; "
                              "border: 1px solid #fbbf24; }")
             : QString());
  setCardStyleIfChanged(
      ui->btnMediaStop,
      stopped ? QStringLiteral("QPushButton { background-color: #3f3f46; "
                               "border: 1px solid #a1a1aa; }")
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
  } else if (m_strip->isCg() && m_strip->hasCgTimer()) {
    const QString t = m_strip->cgTimerStatusText();
    if (ui->lblCgStatus->text() != t)
      ui->lblCgStatus->setText(t);
    const bool run = m_strip->isCgTimerRunning();
    const QString sym = run ? QStringLiteral("⏸") : QStringLiteral("▶");
    if (ui->btnCgTimerToggle->text() != sym)
      ui->btnCgTimerToggle->setText(sym);
  }
}

void ChannelCardWidget::onLoadCgClicked() {
  if (m_detached || !m_strip || !m_strip->isCg())
    return;

  const QString path = QFileDialog::getOpenFileName(
      this, tr("Load Self-Contained CG Package"), QString(),
      tr("Now2Mix CG Package (*.n2mcg);;All Files (*.*)"), nullptr,
      QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
  if (!path.isEmpty() && m_strip->loadCgPackage(path)) {
    refreshState();
  }
}

void ChannelCardWidget::onLoadGfxClicked() {
  if (m_detached || !m_strip)
    return;

  QString startDir =
      QCoreApplication::applicationDirPath() + QStringLiteral("/templates/gfx");
  if (!QDir(startDir).exists()) {
    startDir = QDir::currentPath() + QStringLiteral("/templates/gfx");
  }

  const QString path = QFileDialog::getOpenFileName(
      this, tr("Load GFX Sequence"), startDir,
      tr("GFX Sequences (*.gfxs *.n2gfxs);;All Files (*.*)"), nullptr,
      QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
  if (!path.isEmpty() && m_strip->loadGfxFile(path)) {
    refreshState();
  }
}

void ChannelCardWidget::onOverlayToggleClicked(int overlayIndex) {
  if (!m_engine || m_channelId.isEmpty() || overlayIndex < 0 ||
      overlayIndex >= BroadcastEngine::MAX_OVERLAYS)
    return;

  const OverlaySlot &s = m_engine->overlaySlot(overlayIndex);
  const bool assignedHere = (s.sourceId == m_channelId);
  const bool activeHere =
      assignedHere && m_engine->isOverlayActive(overlayIndex);
  const bool outPendingHere =
      assignedHere && m_engine->isOverlayOutPending(overlayIndex);

  if (activeHere || outPendingHere) {
    // Play OUT/fade then unassign
    m_engine->setOverlayOnAir(overlayIndex, false, true, true);
  } else if (assignedHere) {
    // Assigned but inactive: unassign slot
    m_engine->unassignOverlay(overlayIndex);
    refreshOverlayButtons();
  } else {
    const int ownedSlot = m_engine->findOverlayForChannel(m_channelId);
    if (!s.sourceId.isEmpty() ||
        (ownedSlot >= 0 && ownedSlot != overlayIndex)) {
      refreshOverlayButtons();
      return;
    }
    m_engine->assignOverlay(overlayIndex, m_channelId, QString(),
                            m_engine->overlayDurationMs());
    m_engine->setOverlayOnAir(overlayIndex, true, true, false);
  }
}

void ChannelCardWidget::toggleCollapsed() {
  if (m_detached || !m_strip)
    return;
  m_strip->setCardCollapsed(!m_strip->isCardCollapsed());
  refreshState();
  emit cardLayoutStateChanged();
}

void ChannelCardWidget::openCardContextMenu(const QPoint &globalPos) {
  if (m_detached || !m_engine || !m_strip || m_channelId.isEmpty())
    return;

  QMenu menu(this);
  QMenu *seqMenu = menu.addMenu(tr("Send to Sequence"));
  const auto &seqs = m_engine->sequences();
  for (const InputSequence &seq : seqs) {
    const QString sid = seq.id;
    const bool inSeq = seq.channelIds.contains(m_channelId);
    QAction *act = seqMenu->addAction(
        seq.locked ? QStringLiteral("🔒 %1").arg(seq.name) : seq.name);
    act->setCheckable(true);
    act->setChecked(inSeq);
    act->setEnabled(!seq.locked);
    connect(act, &QAction::triggered, this, [this, sid, inSeq]() {
      if (!m_engine)
        return;
      if (inSeq)
        m_engine->removeChannelFromSequence(sid, m_channelId);
      else
        m_engine->addChannelToSequence(sid, m_channelId);
    });
  }
  if (!seqs.empty()) {
    seqMenu->addSeparator();
  }
  QAction *actNewSeq =
      seqMenu->addAction(tr("+ New Sequence with this Input..."));
  connect(actNewSeq, &QAction::triggered, this, [this]() {
    if (!m_engine)
      return;
    bool ok = false;
    const QString defName =
        tr("Sequence %1").arg(m_engine->sequences().size() + 1);
    const QString entered =
        QInputDialog::getText(this, tr("New Sequence"), tr("Sequence Name:"),
                              QLineEdit::Normal, defName, &ok);
    if (!ok)
      return;
    const QString sid = m_engine->addSequence(entered);
    if (!sid.isEmpty()) {
      m_engine->addChannelToSequence(sid, m_channelId);
    }
  });

  const QString activeSeqId = m_engine->activeSequenceId();
  if (!activeSeqId.isEmpty()) {
    const bool curLocked = m_engine->isSequenceLocked(activeSeqId);
    QAction *actRemFromSeq = menu.addAction(tr("Remove from Sequence"));
    actRemFromSeq->setEnabled(!curLocked);
    connect(actRemFromSeq, &QAction::triggered, this, [this, activeSeqId]() {
      if (m_engine)
        m_engine->removeChannelFromSequence(activeSeqId, m_channelId);
    });
  }

  menu.addSeparator();
  QAction *actCollapse = menu.addAction(
      m_strip->isCardCollapsed() ? tr("Expand Card") : tr("Collapse Card"));
  connect(actCollapse, &QAction::triggered, this,
          [this]() { toggleCollapsed(); });

  QAction *actMinimize = menu.addAction(tr("Minimize to Bottom Bar"));
  connect(actMinimize, &QAction::triggered, this, [this]() {
    if (m_strip) {
      m_strip->setCardMinimized(true);
      emit cardLayoutStateChanged();
    }
  });

  menu.exec(globalPos);
}
