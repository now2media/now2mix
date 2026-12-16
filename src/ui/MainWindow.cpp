#include "MainWindow.h"
#include "AddInputDialog.h"
#include "AudioSettingsDialog.h"
#include "AudioStripWidget.h"
#include "BroadcastEngine.h"
#include "ChannelCardWidget.h"
#include "ChannelSettingsDialog.h"
#include "CgEditorDialog.h"
#include "LPreview.h"
#include "LRecorder.h"
#include "LStream.h"
#include "LSwitcher.h"
#include "MultiviewScopesDialog.h"
#include "OutputSettingsDialog.h"
#include "ProcessResourceMonitor.h"
#include "SoundcraftFaderWell.h"
#include "SubChannelMixerDialog.h"
#include "ui_MainWindow.h"

#include <QAbstractItemView>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QProgressBar>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QShowEvent>
#include <QSlider>
#include <QSpacerItem>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>
#include <QApplication>
#include <QMenuBar>
#include <QPushButton>

namespace {
class TitleBarDragFilter : public QObject {
  QMainWindow *m_win;
  QMenuBar *m_bar;
  QPoint m_dragPos;
  bool m_dragging = false;
  bool m_resizable = true;

public:
  TitleBarDragFilter(QMainWindow *win, QMenuBar *bar, bool resizable)
      : QObject(bar), m_win(win), m_bar(bar), m_resizable(resizable) {}

protected:
  bool eventFilter(QObject *obj, QEvent *event) override {
    if (event->type() == QEvent::MouseButtonPress) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton &&
          (obj != m_bar || !m_bar->actionAt(me->pos()))) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        m_dragPos = me->globalPosition().toPoint() - m_win->frameGeometry().topLeft();
#else
        m_dragPos = me->globalPos() - m_win->frameGeometry().topLeft();
#endif
        m_dragging = true;
        return false;
      }
    } else if (event->type() == QEvent::MouseMove) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (m_dragging && (me->buttons() & Qt::LeftButton)) {
        if (m_win->isMaximized()) m_win->showNormal();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        m_win->move(me->globalPosition().toPoint() - m_dragPos);
#else
        m_win->move(me->globalPos() - m_dragPos);
#endif
        return true;
      }
    } else if (event->type() == QEvent::MouseButtonRelease) {
      m_dragging = false;
    } else if (event->type() == QEvent::MouseButtonDblClick && m_resizable) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton &&
          (obj != m_bar || !m_bar->actionAt(me->pos()))) {
        if (m_win->isMaximized()) m_win->showNormal();
        else m_win->showMaximized();
        return true;
      }
    }
    return QObject::eventFilter(obj, event);
  }
};

static void applyFramelessTitleBar(QMainWindow *win) {
  if (!win) return;
  win->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
  QMenuBar *mb = win->menuBar();
  if (!mb) return;
  mb->setNativeMenuBar(false);
  mb->setFixedHeight(36);
  mb->setStyleSheet(
      "QMenuBar { background-color: #1a1a1a; color: #cccccc; border-bottom: 1px solid #2a2a2a; font-size: 12px; padding-top: 4px; }"
      "QMenuBar::item { background: transparent; padding: 5px 10px; border-radius: 4px; }"
      "QMenuBar::item:selected { background-color: #2c2c2c; color: #ffffff; }");

  const bool resizable = (win->minimumSize() != win->maximumSize());
  auto *dragFilter = new TitleBarDragFilter(win, mb, resizable);
  mb->installEventFilter(dragFilter);

  QWidget *leftCorner = new QWidget(mb);
  leftCorner->setStyleSheet("background: transparent;");
  leftCorner->installEventFilter(dragFilter);
  auto *leftLayout = new QHBoxLayout(leftCorner);
  leftLayout->setContentsMargins(10, 0, 14, 0);
  leftLayout->setSpacing(8);

  QIcon appIco = !win->windowIcon().isNull() ? win->windowIcon() : qApp->windowIcon();
  if (!appIco.isNull()) {
    auto *icoLbl = new QLabel(leftCorner);
    icoLbl->setPixmap(appIco.pixmap(18, 18));
    icoLbl->installEventFilter(dragFilter);
    leftLayout->addWidget(icoLbl);
  }
  auto *titleLbl = new QLabel(win->windowTitle(), leftCorner);
  titleLbl->setStyleSheet("font-weight: bold; font-size: 12px; color: #e0e0e0; background: transparent;");
  titleLbl->installEventFilter(dragFilter);
  leftLayout->addWidget(titleLbl);
  QObject::connect(win, &QWidget::windowTitleChanged, titleLbl, &QLabel::setText);
  mb->setCornerWidget(leftCorner, Qt::TopLeftCorner);

  QWidget *rightCorner = new QWidget(mb);
  rightCorner->setStyleSheet("background: transparent;");
  auto *rightLayout = new QHBoxLayout(rightCorner);
  rightLayout->setContentsMargins(4, 0, 8, 0);
  rightLayout->setSpacing(4);

  const QString normalBtnCss =
      "QPushButton { background: transparent; color: #aaaaaa; border: none; font-size: 12px; font-weight: bold; }"
      "QPushButton:hover { background-color: #2c2c2c; color: #ffffff; border-radius: 4px; }"
      "QPushButton:pressed { background-color: #3c3c3c; }";

  auto *minBtn = new QPushButton(QStringLiteral("—"), rightCorner);
  minBtn->setFixedSize(32, 28);
  minBtn->setCursor(Qt::PointingHandCursor);
  minBtn->setStyleSheet(normalBtnCss);
  QObject::connect(minBtn, &QPushButton::clicked, win, &QWidget::showMinimized);
  rightLayout->addWidget(minBtn);

  if (resizable) {
    auto *maxBtn = new QPushButton(QStringLiteral("□"), rightCorner);
    maxBtn->setFixedSize(32, 28);
    maxBtn->setCursor(Qt::PointingHandCursor);
    maxBtn->setStyleSheet(normalBtnCss);
    QObject::connect(maxBtn, &QPushButton::clicked, win, [win]() {
      if (win->isMaximized()) win->showNormal();
      else win->showMaximized();
    });
    rightLayout->addWidget(maxBtn);
  }

  auto *closeBtn = new QPushButton(QStringLiteral("✕"), rightCorner);
  closeBtn->setFixedSize(32, 28);
  closeBtn->setCursor(Qt::PointingHandCursor);
  closeBtn->setStyleSheet(
      "QPushButton { background: transparent; color: #aaaaaa; border: none; font-size: 12px; font-weight: bold; }"
      "QPushButton:hover { background-color: #e81123; color: #ffffff; border-radius: 4px; }"
      "QPushButton:pressed { background-color: #f1707a; }");
  QObject::connect(closeBtn, &QPushButton::clicked, win, &QWidget::close);
  rightLayout->addWidget(closeBtn);

  mb->setCornerWidget(rightCorner, Qt::TopRightCorner);
}
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent),
      ui(new Ui::MainWindow),
      m_engine(std::make_unique<BroadcastEngine>(this)),
      m_pstPreview(std::make_unique<LPreview>()),
      m_pgmPreview(std::make_unique<LPreview>()),
      m_telemetryTimer(new QTimer(this)),
      m_resourceMonitor(std::make_unique<ProcessResourceMonitor>()),
      m_autoSaveTimer(new QTimer(this)) {
    ui->setupUi(this);

    m_autoSaveTimer->setSingleShot(true);
    m_autoSaveTimer->setInterval(500);
    connect(m_autoSaveTimer, &QTimer::timeout, this, [this]() {
        flushAutoSave(true);
    });

    ui->mainVerticalSplitter->setStretchFactor(0, 5);
    ui->mainVerticalSplitter->setStretchFactor(1, 5);

    ui->channelsRowsLayout->setAlignment(Qt::AlignTop | Qt::AlignLeft);

    m_masterFaderWell = new SoundcraftFaderWell(true, true, ui->masterFaderWellHost);
    m_masterFaderWell->setOnValueChanged([this](int val) {
        ui->lblMasterDb->setText(SoundcraftFaderWell::formatGainDb(val));
        if (m_engine) {
            m_engine->setMasterGain(val);
            scheduleAutoSave();
        }
    });
    ui->masterFaderWellLayout->addWidget(m_masterFaderWell);

    m_dskButtons = {
        ui->btnDsk1, ui->btnDsk2, ui->btnDsk3, ui->btnDsk4,
        ui->btnDsk5, ui->btnDsk6, ui->btnDsk7, ui->btnDsk8
    };

    if (ui->statusbar) {
        ui->statusbar->setVisible(false);
    }
    if (ui->minimizedTrayFrame) {
        ui->minimizedTrayFrame->setVisible(false);
    }

    updateWindowTitle();
    ui->lblPstFormatInfo->setText(m_engine->masterFormatLabel());

    bindSignals();
    if (ui->comboQuickAddInput && ui->comboQuickAddInput->view()) {
        if (QWidget *popup = ui->comboQuickAddInput->view()->window()) {
            if (popup != this) {
                popup->installEventFilter(this);
            }
        }
    }
    if (ui->streamHealthFrame) {
        ui->streamHealthFrame->installEventFilter(this);
    }
    if (ui->streamHealthBar) {
        ui->streamHealthBar->installEventFilter(this);
    }
    if (ui->recStatusFrame) {
        ui->recStatusFrame->installEventFilter(this);
    }
    if (ui->extOutStatusFrame) {
        ui->extOutStatusFrame->installEventFilter(this);
    }
    if (ui->channelsScrollContents) {
        ui->channelsScrollContents->setAcceptDrops(true);
        ui->channelsScrollContents->installEventFilter(this);
    }

    bool hasCliProjectArg = false;
    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString &arg = args.at(i);
        if (!arg.startsWith(QLatin1Char('-')) &&
            arg.endsWith(QStringLiteral(".n2mix"), Qt::CaseInsensitive) &&
            QFileInfo::exists(arg)) {
            hasCliProjectArg = true;
            break;
        }
    }
    if (!hasCliProjectArg) {
        restoreAutoSavedSession();
    }

    updateWindowTitle();
    applyFramelessTitleBar(this);
    ui->lblPstFormatInfo->setText(m_engine->masterFormatLabel());

    switchWorkspaceTab(0);
    rebuildSequenceBar();
    rebuildMinimizedTray();
    for (int i = 0; i < 8; ++i) {
        updateOverlayButtonStyle(i);
    }
    refreshTallyAndLabels();
    refreshOutputToggleButtons();
    updateStreamHealthIndicator();
    updateRecordStatusIndicator();
    updateExtOutStatusIndicator();
    balanceBottomBarWings();
    syncMasterBusControls();

    QTimer::singleShot(50, this, &MainWindow::initializePreviews);

    connect(m_telemetryTimer, &QTimer::timeout, this, &MainWindow::onTelemetryTick);
    m_telemetryTimer->start(100);
}

MainWindow::~MainWindow() {
    if (m_autoSaveTimer) {
        m_autoSaveTimer->stop();
    }
    if (m_telemetryTimer) {
        m_telemetryTimer->stop();
    }
    if (m_resourceMonitor) {
        m_resourceMonitor->stop();
    }
    shutdownAutoSaveWorker();
    m_audioSettingsDialog.reset();
    m_subMixerDialog.reset();
    m_multiviewDialog.reset();
    for (ChannelCardWidget *card : m_channelCards) {
        if (card) {
            card->detachPreview();
        }
    }
    m_channelCards.clear();
    m_audioStrips.clear();

    if (m_pstPreview) {
        m_pstPreview->previewObject(nullptr);
        m_pstPreview->clear();
        m_pstPreview.reset();
    }
    if (m_pgmPreview) {
        m_pgmPreview->previewObject(nullptr);
        m_pgmPreview->clear();
        m_pgmPreview.reset();
    }
    m_engine.reset();
    delete ui;
}

void MainWindow::initializePreviews() {
    if (m_previewsInitialized || !m_engine)
        return;
    m_previewsInitialized = true;

    m_pstPreview->setProps("ui_framework", "qt");
    m_pstPreview->setProps("maintain_ar", "true");
    m_pstPreview->setProps("audio_meter", "true");
    m_pstPreview->setProps("audio_monitor_mode", "broadcast_pairs");
    m_pstPreview->previewEnable(ui->pstVideoWidget, false, true);
    syncPreviewMonitorSource();

    m_pgmPreview->setProps("ui_framework", "qt");
    m_pgmPreview->setProps("maintain_ar", "true");
    m_pgmPreview->setProps("audio_meter", "true");
    m_pgmPreview->setProps("audio_monitor_mode", "broadcast_pairs");
    m_pgmPreview->setProps("timecode.preview", "false");
    const bool pgmAud = m_engine->isMainAudioPreviewEnabled() && m_engine->soloPreviewChannelId().isEmpty();
    m_pgmPreview->previewEnable(ui->pgmVideoWidget, pgmAud, true);
    LObject *pgmBusObj = m_engine->outputMixer(m_monitoredPgmBus);
    m_engine->refreshOutputRouting();
    m_pgmPreview->previewObject(pgmBusObj);

    updateMonitorAspectRatio(true);
}

void MainWindow::bindSignals() {
    // File menu
    connect(ui->actionNewProject, &QAction::triggered, this, &MainWindow::onNewProject);
    connect(ui->actionOpenProject, &QAction::triggered, this, &MainWindow::onOpenProject);
    connect(ui->actionSaveProject, &QAction::triggered, this, &MainWindow::onSaveProject);
    connect(ui->actionSaveProjectAs, &QAction::triggered, this, &MainWindow::onSaveProjectAs);
    connect(ui->actionQuit, &QAction::triggered, this, &QWidget::close);

    // Inputs & Settings + quick settings buttons
    addAction(ui->actionAddSource);
    addAction(ui->actionMultiviewScopes);
    connect(ui->actionAddSource, &QAction::triggered, this, &MainWindow::onAddInputClicked);
    connect(ui->actionAddInputVideo, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::Video); });
    connect(ui->actionAddInputList, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::List); });
    connect(ui->actionAddInputCamera, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::Camera); });
    connect(ui->actionAddInputNetwork, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::NetworkCapture); });
    connect(ui->actionAddInputStream, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::Stream); });
    connect(ui->actionAddInputImage, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::Image); });
    connect(ui->actionAddInputAudio, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::AudioInput); });
    connect(ui->actionAddInputGfx, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::Gfx); });
    connect(ui->actionAddInputCg, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::Cg); });
    connect(ui->actionAddInputScene, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::MixerScene); });
    connect(ui->actionAddInputMatte, &QAction::triggered, this, [this]() { openAddInputForCategory(InputType::MatteBars); });
    connect(ui->comboQuickAddInput, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (!m_engine)
            return;
        if (idx <= 0) {
            onAddInputClicked();
            return;
        }
        ui->comboQuickAddInput->blockSignals(true);
        ui->comboQuickAddInput->setCurrentIndex(0);
        ui->comboQuickAddInput->blockSignals(false);
        openAddInputForCategory(static_cast<InputType>(idx - 1));
    });

    connect(ui->actionSettings, &QAction::triggered, this, [this]() { onOpenOutputSettingsTab(0); });
    connect(ui->btnAtemSettings, &QToolButton::clicked, this, [this]() { onOpenOutputSettingsTab(0); });

    connect(ui->btnRecSettings, &QPushButton::clicked, this, &MainWindow::onRecDropdownClicked);
    connect(ui->btnStreamSettings, &QPushButton::clicked, this, &MainWindow::onStreamDropdownClicked);
    connect(ui->btnStreamHealth, &QPushButton::clicked, this, &MainWindow::onStreamHealthDropdownClicked);
    connect(ui->btnRecStatus, &QPushButton::clicked, this, &MainWindow::onRecStatusDropdownClicked);
    connect(ui->btnExtOutStatus, &QPushButton::clicked, this, &MainWindow::onExtOutStatusDropdownClicked);
    connect(ui->comboPgmOutputBus, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onPgmOutputBusChanged);
    connect(ui->btnExtOutSettings, &QPushButton::clicked, this, &MainWindow::onExtOutDropdownClicked);

    connect(ui->actionMultiviewScopes, &QAction::triggered, this, &MainWindow::onOpenMultiviewScopes);

    // Help menu
    connect(ui->actionAbout, &QAction::triggered, this, &MainWindow::onShowAboutDialog);

    // Switcher Transitions
    connect(ui->btnCut, &QPushButton::clicked, this, &MainWindow::onCutClicked);
    connect(ui->btnAuto, &QPushButton::clicked, this, &MainWindow::onAutoClicked);
    connect(ui->tbarSlider, &QSlider::valueChanged, this, &MainWindow::onTBarMoved);
    connect(ui->comboTransitionType, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onTransitionTypeChanged);
    connect(ui->spinTransitionMs, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        if (m_engine && ui->comboTransitionType->currentIndex() == 8) {
            m_engine->setStingerConfig(m_engine->stingerPath(), val);
        }
        scheduleAutoSave();
    });
    connect(ui->chkOverlayFade, &QCheckBox::toggled, this, [this](bool) {
        scheduleAutoSave();
    });

    // Overlays 1..8
    for (int i = 0; i < 8; ++i) {
        connect(m_dskButtons[i], &QPushButton::clicked, this, [this, i]() {
            onOverlayButtonClicked(i);
        });
        m_dskButtons[i]->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_dskButtons[i], &QWidget::customContextMenuRequested, this, [this, i](const QPoint &pos) {
            if (!m_engine || !m_dskButtons[i])
                return;
            QMenu menu(this);
            const OverlaySlot &slot = m_engine->overlaySlot(i);
            const bool slotBusy = m_engine->isOverlayActive(i) || m_engine->isOverlayOutPending(i);
            if (!slot.sourceId.isEmpty()) {
                QAction *clearAct = menu.addAction(tr("Unassign Overlay %1").arg(i + 1));
                clearAct->setEnabled(!slotBusy);
                connect(clearAct, &QAction::triggered, this, [this, i]() {
                    if (m_engine)
                        m_engine->unassignOverlay(i);
                });
                menu.addSeparator();
            }
            bool anyOverlayCapable = false;
            for (const auto &ch : m_engine->channels()) {
                if (!ch->canOverlay())
                    continue;
                anyOverlayCapable = true;
                const QString cid = ch->id();
                const int existingOv = m_engine->findOverlayForChannel(cid);
                const bool assignedToOther = (existingOv >= 0 && existingOv != i);
                const bool slotOwnedByOther = (!slot.sourceId.isEmpty() && slot.sourceId != cid);
                QAction *act = menu.addAction(
                    assignedToOther
                        ? tr("Assign: %1  [%2]  (In Overlay %3)").arg(ch->name(), ch->typeBadgeText()).arg(existingOv + 1)
                        : tr("Assign: %1  [%2]").arg(ch->name(), ch->typeBadgeText()));
                act->setCheckable(true);
                act->setChecked(slot.sourceId == cid);
                act->setEnabled(!slotBusy && !slotOwnedByOther && !assignedToOther);
                connect(act, &QAction::triggered, this, [this, i, cid]() {
                    if (m_engine) {
                        m_engine->assignOverlay(i, cid, QString(), m_engine->overlayDurationMs());
                        for (int k = 0; k < 8; ++k) {
                            updateOverlayButtonStyle(k);
                        }
                        for (ChannelCardWidget *card : m_channelCards) {
                            card->refreshOverlayButtons();
                        }
                    }
                });
            }
            if (!anyOverlayCapable) {
                QAction *hint = menu.addAction(tr("No GFX or Mixer / Scene inputs available"));
                hint->setEnabled(false);
            }
            menu.exec(m_dskButtons[i]->mapToGlobal(pos));
        });
    }

    // Master Output Toggles
    connect(ui->btnRecToggle, &QPushButton::clicked, this, &MainWindow::onRecToggleClicked);
    connect(ui->btnStreamToggle, &QPushButton::clicked, this, &MainWindow::onStreamToggleClicked);
    connect(ui->btnExtOutToggle, &QPushButton::clicked, this, &MainWindow::onExtOutToggleClicked);

    // Audio console
    connect(ui->comboMasterChannels, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_engine)
            return;
        static const int kMasterCounts[] = {2, 4, 6, 8, 16};
        const int wantCh = kMasterCounts[std::clamp(idx, 0, 4)];
        if (m_engine->masterAudioChannels() != wantCh) {
            m_engine->setMasterAudioChannels(wantCh);
        }
    });
    connect(ui->btnMasterPvw, &QPushButton::toggled, this, [this](bool on) {
        if (m_engine) {
            if (on && !m_engine->soloPreviewChannelId().isEmpty()) {
                m_engine->setSoloPreviewChannelId(QString());
            }
            m_engine->setMainAudioPreviewEnabled(on);
            scheduleAutoSave();
        }
    });
    connect(ui->btnMasterMute, &QPushButton::toggled, this, &MainWindow::onMasterMuteToggled);

    // Splitters & bottom tabs
    connect(ui->mainVerticalSplitter, &QSplitter::splitterMoved, this, [this](int, int) {
        updateMonitorAspectRatio(false);
    });
    connect(ui->btnAtemTabInputs, &QToolButton::clicked, this, [this]() {
        switchWorkspaceTab(0);
    });
    connect(ui->btnAtemTabAudio, &QToolButton::clicked, this, [this]() {
        switchWorkspaceTab(1);
    });
    connect(ui->bottomWorkspaceTabs, &QStackedWidget::currentChanged, this, [this](int) {
        relayoutChannelGrid();
        QTimer::singleShot(0, this, [this]() {
            relayoutChannelGrid();
        });
    });

    // Sequence bar & card collapse/minimize controls
    connect(ui->btnSeqAllInputs, &QPushButton::clicked, this, [this]() {
        if (m_engine) {
            m_engine->setActiveSequenceId(QString());
            rebuildSequenceBar();
        }
    });
    connect(ui->btnAddSequence, &QPushButton::clicked, this, [this]() {
        if (!m_engine)
            return;
        bool ok = false;
        const QString defName = tr("Sequence %1").arg(m_engine->sequences().size() + 1);
        const QString entered = QInputDialog::getText(
            this, tr("New Sequence"), tr("Sequence Name:"), QLineEdit::Normal, defName, &ok);
        if (!ok)
            return;
        const QString sid = m_engine->addSequence(entered);
        if (!sid.isEmpty()) {
            m_engine->setActiveSequenceId(sid);
            scheduleAutoSave();
        }
    });
    connect(ui->btnActiveSeqLock, &QPushButton::clicked, this, [this](bool checked) {
        if (!m_engine || m_engine->activeSequenceId().isEmpty())
            return;
        m_engine->setSequenceLocked(m_engine->activeSequenceId(), checked);
        scheduleAutoSave();
    });
    connect(ui->btnCollapseAllCards, &QPushButton::clicked, this, [this]() {
        if (!m_engine)
            return;
        for (const auto &ch : m_engine->channels()) {
            if (ch && isChannelVisibleInActiveSequence(ch->id()) && !ch->isCardMinimized()) {
                ch->setCardCollapsed(true);
            }
        }
        m_lastGridSignature.clear();
        relayoutChannelGrid();
        scheduleAutoSave();
    });
    connect(ui->btnExpandAllCards, &QPushButton::clicked, this, [this]() {
        if (!m_engine)
            return;
        for (const auto &ch : m_engine->channels()) {
            if (ch && isChannelVisibleInActiveSequence(ch->id()) && !ch->isCardMinimized()) {
                ch->setCardCollapsed(false);
            }
        }
        m_lastGridSignature.clear();
        relayoutChannelGrid();
        scheduleAutoSave();
    });
    connect(ui->btnRestoreAllMinimized, &QPushButton::clicked, this, [this]() {
        if (!m_engine)
            return;
        for (const auto &ch : m_engine->channels()) {
            if (ch && isChannelVisibleInActiveSequence(ch->id())) {
                ch->setCardMinimized(false);
            }
        }
        m_lastGridSignature.clear();
        relayoutChannelGrid();
        scheduleAutoSave();
    });

    // Engine notifications
    connect(m_engine.get(), &BroadcastEngine::masterFormatChanged, this, [this](const QString &label) {
        ui->lblPstFormatInfo->setText(label);
        updateMonitorAspectRatio(true);
        syncMasterBusControls();
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::masterAudioChannelsChanged, this, [this](int) {
        syncMasterBusControls();
        for (AudioStripWidget *strip : m_audioStrips) {
            strip->syncFromStrip();
        }
        if (m_subMixerDialog && m_subMixerDialog->isVisible()) {
            m_subMixerDialog->syncControls();
        }
        if (m_audioSettingsDialog && m_audioSettingsDialog->isVisible()) {
            m_audioSettingsDialog->syncFromStrip();
        }
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::audioRoutingChanged, this, [this](const QString &cid) {
        for (AudioStripWidget *strip : m_audioStrips) {
            if (strip && strip->channelId() == cid) {
                strip->syncFromStrip();
            }
        }
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::audioPreviewStateChanged, this, [this]() {
        syncMasterBusControls();
        for (AudioStripWidget *strip : m_audioStrips) {
            strip->syncFromStrip();
        }
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::projectAboutToReset, this, [this]() {
        detachAllChannelViews();
    });
    connect(m_engine.get(), &BroadcastEngine::channelAboutToBeRemoved, this, [this](const QString &channelId) {
        if (m_engine && m_pstPreview && m_boundPstObject) {
            if (ChannelStrip *rem = m_engine->findChannel(channelId)) {
                if (rem->outputObject() == m_boundPstObject || rem->rawSource() == m_boundPstObject) {
                    m_boundPstObject = nullptr;
                    m_pstPreview->previewObject(nullptr);
                    m_pstPreview->clear();
                }
            }
        }
        for (ChannelCardWidget *card : m_channelCards) {
            if (card && card->channelId() == channelId) {
                card->detachPreview();
            }
        }
        for (AudioStripWidget *strip : m_audioStrips) {
            if (strip && strip->channelId() == channelId) {
                strip->detachStrip();
            }
        }
        if (m_audioSettingsDialog && m_audioSettingsDialog->channelId() == channelId) {
            m_audioSettingsDialog->close();
            m_audioSettingsDialog.reset();
        }
    });
    connect(m_engine.get(), &BroadcastEngine::channelsChanged, this, [this]() {
        rebuildSequenceBar();
        rebuildChannelViews();
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::sequencesChanged, this, [this]() {
        rebuildSequenceBar();
        m_lastGridSignature.clear();
        relayoutChannelGrid();
        refreshTallyAndLabels();
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::tallyChanged, this, [this]() {
        refreshTallyAndLabels();
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::dskStateChanged, this, [this](int idx, bool) {
        updateOverlayButtonStyle(idx);
        for (ChannelCardWidget *card : m_channelCards) {
            card->refreshState();
        }
        scheduleAutoSave();
    });
    connect(m_engine.get(), &BroadcastEngine::recordingStateChanged, this, [this](bool) {
        updateRecordStatusIndicator();
        refreshOutputToggleButtons();
    });
    connect(m_engine.get(), &BroadcastEngine::streamingStateChanged, this, [this](bool) {
        updateStreamHealthIndicator();
        refreshOutputToggleButtons();
    });
    connect(m_engine.get(), &BroadcastEngine::externalOutputStateChanged, this, [this](bool) {
        updateExtOutStatusIndicator();
        refreshOutputToggleButtons();
        scheduleAutoSave();
    });
}

void MainWindow::updateWindowTitle() {
    const QString ver = QStringLiteral(APP_VERSION);
    const QString proj = m_engine && !m_engine->currentProjectPath().isEmpty()
                             ? QFileInfo(m_engine->currentProjectPath()).fileName()
                             : QStringLiteral("Untitled.n2mix");
    setWindowTitle(QString("now2mix - %1 - %2 | [now2media]").arg(ver, proj));
}

bool MainWindow::openFile(const QString &filePath) {
    if (!m_engine || filePath.isEmpty())
        return false;
    const QFileInfo fi(filePath);
    if (fi.suffix().compare("n2mix", Qt::CaseInsensitive) != 0)
        return false;
    if (m_audioSettingsDialog) {
        m_audioSettingsDialog->close();
        m_audioSettingsDialog.reset();
    }
    if (m_subMixerDialog) {
        m_subMixerDialog->close();
        m_subMixerDialog.reset();
    }
    if (m_audioSettingsDialog) {
        m_audioSettingsDialog->close();
        m_audioSettingsDialog.reset();
    }
    m_restoringSession = true;
    const bool loaded = m_engine->loadProject(filePath);
    m_restoringSession = false;
    if (!loaded)
        return false;

    for (int i = 0; i < 8; ++i)
        updateOverlayButtonStyle(i);
    syncTransitionControlsFromEngine();
    onPgmOutputBusChanged(m_monitoredPgmBus);
    updateRecordStatusIndicator();
    updateExtOutStatusIndicator();
    syncMasterBusControls();
    updateWindowTitle();
    flushAutoSave(false);
    statusBar()->showMessage(tr("Loaded project: %1").arg(fi.fileName()), 4000);
    return true;
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    if (!m_initialLayoutApplied) {
        m_initialLayoutApplied = true;
        QTimer::singleShot(0, this, [this]() {
            updateMonitorAspectRatio(true);
            relayoutChannelGrid();
        });
    } else {
        updateMonitorAspectRatio(true);
    }
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    updateMonitorAspectRatio(true);
    relayoutChannelGrid();
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event && event->type() == QEvent::WindowStateChange) {
        QTimer::singleShot(0, this, [this]() {
            updateMonitorAspectRatio(true);
            relayoutChannelGrid();
        });
    }
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (event && ui) {
        if (ui->comboQuickAddInput && ui->comboQuickAddInput->view() &&
            watched == ui->comboQuickAddInput->view()->window() &&
            event->type() == QEvent::Show) {
            QPointer<QWidget> popup = ui->comboQuickAddInput->view()->window();
            QPointer<QComboBox> combo = ui->comboQuickAddInput;
            auto positionUpward = [popup, combo]() {
                if (!popup || !combo)
                    return;
                const QPoint topLeft = combo->mapToGlobal(QPoint(0, 0));
                const int h = popup->height() > 0 ? popup->height() : popup->sizeHint().height();
                int x = topLeft.x();
                int y = topLeft.y() - h - 2;
                if (QScreen *scr = combo->screen()) {
                    const QRect avail = scr->availableGeometry();
                    x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - popup->width()));
                    y = std::max(avail.top(), y);
                }
                popup->move(x, y);
            };
            positionUpward();
            QTimer::singleShot(0, this, [popup, combo, positionUpward]() {
                if (popup && popup->isVisible() && combo) {
                    if (popup->pos().y() >= combo->mapToGlobal(QPoint(0, 0)).y()) {
                        positionUpward();
                    }
                }
            });
        } else if ((watched == ui->streamHealthFrame || watched == ui->streamHealthBar) &&
                   event->type() == QEvent::MouseButtonRelease) {
            onStreamHealthDropdownClicked();
            return true;
        } else if (watched == ui->recStatusFrame && event->type() == QEvent::MouseButtonRelease) {
            onRecStatusDropdownClicked();
            return true;
        } else if (watched == ui->extOutStatusFrame && event->type() == QEvent::MouseButtonRelease) {
            onExtOutStatusDropdownClicked();
            return true;
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            if (auto *seqBtn = qobject_cast<QPushButton *>(watched)) {
                const QString seqId = seqBtn->property("seqId").toString();
                if (!seqId.isEmpty()) {
                    auto *me = static_cast<QMouseEvent *>(event);
                    if (me->button() == Qt::LeftButton) {
                        promptRenameSequence(seqId);
                        return true;
                    }
                }
            }
        } else if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
            auto *de = static_cast<QDragMoveEvent *>(event);
            if (de->mimeData() && de->mimeData()->hasFormat("application/x-now2mix-channel")) {
                if (auto *seqBtn = qobject_cast<QPushButton *>(watched)) {
                    const QString seqId = seqBtn->property("seqId").toString();
                    if (!seqId.isEmpty() && m_engine && !m_engine->isSequenceLocked(seqId)) {
                        de->acceptProposedAction();
                        return true;
                    }
                } else if (watched == ui->channelsScrollContents && m_engine) {
                    if (m_engine->activeSequenceId().isEmpty() ||
                        !m_engine->isSequenceLocked(m_engine->activeSequenceId())) {
                        de->acceptProposedAction();
                        return true;
                    }
                }
            }
        } else if (event->type() == QEvent::Drop) {
            auto *de = static_cast<QDropEvent *>(event);
            if (de->mimeData() && de->mimeData()->hasFormat("application/x-now2mix-channel") && m_engine) {
                const QString draggedId = QString::fromUtf8(de->mimeData()->data("application/x-now2mix-channel"));
                if (auto *seqBtn = qobject_cast<QPushButton *>(watched)) {
                    const QString seqId = seqBtn->property("seqId").toString();
                    if (!seqId.isEmpty() && !m_engine->isSequenceLocked(seqId)) {
                        de->acceptProposedAction();
                        m_engine->addChannelToSequence(seqId, draggedId);
                        scheduleAutoSave();
                        return true;
                    }
                } else if (watched == ui->channelsScrollContents) {
                    if (m_engine->activeSequenceId().isEmpty() ||
                        !m_engine->isSequenceLocked(m_engine->activeSequenceId())) {
                        de->acceptProposedAction();
                        m_engine->reorderChannelInActiveView(draggedId, QString(), true);
                        scheduleAutoSave();
                        return true;
                    }
                }
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::switchWorkspaceTab(int index) {
    const int target = std::clamp(index, 0, 1);
    if (ui->bottomWorkspaceTabs->currentIndex() != target) {
        ui->bottomWorkspaceTabs->setCurrentIndex(target);
    }

    auto makeTintedIcon = [](const QString &resPath, const QColor &color) -> QIcon {
        QPixmap pm = QIcon(resPath).pixmap(36, 36);
        if (pm.isNull())
            return QIcon(resPath);
        QPainter p(&pm);
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(pm.rect(), color);
        p.end();
        return QIcon(pm);
    };

    static const char *kAtemTabSelected =
        "QToolButton {"
        " background-color: #08090c;"
        " color: #f97316;"
        " border: none;"
        " border-left: 1px solid #2a2d36;"
        " border-right: 1px solid #2a2d36;"
        " font-size: 11px; font-weight: bold;"
        " padding-top: 5px; padding-bottom: 3px;"
        "}";

    static const char *kAtemTabIdle =
        "QToolButton {"
        " background-color: transparent;"
        " color: #a1a1aa;"
        " border: none;"
        " font-size: 11px; font-weight: normal;"
        " padding-top: 5px; padding-bottom: 3px;"
        "}"
        "QToolButton:hover {"
        " background-color: rgba(255, 255, 255, 0.04);"
        " color: #e4e4e7;"
        "}";

    const bool onInputs = (target == 0);
    ui->btnAtemTabInputs->blockSignals(true);
    ui->btnAtemTabInputs->setChecked(onInputs);
    ui->btnAtemTabInputs->blockSignals(false);
    ui->btnAtemTabInputs->setStyleSheet(QString::fromLatin1(onInputs ? kAtemTabSelected : kAtemTabIdle));
    ui->btnAtemTabInputs->setIcon(makeTintedIcon(QStringLiteral(":/icons/layers.svg"),
                                                 onInputs ? QColor(249, 115, 22) : QColor(161, 161, 170)));

    ui->btnAtemTabAudio->blockSignals(true);
    ui->btnAtemTabAudio->setChecked(!onInputs);
    ui->btnAtemTabAudio->blockSignals(false);
    ui->btnAtemTabAudio->setStyleSheet(QString::fromLatin1(!onInputs ? kAtemTabSelected : kAtemTabIdle));
    ui->btnAtemTabAudio->setIcon(makeTintedIcon(QStringLiteral(":/icons/audio.svg"),
                                                !onInputs ? QColor(249, 115, 22) : QColor(161, 161, 170)));

    ui->btnAtemSettings->setStyleSheet(QString::fromLatin1(kAtemTabIdle));
    ui->btnAtemSettings->setIcon(makeTintedIcon(QStringLiteral(":/icons/settings.svg"), QColor(161, 161, 170)));
}

void MainWindow::updateMonitorAspectRatio(bool updateSplitterBounds) {
    if (!ui || !ui->centralwidget || !ui->topControlWidget)
        return;

    constexpr double kAspect16x9 = 16.0 / 9.0;
    constexpr int kGroupHorizChrome = 16;      // 2px border*2 + 6px margin*2
    constexpr int kMinBottomPanelH = 230;

    const int bottomBarH = ui->atemBottomBar ? ui->atemBottomBar->height() : 48;
    const int totalW = ui->centralwidget->width() - 16;
    const int totalH = ui->centralwidget->height() - bottomBarH - 12;
    if (totalW <= 400 || totalH <= 300)
        return;

    const int centerW = ui->centerTransitionWidget->width();
    const int columnsSpacing = ui->topMonitorsLayout->spacing() * 2;

    // Measure QGroupBox vertical chrome
    const int measuredChrome = ui->pstGroupBox->sizeHint().height() - ui->pstVideoWidget->height();
    const int groupVertChrome = std::clamp(measuredChrome, 36, 72);
    const int centerMinH = std::max(180 + groupVertChrome, ui->centerTransitionWidget->minimumSizeHint().height());

    // Full width-driven 16:9 size
    const int maxSlotW = std::max(336, (totalW - centerW - columnsSpacing) / 2);
    const int fullVidW = std::max(320, maxSlotW - kGroupHorizChrome);
    const int fullVidH = qRound(static_cast<double>(fullVidW) / kAspect16x9);
    const int fullWidthTopH = std::max(centerMinH, fullVidH + groupVertChrome);

    // Exact 2-row boundary for Inputs panel (Sequence Bar + 2 full rows + optional Minimized Tray).
    // Dragging the splitter UPWARD stops here so PVW/PGM never shrinks smaller than the 2-row boundary.
    const int trayExtraH = (ui->minimizedTrayFrame && !ui->minimizedTrayFrame->isHidden()) ? 33 : 0;
    const int twoRowsBottomH = 524 + trayExtraH;
    const int twoRowsTopH = (totalH >= 860)
                                ? std::clamp(totalH - twoRowsBottomH, centerMinH, fullWidthTopH)
                                : ((totalH >= 760)
                                       ? std::clamp(totalH - 480, centerMinH, fullWidthTopH)
                                       : centerMinH);
    const int maxDownwardTopH = std::max(twoRowsTopH, std::min(fullWidthTopH, totalH - kMinBottomPanelH));

    int vidW = fullVidW;
    int vidH = fullVidH;

    if (updateSplitterBounds) {
        ui->topControlWidget->setMinimumHeight(twoRowsTopH);
        ui->topControlWidget->setMaximumHeight(maxDownwardTopH);

        const int targetVidH = std::max(180, twoRowsTopH - groupVertChrome);
        if (vidH > targetVidH) {
            vidH = targetVidH;
            vidW = qRound(static_cast<double>(vidH) * kAspect16x9);
            vidH = qRound(static_cast<double>(vidW) / kAspect16x9);
        }

        const int splitterH = std::max(twoRowsTopH + kMinBottomPanelH, ui->mainVerticalSplitter->height());
        ui->mainVerticalSplitter->setSizes({twoRowsTopH, std::max(kMinBottomPanelH, splitterH - twoRowsTopH)});
    } else {
        // Scale 16:9 between the 2-row upward stop (twoRowsTopH) and full-width downward stop
        const int curTopH = std::clamp(ui->topControlWidget->height(), twoRowsTopH, maxDownwardTopH);
        const int splitterVidH = std::max(180, curTopH - groupVertChrome);
        vidH = splitterVidH;
        vidW = qRound(static_cast<double>(vidH) * kAspect16x9);
        if (vidW > fullVidW) {
            vidW = fullVidW;
            vidH = fullVidH;
        }
    }

    const QSize videoSize(vidW, vidH);
    if (ui->pstVideoWidget->size() != videoSize)
        ui->pstVideoWidget->setFixedSize(videoSize);
    if (ui->pgmVideoWidget->size() != videoSize)
        ui->pgmVideoWidget->setFixedSize(videoSize);

    const int groupW = vidW + kGroupHorizChrome;
    if (ui->pstGroupBox->width() != groupW)
        ui->pstGroupBox->setFixedWidth(groupW);
    if (ui->pgmGroupBox->width() != groupW)
        ui->pgmGroupBox->setFixedWidth(groupW);

    balanceBottomBarWings();
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (m_engine && (m_engine->isRecording() || m_engine->isStreaming())) {
        const auto ans = QMessageBox::question(
            this,
            tr("Active Broadcast / Recording"),
            tr("Recording or live streaming is currently active. Closing now will stop them. Continue?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }
    if (m_autoSaveTimer) {
        m_autoSaveTimer->stop();
    }
    if (m_telemetryTimer) {
        m_telemetryTimer->stop();
    }
    if (m_resourceMonitor) {
        m_resourceMonitor->stop();
    }
    shutdownAutoSaveWorker();
    flushAutoSave(false);
    m_isClosing = true;
    if (m_audioSettingsDialog) {
        m_audioSettingsDialog->close();
    }
    if (m_subMixerDialog) {
        m_subMixerDialog->close();
    }
    if (m_multiviewDialog) {
        m_multiviewDialog->close();
    }
    if (m_engine) {
        m_engine->stopAllExternalOutputs();
    }
    for (ChannelCardWidget *card : m_channelCards) {
        if (card) {
            card->detachPreview();
        }
    }
    if (m_pstPreview) {
        m_pstPreview->previewObject(nullptr);
        m_pstPreview->clear();
        m_boundPstObject = nullptr;
    }
    if (m_pgmPreview) {
        m_pgmPreview->previewObject(nullptr);
        m_pgmPreview->clear();
    }
    event->accept();
}

void MainWindow::detachAllChannelViews() {
    if (m_pstPreview) {
        m_boundPstObject = nullptr;
        m_pstPreview->previewObject(nullptr);
        m_pstPreview->clear();
    }
    if (m_subMixerDialog) {
        m_subMixerDialog->close();
        m_subMixerDialog.reset();
    }
    if (m_audioSettingsDialog) {
        m_audioSettingsDialog->close();
        m_audioSettingsDialog.reset();
    }
    for (ChannelCardWidget *card : m_channelCards) {
        if (card) {
            card->detachPreview();
            card->setParent(ui->channelsScrollContents);
            delete card;
        }
    }
    m_channelCards.clear();
    if (m_channelsTrailingSpacer) {
        ui->channelsRowsLayout->removeItem(m_channelsTrailingSpacer);
        delete m_channelsTrailingSpacer;
        m_channelsTrailingSpacer = nullptr;
    }
    for (QWidget *rowW : m_gridRowWidgets) {
        ui->channelsRowsLayout->removeWidget(rowW);
        delete rowW;
    }
    m_gridRowWidgets.clear();
    for (AudioStripWidget *strip : m_audioStrips) {
        if (strip) {
            strip->detachStrip();
            ui->audioStripsHorizontalLayout->removeWidget(strip);
            delete strip;
        }
    }
    m_audioStrips.clear();
    if (m_audioTrailingSpacer) {
        ui->audioStripsHorizontalLayout->removeItem(m_audioTrailingSpacer);
        delete m_audioTrailingSpacer;
        m_audioTrailingSpacer = nullptr;
    }
    m_lastGridSignature.clear();
}

void MainWindow::rebuildChannelViews() {
    // Reparent all existing cards back to channelsScrollContents before deleting row containers
    // so live cards can be reused in-place without recreating OpenGL/SDL/preview threads.
    for (ChannelCardWidget *card : m_channelCards) {
        if (card) {
            card->setParent(ui->channelsScrollContents);
        }
    }

    if (m_channelsTrailingSpacer) {
        ui->channelsRowsLayout->removeItem(m_channelsTrailingSpacer);
        delete m_channelsTrailingSpacer;
        m_channelsTrailingSpacer = nullptr;
    }
    for (QWidget *rowW : m_gridRowWidgets) {
        ui->channelsRowsLayout->removeWidget(rowW);
        delete rowW;
    }
    m_gridRowWidgets.clear();

    if (m_audioTrailingSpacer) {
        ui->audioStripsHorizontalLayout->removeItem(m_audioTrailingSpacer);
        delete m_audioTrailingSpacer;
        m_audioTrailingSpacer = nullptr;
    }
    for (AudioStripWidget *strip : m_audioStrips) {
        if (strip) {
            ui->audioStripsHorizontalLayout->removeWidget(strip);
        }
    }

    if (!m_engine) {
        for (ChannelCardWidget *card : m_channelCards) {
            if (card)
                card->detachPreview();
            delete card;
        }
        m_channelCards.clear();
        for (AudioStripWidget *strip : m_audioStrips) {
            delete strip;
        }
        m_audioStrips.clear();
        return;
    }

    std::vector<ChannelCardWidget *> oldCards = std::move(m_channelCards);
    m_channelCards.clear();
    std::vector<AudioStripWidget *> oldAudioStrips = std::move(m_audioStrips);
    m_audioStrips.clear();

    for (const auto &chPtr : m_engine->channels()) {
        ChannelStrip *ch = chPtr.get();

        ChannelCardWidget *card = nullptr;
        for (auto &cand : oldCards) {
            if (cand && !cand->isDetached() && cand->strip() == ch) {
                card = cand;
                cand = nullptr;
                break;
            }
        }
        if (card) {
            card->rebindPreviewSource();
            card->refreshState();
        } else {
            card = new ChannelCardWidget(m_engine.get(), ch, ui->channelsScrollContents);
            connect(card, &ChannelCardWidget::settingsRequested, this, &MainWindow::onOpenChannelSettings);
            connect(card, &ChannelCardWidget::playlistEditRequested, this, &MainWindow::onOpenPlaylistEditor);
            connect(card, &ChannelCardWidget::gfxEditRequested, this, &MainWindow::onOpenGfxEditor);
            connect(card, &ChannelCardWidget::cgEditRequested, this, &MainWindow::onOpenCgEditor);
            connect(card, &ChannelCardWidget::sceneLayersRequested, this, &MainWindow::onOpenSceneLayers);
            connect(card, &ChannelCardWidget::audioSettingsRequested, this, &MainWindow::onOpenAudioSettings);
            connect(card, &ChannelCardWidget::removeRequested, this, &MainWindow::onRemoveChannel, Qt::QueuedConnection);
            connect(card, &ChannelCardWidget::autoTransitionRequested, this, &MainWindow::onCardAutoTransition);
            connect(card, &ChannelCardWidget::cardLayoutStateChanged, this, [this]() {
                m_lastGridSignature.clear();
                relayoutChannelGrid();
                scheduleAutoSave();
            });
            connect(card, &ChannelCardWidget::reorderRequested, this,
                    [this](const QString &draggedId, const QString &targetId, bool insertAfter) {
                        if (m_engine && m_engine->reorderChannelInActiveView(draggedId, targetId, insertAfter)) {
                            scheduleAutoSave();
                        }
                    });
        }
        m_channelCards.push_back(card);

        if (ch->hasAudio()) {
            AudioStripWidget *aStrip = nullptr;
            for (auto &cand : oldAudioStrips) {
                if (cand && cand->strip() == ch) {
                    aStrip = cand;
                    cand = nullptr;
                    break;
                }
            }
            if (aStrip) {
                aStrip->syncFromStrip();
            } else {
                aStrip = new AudioStripWidget(m_engine.get(), ch, ui->audioStripsContents);
                connect(aStrip, &AudioStripWidget::audioSettingsRequested, this, &MainWindow::onOpenAudioSettings);
                connect(aStrip, &AudioStripWidget::subMixerRequested, this, &MainWindow::onOpenSubChannelMixer);
            }
            ui->audioStripsHorizontalLayout->addWidget(aStrip);
            m_audioStrips.push_back(aStrip);
        }
    }

    for (ChannelCardWidget *staleCard : oldCards) {
        if (staleCard) {
            staleCard->detachPreview();
            staleCard->hide();
            staleCard->deleteLater();
        }
    }
    for (AudioStripWidget *staleStrip : oldAudioStrips) {
        if (staleStrip) {
            staleStrip->detachStrip();
            staleStrip->hide();
            staleStrip->deleteLater();
        }
    }

    m_audioTrailingSpacer = new QSpacerItem(20, 20, QSizePolicy::Expanding, QSizePolicy::Minimum);
    ui->audioStripsHorizontalLayout->addItem(m_audioTrailingSpacer);

    m_lastGridCols = 0;
    m_lastGridSignature.clear();
    relayoutChannelGrid();
    refreshTallyAndLabels();
    syncMasterBusControls();
    for (int i = 0; i < 8; ++i)
        updateOverlayButtonStyle(i);
}

bool MainWindow::isChannelVisibleInActiveSequence(const QString &channelId) const {
    if (!m_engine)
        return true;
    const QString activeSeqId = m_engine->activeSequenceId();
    if (activeSeqId.isEmpty())
        return true;
    return m_engine->isChannelInSequence(activeSeqId, channelId);
}

void MainWindow::rebuildSequenceBar() {
    if (!ui || !ui->sequenceTabsLayout || !m_engine)
        return;

    for (QPushButton *btn : m_sequenceButtons) {
        ui->sequenceTabsLayout->removeWidget(btn);
        delete btn;
    }
    m_sequenceButtons.clear();

    const QString activeId = m_engine->activeSequenceId();
    const bool allSelected = activeId.isEmpty();

    static const char *kSeqTabActive =
        "QPushButton { background-color: #ea580c; color: #ffffff; border: 1px solid #fb923c; "
        "border-radius: 4px; font-size: 11px; font-weight: bold; padding: 0px 10px; }";
    static const char *kSeqTabLockedActive =
        "QPushButton { background-color: #b45309; color: #fef3c7; border: 1px solid #fbbf24; "
        "border-radius: 4px; font-size: 11px; font-weight: bold; padding: 0px 10px; }";
    static const char *kSeqTabIdle =
        "QPushButton { background-color: #1c202c; color: #a1a1aa; border: 1px solid #2e3446; "
        "border-radius: 4px; font-size: 11px; font-weight: 600; padding: 0px 10px; } "
        "QPushButton:hover { background-color: #272d3d; color: #f4f4f5; border-color: #4b5563; }";

    ui->btnSeqAllInputs->blockSignals(true);
    ui->btnSeqAllInputs->setChecked(allSelected);
    ui->btnSeqAllInputs->blockSignals(false);
    ui->btnSeqAllInputs->setStyleSheet(QString::fromLatin1(allSelected ? kSeqTabActive : kSeqTabIdle));

    for (const InputSequence &seq : m_engine->sequences()) {
        const QString sid = seq.id;
        const bool isSel = (sid == activeId);
        const QString label = seq.locked
                                  ? QStringLiteral("🔒 %1 (%2)").arg(seq.name).arg(seq.channelIds.size())
                                  : QStringLiteral("%1 (%2)").arg(seq.name).arg(seq.channelIds.size());
        auto *btn = new QPushButton(label, ui->sequenceTabsHost);
        btn->setMinimumHeight(22);
        btn->setMaximumHeight(22);
        btn->setCheckable(true);
        btn->setChecked(isSel);
        btn->setProperty("seqId", sid);
        btn->setToolTip(seq.locked
                            ? tr("%1 — Locked Sequence (Right-click to unlock)").arg(seq.name)
                            : tr("%1 — Double-click: Rename | Right-click: Lock / Delete").arg(seq.name));
        btn->setStyleSheet(QString::fromLatin1(
            isSel ? (seq.locked ? kSeqTabLockedActive : kSeqTabActive) : kSeqTabIdle));
        btn->setAcceptDrops(true);
        btn->installEventFilter(this);
        btn->setContextMenuPolicy(Qt::CustomContextMenu);

        connect(btn, &QPushButton::clicked, this, [this, sid]() {
            if (m_engine) {
                m_engine->setActiveSequenceId(sid);
                rebuildSequenceBar();
            }
        });
        connect(btn, &QWidget::customContextMenuRequested, this, [this, btn, sid](const QPoint &pos) {
            onSequenceTabContextMenu(sid, btn->mapToGlobal(pos));
        });

        ui->sequenceTabsLayout->addWidget(btn);
        m_sequenceButtons.push_back(btn);
    }

    if (ui->btnActiveSeqLock) {
        const bool hasActiveSeq = !allSelected && (m_engine->findSequence(activeId) != nullptr);
        ui->btnActiveSeqLock->setVisible(hasActiveSeq);
        if (hasActiveSeq) {
            const bool locked = m_engine->isSequenceLocked(activeId);
            ui->btnActiveSeqLock->blockSignals(true);
            ui->btnActiveSeqLock->setChecked(locked);
            ui->btnActiveSeqLock->blockSignals(false);
            ui->btnActiveSeqLock->setText(locked ? QStringLiteral("🔒") : QStringLiteral("🔓"));
            ui->btnActiveSeqLock->setStyleSheet(locked
                ? QStringLiteral("QPushButton { background-color: #78350f; color: #fde68a; border: 1px solid #f59e0b; border-radius: 4px; font-size: 11px; padding: 0px; }")
                : QStringLiteral("QPushButton { background-color: #1e2330; color: #cbd5e1; border: 1px solid #353d52; border-radius: 4px; font-size: 11px; padding: 0px; } QPushButton:hover { background-color: #293042; }"));
        }
    }
}

void MainWindow::promptRenameSequence(const QString &seqId) {
    if (!m_engine || seqId.isEmpty())
        return;
    const InputSequence *seq = m_engine->findSequence(seqId);
    if (!seq)
        return;
    if (seq->locked) {
        QMessageBox::information(this, tr("Sequence Locked"),
                                 tr("'%1' is locked. Unlock the sequence first to rename it.").arg(seq->name));
        return;
    }
    bool ok = false;
    const QString nextName = QInputDialog::getText(
        this, tr("Rename Sequence"), tr("Sequence Name:"), QLineEdit::Normal, seq->name, &ok);
    if (ok && !nextName.trimmed().isEmpty()) {
        m_engine->renameSequence(seqId, nextName);
        scheduleAutoSave();
    }
}

void MainWindow::onSequenceTabContextMenu(const QString &seqId, const QPoint &globalPos) {
    if (!m_engine || seqId.isEmpty())
        return;
    const InputSequence *seq = m_engine->findSequence(seqId);
    if (!seq)
        return;

    const bool locked = seq->locked;
    const QString seqName = seq->name;

    QMenu menu(this);
    QAction *actRename = menu.addAction(tr("Rename Sequence..."));
    actRename->setEnabled(!locked);
    connect(actRename, &QAction::triggered, this, [this, seqId]() {
        promptRenameSequence(seqId);
    });

    QAction *actLock = menu.addAction(locked ? tr("🔓 Unlock Sequence") : tr("🔒 Lock Sequence"));
    connect(actLock, &QAction::triggered, this, [this, seqId, locked]() {
        if (m_engine) {
            m_engine->setSequenceLocked(seqId, !locked);
            scheduleAutoSave();
        }
    });

    menu.addSeparator();
    QAction *actDelete = menu.addAction(tr("Delete Sequence"));
    actDelete->setEnabled(!locked);
    connect(actDelete, &QAction::triggered, this, [this, seqId, seqName]() {
        if (!m_engine)
            return;
        if (QMessageBox::question(
                this, tr("Delete Sequence"),
                tr("Delete sequence '%1'?\n(Inputs inside will not be deleted and remain in All Inputs.)").arg(seqName),
                QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            m_engine->removeSequence(seqId);
            scheduleAutoSave();
        }
    });

    menu.exec(globalPos);
}

void MainWindow::rebuildMinimizedTray() {
    if (!ui || !ui->minimizedTrayFrame || !ui->minimizedItemsLayout || !m_engine)
        return;

    for (QPushButton *btn : m_minimizedButtons) {
        ui->minimizedItemsLayout->removeWidget(btn);
        delete btn;
    }
    m_minimizedButtons.clear();

    const QString pgmId = m_engine->programChannelId();
    const QString pvwId = m_engine->previewChannelId();

    const QString activeSeqId = m_engine->activeSequenceId();
    const QStringList orderedIds = activeSeqId.isEmpty()
                                       ? m_engine->uiChannelOrder()
                                       : (m_engine->findSequence(activeSeqId)
                                              ? m_engine->findSequence(activeSeqId)->channelIds
                                              : QStringList{});

    for (const QString &cid : orderedIds) {
        ChannelStrip *ch = m_engine->findChannel(cid);
        if (!ch || !ch->isCardMinimized())
            continue;
        const bool onPgm = (cid == pgmId);
        const bool onPvw = (cid == pvwId);
        const QString prefix = onPgm ? QStringLiteral("● ") : (onPvw ? QStringLiteral("● ") : QStringLiteral("▣ "));
        auto *pill = new QPushButton(prefix + ch->name(), ui->minimizedItemsHost);
        pill->setMinimumHeight(22);
        pill->setMaximumHeight(22);
        pill->setToolTip(tr("Click to restore | Right-click: PVW / CUT"));

        if (onPgm) {
            pill->setStyleSheet(QStringLiteral(
                "QPushButton { background-color: #7f1d1d; color: #ffffff; border: 1px solid #ef4444; "
                "border-radius: 4px; font-size: 10px; font-weight: bold; padding: 0px 8px; } "
                "QPushButton:hover { background-color: #991b1b; }"));
        } else if (onPvw) {
            pill->setStyleSheet(QStringLiteral(
                "QPushButton { background-color: #14532d; color: #ffffff; border: 1px solid #22c55e; "
                "border-radius: 4px; font-size: 10px; font-weight: bold; padding: 0px 8px; } "
                "QPushButton:hover { background-color: #166534; }"));
        } else {
            pill->setStyleSheet(QStringLiteral(
                "QPushButton { background-color: #1d2230; color: #d4d7e1; border: 1px solid #343c52; "
                "border-radius: 4px; font-size: 10px; font-weight: 600; padding: 0px 8px; } "
                "QPushButton:hover { background-color: #2a3145; color: #ffffff; border-color: #60a5fa; }"));
        }

        connect(pill, &QPushButton::clicked, this, [this, cid]() {
            if (!m_engine)
                return;
            if (ChannelStrip *s = m_engine->findChannel(cid)) {
                s->setCardMinimized(false);
                m_lastGridSignature.clear();
                relayoutChannelGrid();
                scheduleAutoSave();
            }
        });
        pill->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(pill, &QWidget::customContextMenuRequested, this, [this, pill, cid](const QPoint &pos) {
            if (!m_engine)
                return;
            QMenu menu(this);
            QAction *actRestore = menu.addAction(tr("Restore Card"));
            connect(actRestore, &QAction::triggered, this, [this, cid]() {
                if (ChannelStrip *s = m_engine->findChannel(cid)) {
                    s->setCardMinimized(false);
                    m_lastGridSignature.clear();
                    relayoutChannelGrid();
                    scheduleAutoSave();
                }
            });
            menu.addSeparator();
            QAction *actPvw = menu.addAction(tr("Send to Preview (PVW)"));
            connect(actPvw, &QAction::triggered, this, [this, cid]() {
                if (m_engine)
                    m_engine->setPreviewChannel(cid);
            });
            QAction *actCut = menu.addAction(tr("Cut to Program (PGM)"));
            connect(actCut, &QAction::triggered, this, [this, cid]() {
                if (m_engine)
                    m_engine->setProgramChannel(cid);
            });
            menu.exec(pill->mapToGlobal(pos));
        });

        ui->minimizedItemsLayout->addWidget(pill);
        m_minimizedButtons.push_back(pill);
    }

    const bool hasMinimized = !m_minimizedButtons.empty();
    const bool wasVisible = !ui->minimizedTrayFrame->isHidden();
    ui->minimizedTrayFrame->setVisible(hasMinimized);
    if (wasVisible != hasMinimized && m_initialLayoutApplied) {
        updateMonitorAspectRatio(true);
    }
}

void MainWindow::relayoutChannelGrid() {
    rebuildMinimizedTray();

    if (m_channelCards.empty()) {
        ui->lblChannelCount->setText(tr("0 Inputs"));
        return;
    }

    constexpr int kHorizSpacing = 6;
    const int availW = std::max(244, ui->channelsScrollArea->viewport()->width() - 8);

    std::vector<ChannelCardWidget *> visibleCards;
    visibleCards.reserve(m_channelCards.size());
    int inSeqTotal = 0;

    const QString activeSeqId = m_engine ? m_engine->activeSequenceId() : QString();
    const QStringList orderedIds = (!m_engine)
                                       ? QStringList{}
                                       : (activeSeqId.isEmpty()
                                              ? m_engine->uiChannelOrder()
                                              : (m_engine->findSequence(activeSeqId)
                                                     ? m_engine->findSequence(activeSeqId)->channelIds
                                                     : QStringList{}));

    for (const QString &cid : orderedIds) {
        auto cardIt = std::find_if(m_channelCards.begin(), m_channelCards.end(),
                                   [&](ChannelCardWidget *c) { return c && c->channelId() == cid; });
        if (cardIt == m_channelCards.end())
            continue;
        ChannelCardWidget *card = *cardIt;
        ++inSeqTotal;
        card->setDisplayOrdinal(inSeqTotal);
        ChannelStrip *strip = m_engine->findChannel(cid);
        if (strip && strip->isCardMinimized())
            continue;
        visibleCards.push_back(card);
    }

    const bool allView = (!m_engine || m_engine->activeSequenceId().isEmpty());
    ui->lblChannelCount->setText(
        allView ? tr("%1 Inputs").arg(m_channelCards.size())
                : tr("%1 / %2 Inputs").arg(inSeqTotal).arg(m_channelCards.size()));

    // Compute exact row wrapping plan (expanded 240px cards + collapsed 28px vertical spines)
    std::vector<std::vector<ChannelCardWidget *>> plannedRows;
    QString sig;
    int curRowW = 0;
    for (ChannelCardWidget *card : visibleCards) {
        ChannelStrip *strip = m_engine ? m_engine->findChannel(card->channelId()) : nullptr;
        const bool collapsed = strip && strip->isCardCollapsed();
        const int itemW = collapsed ? 28 : 240;

        if (plannedRows.empty() || (curRowW > 0 && curRowW + kHorizSpacing + itemW > availW)) {
            plannedRows.emplace_back();
            curRowW = 0;
            sig += QLatin1Char('|');
        }
        plannedRows.back().push_back(card);
        curRowW += (curRowW > 0 ? kHorizSpacing : 0) + itemW;
        sig += card->channelId();
        sig += collapsed ? QLatin1Char('c') : QLatin1Char('e');
        sig += QLatin1Char(',');
    }

    if (sig == m_lastGridSignature) {
        return;
    }
    m_lastGridSignature = sig;

    for (ChannelCardWidget *c : m_channelCards) {
        if (c && c->parentWidget() != ui->channelsScrollContents) {
            c->setParent(ui->channelsScrollContents);
        }
        if (std::find(visibleCards.begin(), visibleCards.end(), c) == visibleCards.end()) {
            c->setVisible(false);
        }
    }

    if (m_channelsTrailingSpacer) {
        ui->channelsRowsLayout->removeItem(m_channelsTrailingSpacer);
        delete m_channelsTrailingSpacer;
        m_channelsTrailingSpacer = nullptr;
    }
    for (QWidget *rowW : m_gridRowWidgets) {
        ui->channelsRowsLayout->removeWidget(rowW);
        delete rowW;
    }
    m_gridRowWidgets.clear();

    for (const auto &rowCards : plannedRows) {
        auto *rowWidget = new QWidget(ui->channelsScrollContents);
        rowWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        rowWidget->setFixedHeight(234);
        auto *hbox = new QHBoxLayout(rowWidget);
        hbox->setContentsMargins(0, 0, 0, 0);
        hbox->setSpacing(kHorizSpacing);
        hbox->setAlignment(Qt::AlignLeft | Qt::AlignTop);

        for (ChannelCardWidget *card : rowCards) {
            card->refreshState();
            hbox->addWidget(card, 0, Qt::AlignLeft | Qt::AlignTop);
            card->setVisible(true);
        }
        hbox->addStretch(1);

        ui->channelsRowsLayout->addWidget(rowWidget, 0, Qt::AlignTop);
        m_gridRowWidgets.push_back(rowWidget);
    }

    m_channelsTrailingSpacer = new QSpacerItem(10, 10, QSizePolicy::Minimum, QSizePolicy::Expanding);
    ui->channelsRowsLayout->addItem(m_channelsTrailingSpacer);
}

void MainWindow::syncPreviewMonitorSource() {
    if (!m_previewsInitialized || !m_pstPreview || !m_engine)
        return;
    ChannelStrip *pvw = m_engine->findChannel(m_engine->previewChannelId());
    LObject *nextObj = (pvw && pvw->hasVideo()) ? pvw->outputObject() : nullptr;
    if (nextObj != m_boundPstObject) {
        m_boundPstObject = nextObj;
        if (nextObj) {
            m_pstPreview->previewObject(nextObj);
            if (pvw && pvw->isMediaPaused()) {
                pvw->refreshPausedPreviewFrame();
            }
        } else {
            m_pstPreview->previewObject(nullptr);
            m_pstPreview->clear();
        }
    }
    if (pvw && nextObj && (!pvw->isMediaControllable() || pvw->isMediaPlaying())) {
        nextObj->setSinksPaused(false);
    }
}

void MainWindow::refreshTallyAndLabels() {
    if (!m_engine)
        return;

    syncPreviewMonitorSource();

    ChannelStrip *pvw = m_engine->findChannel(m_engine->previewChannelId());
    ChannelStrip *pgm = m_engine->findChannel(m_engine->programChannelId());
    ui->lblPstSourceName->setText(pvw ? pvw->name() : tr("No Input Selected"));

    QString pgmLabel = pgm ? pgm->name() : tr("Black");
    switch (m_engine->outputVideoSource(m_monitoredPgmBus)) {
        case OutputVideoSource::ProgramClean:
            break;
        case OutputVideoSource::Preview:
            pgmLabel = pvw ? tr("PVW: %1").arg(pvw->name()) : tr("PVW: None");
            break;
        case OutputVideoSource::Multiview:
            pgmLabel = tr("Multiview");
            break;
        case OutputVideoSource::DirectChannel: {
            ChannelStrip *dir = m_engine->findChannel(m_engine->outputDirectChannelId(m_monitoredPgmBus));
            if (dir) {
                pgmLabel = dir->name();
            }
            break;
        }
    }
    ui->lblPgmSourceName->setText(pgmLabel);

    for (ChannelCardWidget *card : m_channelCards) {
        card->refreshState();
    }
    rebuildMinimizedTray();
    for (AudioStripWidget *strip : m_audioStrips) {
        strip->syncFromStrip();
    }
    if (m_subMixerDialog && m_subMixerDialog->isVisible()) {
        m_subMixerDialog->syncControls();
    }
}

void MainWindow::openAddInputForCategory(InputType type) {
    if (!m_engine)
        return;
    bool accepted = false;
    InputCreationSpec chosenSpec;
    {
        AddInputDialog dlg(this);
        dlg.selectCategory(type);
        if (dlg.exec() == QDialog::Accepted) {
            accepted = true;
            chosenSpec = dlg.spec();
        }
    }
    if (accepted) {
        ChannelStrip *added = m_engine->addChannel(chosenSpec);
        if (added && chosenSpec.type == InputType::Cg && chosenSpec.filePath.isEmpty() && chosenSpec.cgPresetIndex == 0) {
            onOpenCgEditor(added->id());
        }
    }
}

void MainWindow::onAddInputClicked() {
    if (!m_engine)
        return;
    bool accepted = false;
    InputCreationSpec chosenSpec;
    {
        AddInputDialog dlg(this);
        if (dlg.exec() == QDialog::Accepted) {
            accepted = true;
            chosenSpec = dlg.spec();
        }
    }
    if (accepted) {
        ChannelStrip *added = m_engine->addChannel(chosenSpec);
        if (added && chosenSpec.type == InputType::Cg && chosenSpec.filePath.isEmpty() && chosenSpec.cgPresetIndex == 0) {
            onOpenCgEditor(added->id());
        }
    }
}

void MainWindow::onOpenChannelSettings(const QString &channelId) {
    if (!m_engine)
        return;
    ChannelStrip *strip = m_engine->findChannel(channelId);
    if (!strip)
        return;

    ChannelSettingsDialog dlg(m_engine.get(), strip, this);
    connect(&dlg, &ChannelSettingsDialog::channelModified, this, [this, channelId]() {
        for (ChannelCardWidget *card : m_channelCards) {
            if (card->channelId() == channelId) {
                card->rebindPreviewSource();
            }
            card->refreshState();
        }
        for (AudioStripWidget *st : m_audioStrips) {
            st->syncFromStrip();
        }
        refreshTallyAndLabels();
        scheduleAutoSave();
    });
    dlg.exec();
    scheduleAutoSave();
}

void MainWindow::onOpenPlaylistEditor(const QString &channelId) {
    if (!m_engine)
        return;
    ChannelStrip *strip = m_engine->findChannel(channelId);
    if (!strip)
        return;

    ChannelSettingsDialog dlg(m_engine.get(), strip, this);
    dlg.openSection(ChannelSettingsDialog::SectionPlaylistEditor);
    connect(&dlg, &ChannelSettingsDialog::channelModified, this, [this, channelId]() {
        for (ChannelCardWidget *card : m_channelCards) {
            if (card->channelId() == channelId) {
                card->rebindPreviewSource();
            }
            card->refreshState();
            card->refreshTelemetry();
        }
        refreshTallyAndLabels();
        scheduleAutoSave();
    });
    dlg.exec();
    scheduleAutoSave();
}

void MainWindow::onOpenGfxEditor(const QString &channelId) {
    if (!m_engine)
        return;
    ChannelStrip *strip = m_engine->findChannel(channelId);
    if (!strip)
        return;
    if (strip->isCg()) {
        onOpenCgEditor(channelId);
        return;
    }

    ChannelSettingsDialog dlg(m_engine.get(), strip, this);
    dlg.openSection(ChannelSettingsDialog::SectionGfxEditor);
    connect(&dlg, &ChannelSettingsDialog::channelModified, this, [this, channelId]() {
        for (ChannelCardWidget *card : m_channelCards) {
            if (card->channelId() == channelId) {
                card->rebindPreviewSource();
            }
            card->refreshState();
        }
        refreshTallyAndLabels();
        scheduleAutoSave();
    });
    dlg.exec();
    scheduleAutoSave();
}

void MainWindow::onOpenCgEditor(const QString &channelId) {
    if (!m_engine)
        return;
    ChannelStrip *strip = m_engine->findChannel(channelId);
    if (!strip || !strip->isCg())
        return;

    CgEditorDialog dlg(m_engine.get(), strip, this);
    connect(&dlg, &CgEditorDialog::cgModified, this, [this, channelId]() {
        for (ChannelCardWidget *card : m_channelCards) {
            if (card->channelId() == channelId) {
                card->rebindPreviewSource();
            }
            card->refreshState();
            card->refreshTelemetry();
        }
        refreshTallyAndLabels();
        scheduleAutoSave();
    });
    dlg.exec();
    for (ChannelCardWidget *card : m_channelCards) {
        if (card->channelId() == channelId) {
            card->refreshState();
            card->refreshTelemetry();
        }
    }
    scheduleAutoSave();
}

void MainWindow::onOpenSceneLayers(const QString &channelId) {
    if (!m_engine)
        return;
    ChannelStrip *strip = m_engine->findChannel(channelId);
    if (!strip)
        return;

    // Load scene onto preview when not on program
    if (m_engine->programChannelId() != channelId && m_engine->previewChannelId() != channelId) {
        m_engine->setPreviewChannel(channelId);
    }

    ChannelSettingsDialog dlg(m_engine.get(), strip, this);
    dlg.openSection(ChannelSettingsDialog::SectionSceneLayers);
    connect(&dlg, &ChannelSettingsDialog::channelModified, this, [this, channelId]() {
        for (ChannelCardWidget *card : m_channelCards) {
            if (card->channelId() == channelId) {
                card->rebindPreviewSource();
            }
            card->refreshState();
        }
        refreshTallyAndLabels();
        scheduleAutoSave();
    });
    dlg.exec();
    scheduleAutoSave();
}

void MainWindow::onOpenAudioSettings(const QString &channelId) {
    if (!m_engine)
        return;
    ChannelStrip *strip = m_engine->findChannel(channelId);
    if (!strip)
        return;

    if (!m_audioSettingsDialog || m_audioSettingsDialog->channelId() != channelId) {
        if (m_audioSettingsDialog) {
            m_audioSettingsDialog->close();
        }
        m_audioSettingsDialog = std::make_unique<AudioSettingsDialog>(m_engine.get(), strip, this);
        connect(m_audioSettingsDialog.get(), &AudioSettingsDialog::audioModified, this, [this]() {
            for (AudioStripWidget *st : m_audioStrips) {
                st->syncFromStrip();
            }
            for (ChannelCardWidget *card : m_channelCards) {
                card->refreshState();
            }
            if (m_subMixerDialog && m_subMixerDialog->isVisible()) {
                m_subMixerDialog->syncControls();
            }
            syncMasterBusControls();
            scheduleAutoSave();
        });
    } else {
        m_audioSettingsDialog->syncFromStrip();
    }
    m_audioSettingsDialog->show();
    m_audioSettingsDialog->raise();
    m_audioSettingsDialog->activateWindow();
}

void MainWindow::onOpenSubChannelMixer(const QString &channelId) {
    if (!m_engine)
        return;
    ChannelStrip *strip = m_engine->findChannel(channelId);
    if (!strip || !strip->hasAudio())
        return;

    if (!m_subMixerDialog || m_subMixerDialog->channelId() != channelId) {
        if (m_subMixerDialog) {
            m_subMixerDialog->close();
        }
        m_subMixerDialog = std::make_unique<SubChannelMixerDialog>(m_engine.get(), strip, this);
        connect(m_subMixerDialog.get(), &SubChannelMixerDialog::openAudioDspRequested,
                this, &MainWindow::onOpenAudioSettings);
        connect(m_subMixerDialog.get(), &SubChannelMixerDialog::mixerModified, this, [this]() {
            for (AudioStripWidget *st : m_audioStrips) {
                st->syncFromStrip();
            }
            if (m_audioSettingsDialog && m_audioSettingsDialog->isVisible()) {
                m_audioSettingsDialog->syncFromStrip();
            }
            syncMasterBusControls();
            scheduleAutoSave();
        });
    } else {
        m_subMixerDialog->syncControls();
    }
    m_subMixerDialog->show();
    m_subMixerDialog->raise();
    m_subMixerDialog->activateWindow();
}

void MainWindow::onRemoveChannel(const QString &channelId) {
    if (m_engine) {
        if (m_engine->isChannelOnAir(channelId) ||
            m_engine->isChannelLockedByAnySequence(channelId) ||
            (!m_engine->activeSequenceId().isEmpty() &&
             m_engine->isSequenceLocked(m_engine->activeSequenceId()))) {
            return;
        }
        if (m_audioSettingsDialog && m_audioSettingsDialog->channelId() == channelId) {
            m_audioSettingsDialog->close();
            m_audioSettingsDialog.reset();
        }
        if (m_subMixerDialog && m_subMixerDialog->channelId() == channelId) {
            m_subMixerDialog->close();
            m_subMixerDialog.reset();
        }
        m_engine->removeChannel(channelId);
    }
}

void MainWindow::onCardAutoTransition(const QString &channelId) {
    if (!m_engine || channelId.isEmpty())
        return;
    if (m_engine->programChannelId() == channelId)
        return;
    if (m_engine->previewChannelId() != channelId) {
        m_engine->setPreviewChannel(channelId);
    }
    m_engine->triggerAutoTransition(static_cast<double>(ui->spinTransitionMs->value()));
}

void MainWindow::onOpenOutputSettingsTab(int tabIndex, int streamSubTab) {
    if (!m_engine)
        return;

    auto makeTintedSettingsIcon = [](const QColor &color) -> QIcon {
        QPixmap pm = QIcon(QStringLiteral(":/icons/settings.svg")).pixmap(36, 36);
        if (pm.isNull())
            return QIcon(QStringLiteral(":/icons/settings.svg"));
        QPainter p(&pm);
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(pm.rect(), color);
        p.end();
        return QIcon(pm);
    };

    ui->btnAtemSettings->setStyleSheet(QStringLiteral(
        "QToolButton { background-color: #08090c; color: #f97316; border: none;"
        " border-left: 1px solid #2a2d36; border-right: 1px solid #2a2d36;"
        " font-size: 11px; font-weight: bold; padding-top: 5px; padding-bottom: 3px; }"));
    ui->btnAtemSettings->setIcon(makeTintedSettingsIcon(QColor(249, 115, 22)));

    OutputSettingsDialog dlg(m_engine.get(), tabIndex, this);
    if (tabIndex == 2 && streamSubTab >= 0) {
        dlg.selectStreamSubTab(streamSubTab);
    }
    dlg.exec();

    switchWorkspaceTab(ui->bottomWorkspaceTabs->currentIndex());
    if (ui->comboTransitionType->currentIndex() == 8) {
        ui->spinTransitionMs->blockSignals(true);
        ui->spinTransitionMs->setValue(m_engine->stingerDurationMs());
        ui->spinTransitionMs->blockSignals(false);
    }
    for (int i = 0; i < 8; ++i)
        updateOverlayButtonStyle(i);
    for (ChannelCardWidget *card : m_channelCards)
        card->refreshOverlayButtons();
    for (AudioStripWidget *strip : m_audioStrips)
        strip->syncFromStrip();
    syncMasterBusControls();
    onPgmOutputBusChanged(m_monitoredPgmBus);
    updateStreamHealthIndicator();
    updateRecordStatusIndicator();
    updateExtOutStatusIndicator();
    refreshOutputToggleButtons();
    scheduleAutoSave();
}

void MainWindow::onOpenMultiviewScopes() {
    if (!m_engine)
        return;
    if (!m_multiviewDialog) {
        m_multiviewDialog = std::make_unique<MultiviewScopesDialog>(m_engine.get(), nullptr);
    }
    m_multiviewDialog->refreshScopeSources();
    m_multiviewDialog->show();
    m_multiviewDialog->raise();
    m_multiviewDialog->activateWindow();
}

void MainWindow::onNewProject() {
    if (!m_engine)
        return;
    if (m_audioSettingsDialog) {
        m_audioSettingsDialog->close();
        m_audioSettingsDialog.reset();
    }
    if (m_subMixerDialog) {
        m_subMixerDialog->close();
        m_subMixerDialog.reset();
    }
    if (m_audioSettingsDialog) {
        m_audioSettingsDialog->close();
        m_audioSettingsDialog.reset();
    }
    m_restoringSession = true;
    m_engine->newProject();
    m_restoringSession = false;
    {
        QSettings settings(QStringLiteral("now2media"), QStringLiteral("now2mix"));
        settings.remove(QStringLiteral("session/last_project_path"));
    }
    for (int i = 0; i < 8; ++i) {
        updateOverlayButtonStyle(i);
    }
    onPgmOutputBusChanged(0);
    updateRecordStatusIndicator();
    updateExtOutStatusIndicator();
    syncMasterBusControls();
    updateWindowTitle();
    flushAutoSave(false);
    statusBar()->showMessage(tr("New project initialized."), 3000);
}

void MainWindow::onOpenProject() {
    const QString filePath = QFileDialog::getOpenFileName(
        this,
        tr("Open Now2Mix Project"),
        QString(),
        tr("Now2Mix Project (*.n2mix);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (filePath.isEmpty())
        return;
    if (!openFile(filePath)) {
        QMessageBox::warning(this, tr("Open Project"), tr("Could not open project file."));
    }
}

void MainWindow::onSaveProject() {
    if (!m_engine)
        return;
    if (m_engine->currentProjectPath().isEmpty()) {
        onSaveProjectAs();
        return;
    }
    bool saved = false;
    {
        std::lock_guard<std::mutex> writeLk(m_fileWriteMtx);
        {
            std::lock_guard<std::mutex> qLk(m_autoSaveMtx);
            m_autoSavePending = false;
        }
        saved = m_engine->saveProject(m_engine->currentProjectPath());
    }
    if (saved) {
        updateWindowTitle();
        flushAutoSave(false);
        statusBar()->showMessage(tr("Project saved."), 3000);
    }
}

void MainWindow::onSaveProjectAs() {
    if (!m_engine)
        return;
    QString filePath = QFileDialog::getSaveFileName(
        this,
        tr("Save Now2Mix Project"),
        QStringLiteral("production.n2mix"),
        tr("Now2Mix Project (*.n2mix);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (filePath.isEmpty())
        return;
    if (!filePath.endsWith(".n2mix", Qt::CaseInsensitive)) {
        filePath += ".n2mix";
    }
    bool saved = false;
    {
        std::lock_guard<std::mutex> writeLk(m_fileWriteMtx);
        {
            std::lock_guard<std::mutex> qLk(m_autoSaveMtx);
            m_autoSavePending = false;
        }
        saved = m_engine->saveProject(filePath);
    }
    if (saved) {
        updateWindowTitle();
        flushAutoSave(false);
        statusBar()->showMessage(tr("Saved: %1").arg(QFileInfo(filePath).fileName()), 3000);
    }
}

void MainWindow::onCutClicked() {
    if (!m_engine)
        return;
    m_engine->triggerCut();
    m_tbarReversed = false;
    ui->tbarSlider->blockSignals(true);
    ui->tbarSlider->setValue(0);
    ui->tbarSlider->blockSignals(false);
}

void MainWindow::onAutoClicked() {
    if (!m_engine)
        return;
    m_tbarReversed = false;
    ui->tbarSlider->blockSignals(true);
    ui->tbarSlider->setValue(0);
    ui->tbarSlider->blockSignals(false);
    m_engine->triggerAutoTransition(static_cast<double>(ui->spinTransitionMs->value()));
}

void MainWindow::onTBarMoved(int value) {
    if (!m_engine)
        return;
    const float progress = m_tbarReversed
                               ? static_cast<float>(1000 - value) / 1000.0f
                               : static_cast<float>(value) / 1000.0f;
    m_engine->setTBarProgress(progress);
    if (!m_tbarReversed && value >= 1000) {
        m_engine->triggerCut();
        m_tbarReversed = true;
    } else if (m_tbarReversed && value <= 0) {
        m_engine->triggerCut();
        m_tbarReversed = false;
    }
}

void MainWindow::onTransitionTypeChanged(int index) {
    if (!m_engine)
        return;
    switch (index) {
        case 0: m_engine->setTransitionType("fade"); break;
        case 1: m_engine->setTransitionType("dip", "#000000"); break;
        case 2: m_engine->setTransitionType("wipe_lr"); break;
        case 3: m_engine->setTransitionType("wipe_rl"); break;
        case 4: m_engine->setTransitionType("wipe_tb"); break;
        case 5: m_engine->setTransitionType("wipe_bt"); break;
        case 6: m_engine->setTransitionType("slide_lr"); break;
        case 7: m_engine->setTransitionType("squeeze_lr"); break;
        case 8: {
            m_engine->setTransitionType("stinger");
            ui->spinTransitionMs->blockSignals(true);
            ui->spinTransitionMs->setValue(m_engine->stingerDurationMs());
            ui->spinTransitionMs->blockSignals(false);
            if (m_engine->stingerPath().isEmpty()) {
                const QString dir = QFileDialog::getExistingDirectory(
                    this,
                    tr("Select Stinger Sequence Folder"),
                    QDir::homePath(),
                    QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks | QFileDialog::DontUseNativeDialog);
                if (!dir.isEmpty()) {
                    m_engine->setStingerConfig(dir, m_engine->stingerDurationMs());
                }
            }
            break;
        }
        case 9: m_engine->setTransitionType("merge"); break;
        default: m_engine->setTransitionType("fade"); break;
    }
    scheduleAutoSave();
}

void MainWindow::onOverlayButtonClicked(int overlayIndex) {
    if (!m_engine || overlayIndex < 0 || overlayIndex >= 8)
        return;

    const OverlaySlot &slot = m_engine->overlaySlot(overlayIndex);
    if (!slot.fillObject) {
        updateOverlayButtonStyle(overlayIndex);
        return;
    }

    if (ui->chkOverlayFade->isChecked()) {
        m_engine->toggleOverlayAuto(overlayIndex);
    } else {
        m_engine->toggleOverlayCut(overlayIndex);
    }
    updateOverlayButtonStyle(overlayIndex);
}

void MainWindow::updateOverlayButtonStyle(int overlayIndex) {
    if (overlayIndex < 0 || overlayIndex >= 8 || !m_dskButtons[overlayIndex] || !m_engine)
        return;

    static const char *kOvCapWhite =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(240, 242, 247, 255),"
        " stop:0.60 rgba(202, 206, 216, 255),"
        " stop:1 rgba(128, 134, 148, 255));"
        " border-top: 2px solid #f4f5f8;"
        " border-left: 2px solid #bcc1cd;"
        " border-right: 2px solid #8a909e;"
        " border-bottom: 2px solid #727785;"
        " border-radius: 5px;"
        " color: #12141a;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}"
        "QPushButton:hover {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.75, fx:0.5, fy:0.5,"
        " stop:0 rgba(252, 253, 255, 255),"
        " stop:0.66 rgba(224, 228, 236, 255),"
        " stop:1 rgba(154, 160, 174, 255));"
        "}";

    static const char *kOvCapRed =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 85, 85, 255),"
        " stop:0.52 rgba(215, 0, 0, 255),"
        " stop:1 rgba(65, 0, 0, 255));"
        " border-top: 2px solid #ff8585;"
        " border-left: 2px solid #cc0000;"
        " border-right: 2px solid #990000;"
        " border-bottom: 2px solid #7a0000;"
        " border-radius: 5px;"
        " color: #ffffff;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}"
        "QPushButton:hover {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.75, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 115, 115, 255),"
        " stop:0.55 rgba(235, 15, 15, 255),"
        " stop:1 rgba(85, 0, 0, 255));"
        "}";

    static const char *kOvCapOutPending =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 200, 95, 255),"
        " stop:0.52 rgba(215, 110, 0, 255),"
        " stop:1 rgba(75, 30, 0, 255));"
        " border-top: 2px solid #ffd88a;"
        " border-left: 2px solid #cc7000;"
        " border-right: 2px solid #8f4700;"
        " border-bottom: 2px solid #703600;"
        " border-radius: 5px;"
        " color: #111111;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}";

    const OverlaySlot &slot = m_engine->overlaySlot(overlayIndex);
    const bool active = m_engine->isOverlayActive(overlayIndex);
    const bool outPending = m_engine->isOverlayOutPending(overlayIndex);

    QPushButton *btn = m_dskButtons[overlayIndex];
    btn->blockSignals(true);
    btn->setChecked(active);
    btn->blockSignals(false);

    ChannelStrip *assigned = m_engine->findChannel(slot.sourceId);
    btn->setToolTip(assigned
                        ? tr("Overlay %1: %2 (Right-click to unassign)").arg(overlayIndex + 1).arg(assigned->name())
                        : tr("Overlay %1: Right-click to assign GFX / Mixer Scene").arg(overlayIndex + 1));

    const char *targetQss = kOvCapWhite;
    if (active) {
        targetQss = kOvCapRed;
    } else if (outPending) {
        targetQss = kOvCapOutPending;
    }
    if (btn->styleSheet() != QLatin1String(targetQss)) {
        btn->setStyleSheet(QString::fromLatin1(targetQss));
    }
}

void MainWindow::onRecToggleClicked(bool checked) {
    if (!m_engine)
        return;
    if (checked) {
        QString err;
        if (!m_engine->startRecording(err)) {
            refreshOutputToggleButtons();
            QMessageBox::warning(this, tr("Recording"), err);
        }
    } else {
        const auto ans = QMessageBox::question(
            this,
            tr("Stop Recording"),
            tr("Are you sure you want to stop all active recordings?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans == QMessageBox::Yes) {
            m_engine->stopRecording();
        }
    }
    refreshOutputToggleButtons();
}

void MainWindow::onStreamToggleClicked(bool checked) {
    if (!m_engine)
        return;
    if (checked) {
        if (!m_engine->hasReadyEnabledStream()) {
            refreshOutputToggleButtons();
            onOpenOutputSettingsTab(2);
            return;
        }
        QString err;
        if (!m_engine->startStreaming(err)) {
            refreshOutputToggleButtons();
            QMessageBox::warning(this, tr("Live Stream"), err);
        }
    } else {
        const auto ans = QMessageBox::question(
            this,
            tr("Stop Live Stream"),
            tr("Are you sure you want to stop all active live streams?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans == QMessageBox::Yes) {
            m_engine->stopStreaming();
        }
    }
    updateStreamHealthIndicator();
    refreshOutputToggleButtons();
}

void MainWindow::onExtOutToggleClicked(bool checked) {
    if (!m_engine)
        return;
    if (checked) {
        if (!m_engine->hasEnabledExternalOutput()) {
            refreshOutputToggleButtons();
            onOpenOutputSettingsTab(3);
            return;
        }
        QString err;
        if (!m_engine->startAllExternalOutputs(err)) {
            refreshOutputToggleButtons();
            QMessageBox::warning(this, tr("Outputs"), err);
        }
    } else if (m_engine->isExternalOutputEnabled()) {
        const auto ans = QMessageBox::question(
            this,
            tr("Stop Outputs"),
            tr("Are you sure you want to stop all active outputs?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans == QMessageBox::Yes) {
            m_engine->stopAllExternalOutputs();
        }
    }
    refreshOutputToggleButtons();
}

static QIcon makeDropdownLedIcon(const QColor &fill, bool lit) {
    QPixmap pm(14, 14);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (lit) {
        QColor halo = fill;
        halo.setAlpha(95);
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(QRectF(0.5, 0.5, 13.0, 13.0));

        QRadialGradient grad(QPointF(5.6, 5.2), 4.6);
        grad.setColorAt(0.0, fill.lighter(165));
        grad.setColorAt(0.45, fill);
        grad.setColorAt(1.0, fill.darker(145));
        p.setBrush(grad);
        p.setPen(QPen(fill.lighter(125), 0.7));
        p.drawEllipse(QRectF(2.5, 2.5, 9.0, 9.0));
    } else {
        p.setPen(QPen(QColor(0x64, 0x74, 0x8b), 1.3));
        p.setBrush(QColor(0x25, 0x2a, 0x38));
        p.drawEllipse(QRectF(3.0, 3.0, 8.0, 8.0));
    }
    p.end();

    QIcon icon;
    icon.addPixmap(pm, QIcon::Normal, QIcon::Off);
    icon.addPixmap(pm, QIcon::Normal, QIcon::On);
    icon.addPixmap(pm, QIcon::Active, QIcon::Off);
    icon.addPixmap(pm, QIcon::Active, QIcon::On);
    return icon;
}

void MainWindow::onRecDropdownClicked() {
    if (!m_engine || !ui->btnRecSettings)
        return;

    static const char *kBusNames[] = {"Output 1 (Main)", "Output 2 (Aux 1)", "Output 3 (Aux 2)", "Output 4 (Aux 3)"};
    QMenu menu(this);
    for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
        const RecordingConfig &rc = m_engine->recordingConfig(r);
        const bool active = m_engine->isRecorderActive(r);
        if (!rc.enabled && !active)
            continue;

        const int busIdx = std::clamp(rc.outputBusIndex, 0, BroadcastEngine::NUM_OUTPUT_BUSES - 1);
        const QString label = active
                                  ? tr("Recorder %1 - %2 [REC]").arg(r + 1).arg(QLatin1String(kBusNames[busIdx]))
                                  : tr("Recorder %1 - %2").arg(r + 1).arg(QLatin1String(kBusNames[busIdx]));
        QAction *act = menu.addAction(makeDropdownLedIcon(QColor(0xef, 0x44, 0x44), active), label);
        connect(act, &QAction::triggered, this, [this, r, active]() {
            if (!m_engine)
                return;
            if (active) {
                const auto ans = QMessageBox::question(
                    this,
                    tr("Stop Recording"),
                    tr("Are you sure you want to stop Recorder %1?").arg(r + 1),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                if (ans == QMessageBox::Yes) {
                    m_engine->stopRecorder(r);
                }
            } else {
                QString err;
                if (!m_engine->startRecorder(r, err)) {
                    QMessageBox::warning(this, tr("Recording"), err);
                }
            }
            refreshOutputToggleButtons();
        });
    }
    if (menu.isEmpty()) {
        QAction *emptyAct = menu.addAction(tr("No active recorders enabled"));
        emptyAct->setEnabled(false);
    }
    menu.exec(ui->btnRecSettings->mapToGlobal(QPoint(0, ui->btnRecSettings->height())));
}

void MainWindow::onStreamDropdownClicked() {
    if (!m_engine || !ui->btnStreamSettings)
        return;

    QMenu menu(this);
    for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
        const StreamConfig &sc = m_engine->streamConfig(s);
        const bool active = m_engine->isStreamActive(s);
        if (!sc.enabled && !active)
            continue;

        const QString dispName = m_engine->streamDisplayName(s);
        const QString platName = OutputSettingsDialog::streamPlatformShortName(sc.platformId);
        QColor ledColor(0x22, 0xc5, 0x5e);
        QString statusTag = QStringLiteral("LIVE");
        if (active) {
            const StreamHealthInfo h = m_engine->streamHealth(s);
            if (h.state == StreamHealthState::Disconnected) {
                ledColor = QColor(0xef, 0x44, 0x44);
                statusTag = QStringLiteral("LOST");
            } else if (h.state == StreamHealthState::LowBitrate) {
                ledColor = QColor(0xf9, 0x73, 0x16);
                statusTag = QStringLiteral("LOW");
            }
        }
        const QString label = active
                                  ? tr("%1 - %2 [%3]").arg(dispName, platName, statusTag)
                                  : tr("%1 - %2").arg(dispName, platName);
        QAction *act = menu.addAction(makeDropdownLedIcon(ledColor, active), label);
        connect(act, &QAction::triggered, this, [this, s, active, dispName, platName]() {
            if (!m_engine)
                return;
            if (active) {
                const auto ans = QMessageBox::question(
                    this,
                    tr("Stop Live Stream"),
                    tr("Are you sure you want to stop %1 (%2)?").arg(dispName, platName),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                if (ans == QMessageBox::Yes) {
                    m_engine->stopStreamSlot(s);
                }
            } else {
                QString err;
                if (!m_engine->startStreamSlot(s, err)) {
                    QMessageBox::warning(this, tr("Live Stream"), err);
                }
            }
            updateStreamHealthIndicator();
            refreshOutputToggleButtons();
        });
    }
    if (menu.isEmpty()) {
        QAction *emptyAct = menu.addAction(tr("No active streams enabled"));
        emptyAct->setEnabled(false);
    }
    menu.exec(ui->btnStreamSettings->mapToGlobal(QPoint(0, ui->btnStreamSettings->height())));
}

void MainWindow::onExtOutDropdownClicked() {
    if (!m_engine || !ui->btnExtOutSettings)
        return;

    QMenu menu(this);
    const int count = m_engine->externalOutputCount();
    for (int i = 0; i < count; ++i) {
        const ExternalOutputConfig &ec = m_engine->externalOutputConfig(i);
        const bool active = m_engine->isExternalOutputSlotActive(i);
        if (!ec.enabled && !active)
            continue;

        const QString srcLabel = m_engine->externalOutputSourceLabel(i);
        const QString dispName = m_engine->externalOutputDisplayName(i);
        const QString label = active
                                  ? tr("%1 - %2 [ON]").arg(dispName, srcLabel)
                                  : tr("%1 - %2").arg(dispName, srcLabel);
        QAction *act = menu.addAction(makeDropdownLedIcon(QColor(0x22, 0xc5, 0x5e), active), label);
        connect(act, &QAction::triggered, this, [this, i, active, dispName]() {
            if (!m_engine)
                return;
            if (active) {
                const auto ans = QMessageBox::question(
                    this,
                    tr("Stop Output"),
                    tr("Are you sure you want to stop %1?").arg(dispName),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                if (ans == QMessageBox::Yes) {
                    m_engine->stopExternalOutputSlot(i);
                }
            } else {
                QString err;
                if (!m_engine->startExternalOutputSlot(i, err)) {
                    QMessageBox::warning(this, tr("Output Error"), err);
                }
            }
            refreshOutputToggleButtons();
        });
    }
    if (menu.isEmpty()) {
        QAction *emptyAct = menu.addAction(tr("No active outputs enabled"));
        emptyAct->setEnabled(false);
    }
    menu.exec(ui->btnExtOutSettings->mapToGlobal(QPoint(0, ui->btnExtOutSettings->height())));
}

void MainWindow::refreshOutputToggleButtons() {
    if (!m_engine)
        return;

    static const char *kOutCapOff =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(240, 242, 247, 255),"
        " stop:0.60 rgba(202, 206, 216, 255),"
        " stop:1 rgba(128, 134, 148, 255));"
        " border-top: 2px solid #f4f5f8;"
        " border-left: 2px solid #bcc1cd;"
        " border-right: 2px solid #8a909e;"
        " border-bottom: 2px solid #727785;"
        " border-radius: 5px;"
        " color: #12141a;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}"
        "QPushButton:hover {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.75, fx:0.5, fy:0.5,"
        " stop:0 rgba(252, 253, 255, 255),"
        " stop:0.66 rgba(224, 228, 236, 255),"
        " stop:1 rgba(154, 160, 174, 255));"
        "}";

    static const char *kOutCapRed =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 85, 85, 255),"
        " stop:0.52 rgba(215, 0, 0, 255),"
        " stop:1 rgba(65, 0, 0, 255));"
        " border-top: 2px solid #ff8585;"
        " border-left: 2px solid #cc0000;"
        " border-right: 2px solid #990000;"
        " border-bottom: 2px solid #7a0000;"
        " border-radius: 5px;"
        " color: #ffffff;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}";

    static const char *kOutCapOrange =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 224, 115, 255),"
        " stop:0.52 rgba(235, 138, 0, 255),"
        " stop:1 rgba(95, 42, 0, 255));"
        " border-top: 2px solid #ffe58f;"
        " border-left: 2px solid #e08600;"
        " border-right: 2px solid #994d00;"
        " border-bottom: 2px solid #7a3b00;"
        " border-radius: 5px;"
        " color: #111111;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}";

    static const char *kOutCapBlue =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(110, 195, 255, 255),"
        " stop:0.52 rgba(0, 115, 230, 255),"
        " stop:1 rgba(0, 35, 95, 255));"
        " border-top: 2px solid #99d6ff;"
        " border-left: 2px solid #0088ee;"
        " border-right: 2px solid #0066bb;"
        " border-bottom: 2px solid #005299;"
        " border-radius: 5px;"
        " color: #ffffff;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}";

    static const char *kOutCapGreen =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.72, fx:0.5, fy:0.5,"
        " stop:0 rgba(120, 255, 120, 255),"
        " stop:0.52 rgba(0, 190, 0, 255),"
        " stop:1 rgba(0, 55, 0, 255));"
        " border-top: 2px solid #99ff99;"
        " border-left: 2px solid #00cc00;"
        " border-right: 2px solid #008800;"
        " border-bottom: 2px solid #006600;"
        " border-radius: 5px;"
        " color: #111111;"
        " font-size: 10px; font-weight: bold; padding: 0px;"
        "}";

    auto applyCapStyle = [](QPushButton *btn, const char *qss) {
        if (btn && btn->styleSheet() != QLatin1String(qss))
            btn->setStyleSheet(QString::fromLatin1(qss));
    };

    const bool rec = m_engine->isRecording();
    ui->btnRecToggle->blockSignals(true);
    ui->btnRecToggle->setChecked(rec);
    ui->btnRecToggle->blockSignals(false);
    applyCapStyle(ui->btnRecToggle, rec ? kOutCapRed : kOutCapOff);

    const bool str = m_engine->isStreaming();
    ui->btnStreamToggle->blockSignals(true);
    ui->btnStreamToggle->setChecked(str);
    ui->btnStreamToggle->blockSignals(false);
    const char *streamQss = kOutCapOff;
    if (str) {
        streamQss = m_streamHealthUnhealthy ? kOutCapOrange : kOutCapRed;
    }
    applyCapStyle(ui->btnStreamToggle, streamQss);

    const bool ext = m_engine->isExternalOutputEnabled();
    ui->btnExtOutToggle->blockSignals(true);
    ui->btnExtOutToggle->setChecked(ext);
    ui->btnExtOutToggle->blockSignals(false);
    applyCapStyle(ui->btnExtOutToggle, ext ? kOutCapGreen : kOutCapOff);

    int activeRecCount = 0, enabledRecCount = 0;
    for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
        if (m_engine->isRecorderActive(r))
            ++activeRecCount;
        if (m_engine->recordingConfig(r).enabled)
            ++enabledRecCount;
    }
    const QString recDropTxt = activeRecCount > 0
                                   ? tr("Rec (%1/%2) ▾").arg(activeRecCount).arg(std::max(activeRecCount, enabledRecCount))
                                   : tr("Record to ▾");
    if (ui->btnRecSettings->text() != recDropTxt)
        ui->btnRecSettings->setText(recDropTxt);

    int activeStrCount = 0, enabledStrCount = 0;
    for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
        if (m_engine->isStreamActive(s))
            ++activeStrCount;
        if (m_engine->streamConfig(s).enabled)
            ++enabledStrCount;
    }
    const QString strDropTxt = activeStrCount > 0
                                   ? tr("Live (%1/%2) ▾").arg(activeStrCount).arg(std::max(activeStrCount, enabledStrCount))
                                   : tr("Stream to ▾");
    if (ui->btnStreamSettings->text() != strDropTxt)
        ui->btnStreamSettings->setText(strDropTxt);

    int activeExtCount = 0, enabledExtCount = 0;
    const int extTotal = m_engine->externalOutputCount();
    for (int i = 0; i < extTotal; ++i) {
        if (m_engine->isExternalOutputSlotActive(i))
            ++activeExtCount;
        if (m_engine->externalOutputConfig(i).enabled)
            ++enabledExtCount;
    }
    const QString extDropTxt = activeExtCount > 0
                                   ? tr("Out (%1/%2) ▾").arg(activeExtCount).arg(std::max(activeExtCount, enabledExtCount))
                                   : tr("Output to ▾");
    if (ui->btnExtOutSettings->text() != extDropTxt)
        ui->btnExtOutSettings->setText(extDropTxt);

    updateExtOutStatusIndicator();
}

void MainWindow::updateStreamHealthIndicator() {
    if (!m_engine || !ui->streamHealthFrame || !ui->streamHealthBar || !ui->btnStreamHealth)
        return;

    auto compactStreamName = [this](int idx) -> QString {
        if (idx >= 0 && idx < BroadcastEngine::NUM_STREAMERS) {
            const QString custom = m_engine->streamConfig(idx).name.trimmed();
            if (!custom.isEmpty()) {
                return (custom.size() > 14) ? (custom.left(13) + QStringLiteral("…")) : custom;
            }
        }
        return QString("S%1").arg(idx + 1);
    };

    std::array<StreamHealthInfo, BroadcastEngine::NUM_STREAMERS> infos{};
    int firstActiveIdx = -1;
    int activeCount = 0;
    int unhealthyCount = 0;
    int firstUnhealthyIdx = -1;
    bool anyDisconnected = false;
    int worstSlotIdx = -1;
    StreamHealthState worstState = StreamHealthState::Offline;

    QStringList tipLines;
    for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
        infos[s] = m_engine->streamHealth(s);
        if (!infos[s].active)
            continue;

        if (firstActiveIdx < 0)
            firstActiveIdx = s;
        ++activeCount;

        const StreamConfig &sc = m_engine->streamConfig(s);
        const QString dispName = m_engine->streamDisplayName(s);
        const QString platName = OutputSettingsDialog::streamPlatformShortName(sc.platformId);
        QString stateTxt = tr("Healthy");
        if (infos[s].state == StreamHealthState::WarmingUp) {
            stateTxt = tr("Warming up");
        } else if (infos[s].state == StreamHealthState::LowBitrate) {
            stateTxt = tr("Low Bitrate");
            ++unhealthyCount;
            if (firstUnhealthyIdx < 0)
                firstUnhealthyIdx = s;
        } else if (infos[s].state == StreamHealthState::Disconnected) {
            stateTxt = tr("Disconnected");
            ++unhealthyCount;
            anyDisconnected = true;
            if (firstUnhealthyIdx < 0)
                firstUnhealthyIdx = s;
        }
        tipLines.append(tr("%1 (%2): %3 / %4 Mbps - %5")
                            .arg(dispName, platName)
                            .arg(infos[s].actualMbps, 0, 'f', 2)
                            .arg(infos[s].targetMbps, 0, 'f', 2)
                            .arg(stateTxt));
    }

    if (activeCount > 0) {
        worstState = m_engine->overallStreamHealth(&worstSlotIdx);
    }

    const bool nowUnhealthy = (unhealthyCount > 0);
    int barVal = 0;
    QString frameQss;
    QString barQss;
    QString btnQss;
    QString nextText;
    QString tip;

    if (activeCount == 0) {
        barVal = 0;
        frameQss = QStringLiteral(
            "QFrame#streamHealthFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #1a1d26, stop:1 #12141b); border: 1px solid #2e3342; border-radius: 5px; }");
        barQss = QStringLiteral(
            "QProgressBar { background-color: #090b10; border: 1px solid #252936; border-radius: 3px; }"
            "QProgressBar::chunk { background-color: #3f4454; border-radius: 2px; }");
        btnQss = QStringLiteral(
            "QPushButton { background: transparent; border: none; color: #9ca3af; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
            "QPushButton:hover { color: #ffffff; }");
        nextText = tr("Stream: Offline  ▴");
        tip = tr("No active live streams. Click to open stream slots / settings.");
    } else if (!nowUnhealthy) {
        const StreamHealthInfo &primary = infos[firstActiveIdx];
        const QString primName = compactStreamName(firstActiveIdx);
        barVal = primary.healthPercent;
        const QString extra = (activeCount > 1) ? QString(" (+%1)").arg(activeCount - 1) : QString();
        frameQss = QStringLiteral(
            "QFrame#streamHealthFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #14281e, stop:1 #0d1a13); border: 1px solid #22884e; border-radius: 5px; }");
        barQss = QStringLiteral(
            "QProgressBar { background-color: #090b10; border: 1px solid #1b3b29; border-radius: 3px; }"
            "QProgressBar::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #15803d, stop:0.65 #22c55e, stop:1 #4ade80); border-radius: 2px; }");
        btnQss = QStringLiteral(
            "QPushButton { background: transparent; border: none; color: #dcfce7; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
            "QPushButton:hover { color: #ffffff; }");
        if (primary.state == StreamHealthState::WarmingUp && primary.actualMbps < 0.05) {
            nextText = QString("%1  •  Sync...%2  ▴").arg(primName, extra);
        } else {
            nextText = QString("%1  •  %2/%3M%4  ▴")
                           .arg(primName)
                           .arg(primary.actualMbps, 0, 'f', 1)
                           .arg(primary.targetMbps, 0, 'f', 1)
                           .arg(extra);
        }
        tip = tipLines.join(QLatin1Char('\n'));
    } else {
        const StreamHealthInfo &primary = infos[firstActiveIdx];
        const QString primName = compactStreamName(firstActiveIdx);
        const int worstIdx = (worstSlotIdx >= 0 && worstSlotIdx < BroadcastEngine::NUM_STREAMERS)
                                 ? worstSlotIdx
                                 : firstUnhealthyIdx;
        const StreamHealthInfo &worst = infos[worstIdx];
        Q_UNUSED(worstState);
        barVal = worst.healthPercent;

        const QString extra = (activeCount > 1) ? QString(" (+%1)").arg(activeCount - 1) : QString();
        if (anyDisconnected) {
            frameQss = QStringLiteral(
                "QFrame#streamHealthFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #351418, stop:1 #220c0f); border: 1px solid #ef4444; border-radius: 5px; }");
            barQss = QStringLiteral(
                "QProgressBar { background-color: #090b10; border: 1px solid #4c1d22; border-radius: 3px; }"
                "QProgressBar::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #991b1b, stop:1 #ef4444); border-radius: 2px; }");
            btnQss = QStringLiteral(
                "QPushButton { background: transparent; border: none; color: #fecaca; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
                "QPushButton:hover { color: #ffffff; }");
        } else {
            frameQss = QStringLiteral(
                "QFrame#streamHealthFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #321d0e, stop:1 #221208); border: 1px solid #f97316; border-radius: 5px; }");
            barQss = QStringLiteral(
                "QProgressBar { background-color: #090b10; border: 1px solid #472814; border-radius: 3px; }"
                "QProgressBar::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #c2410c, stop:0.6 #f97316, stop:1 #fbbf24); border-radius: 2px; }");
            btnQss = QStringLiteral(
                "QPushButton { background: transparent; border: none; color: #fed7aa; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
                "QPushButton:hover { color: #ffffff; }");
        }

        if (firstActiveIdx == firstUnhealthyIdx) {
            const QString tag = (primary.state == StreamHealthState::Disconnected)
                                    ? QStringLiteral("LOST")
                                    : QStringLiteral("LOW");
            if (primary.state == StreamHealthState::Disconnected) {
                nextText = QString("⚠ %1  •  LOST%2  ▴").arg(primName, extra);
            } else {
                nextText = QString("⚠ %1  •  %2/%3M %4%5  ▴")
                               .arg(primName)
                               .arg(primary.actualMbps, 0, 'f', 1)
                               .arg(primary.targetMbps, 0, 'f', 1)
                               .arg(tag, extra);
            }
        } else if (unhealthyCount == 1) {
            const QString badName = compactStreamName(firstUnhealthyIdx);
            const QString tag = (infos[firstUnhealthyIdx].state == StreamHealthState::Disconnected)
                                    ? QStringLiteral("LOST")
                                    : QStringLiteral("LOW");
            nextText = QString("⚠ %1  |  %2 %3  ▴")
                           .arg(primName, badName, tag);
        } else {
            nextText = QString("⚠ %1  |  %2 WARN  ▴")
                           .arg(primName)
                           .arg(unhealthyCount);
        }
        tip = tipLines.join(QLatin1Char('\n'));
    }

    if (ui->streamHealthFrame->styleSheet() != frameQss)
        ui->streamHealthFrame->setStyleSheet(frameQss);
    if (ui->streamHealthBar->styleSheet() != barQss)
        ui->streamHealthBar->setStyleSheet(barQss);
    if (ui->btnStreamHealth->styleSheet() != btnQss)
        ui->btnStreamHealth->setStyleSheet(btnQss);
    if (ui->streamHealthBar->value() != barVal)
        ui->streamHealthBar->setValue(barVal);
    if (ui->btnStreamHealth->text() != nextText)
        ui->btnStreamHealth->setText(nextText);
    if (ui->streamHealthFrame->toolTip() != tip)
        ui->streamHealthFrame->setToolTip(tip);
    if (ui->btnStreamHealth->toolTip() != tip)
        ui->btnStreamHealth->setToolTip(tip);

    if (m_streamHealthUnhealthy != nowUnhealthy) {
        m_streamHealthUnhealthy = nowUnhealthy;
        refreshOutputToggleButtons();
    }
}

void MainWindow::onStreamHealthDropdownClicked() {
    if (!m_engine || !ui->streamHealthFrame)
        return;

    QMenu menu(this);
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background-color: #181a20; border: 1px solid #3f4454; padding: 4px; color: #e4e4e7; font-size: 11px; }"
        "QMenu::item { padding: 6px 14px 6px 10px; border-radius: 3px; }"
        "QMenu::item:selected { background-color: #c2410c; color: #ffffff; }"
        "QMenu::item:disabled { color: #71717a; }"
        "QMenu::separator { height: 1px; background: #2f3340; margin: 4px 6px; }"));

    std::vector<std::pair<int, QAction *>> slotActions;
    for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
        const StreamConfig &sc = m_engine->streamConfig(s);
        const bool active = m_engine->isStreamActive(s);
        if (!sc.enabled && !active)
            continue;

        QAction *act = menu.addAction(QString());
        slotActions.emplace_back(s, act);
        connect(act, &QAction::triggered, this, [this, s]() {
            if (!m_engine)
                return;
            if (m_engine->isStreamActive(s)) {
                const StreamConfig &scNow = m_engine->streamConfig(s);
                const QString dispName = m_engine->streamDisplayName(s);
                const QString platName = OutputSettingsDialog::streamPlatformShortName(scNow.platformId);
                const auto ans = QMessageBox::question(
                    this,
                    tr("Stop Live Stream"),
                    tr("Are you sure you want to stop %1 (%2)?").arg(dispName, platName),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                if (ans == QMessageBox::Yes) {
                    m_engine->stopStreamSlot(s);
                }
            } else {
                QString err;
                if (!m_engine->startStreamSlot(s, err)) {
                    QMessageBox::warning(this, tr("Live Stream"), err);
                }
            }
            updateStreamHealthIndicator();
            refreshOutputToggleButtons();
        });
    }

    if (slotActions.empty()) {
        QAction *emptyAct = menu.addAction(tr("No active streams"));
        emptyAct->setEnabled(false);
    }

    menu.addSeparator();
    QAction *settingsAct = menu.addAction(tr("Live Stream Settings..."));
    connect(settingsAct, &QAction::triggered, this, [this]() {
        onOpenOutputSettingsTab(2);
    });

    auto refreshMenuActions = [this, &slotActions]() {
        if (!m_engine)
            return;
        for (const auto &pair : slotActions) {
            const int s = pair.first;
            QAction *act = pair.second;
            if (!act)
                continue;
            const StreamConfig &sc = m_engine->streamConfig(s);
            const QString dispName = m_engine->streamDisplayName(s);
            const QString platName = OutputSettingsDialog::streamPlatformShortName(sc.platformId);
            const StreamHealthInfo h = m_engine->streamHealth(s);
            if (!h.active) {
                act->setIcon(makeDropdownLedIcon(QColor(0x64, 0x74, 0x8b), false));
                act->setText(tr("%1 [%2]  -  Offline (Target: %3 Mbps)")
                                 .arg(dispName, platName)
                                 .arg(h.targetMbps, 0, 'f', 2));
                continue;
            }

            QColor ledColor(0x22, 0xc5, 0x5e);
            QString statusText = tr("HEALTHY");
            if (h.state == StreamHealthState::WarmingUp) {
                ledColor = QColor(0x22, 0xc5, 0x5e);
                statusText = tr("WARMING UP");
            } else if (h.state == StreamHealthState::LowBitrate) {
                ledColor = QColor(0xf9, 0x73, 0x16);
                statusText = tr("LOW BITRATE");
            } else if (h.state == StreamHealthState::Disconnected) {
                ledColor = QColor(0xef, 0x44, 0x44);
                statusText = tr("DISCONNECTED");
            }

            act->setIcon(makeDropdownLedIcon(ledColor, true));
            act->setText(tr("%1 [%2]  -  %3 / %4 Mbps  •  %5")
                             .arg(dispName, platName)
                             .arg(h.actualMbps, 0, 'f', 2)
                             .arg(h.targetMbps, 0, 'f', 2)
                             .arg(statusText));
        }
    };

    refreshMenuActions();
    QTimer *liveTimer = new QTimer(&menu);
    connect(liveTimer, &QTimer::timeout, &menu, refreshMenuActions);
    liveTimer->start(500);

    const QSize sz = menu.sizeHint();
    const QPoint topLeft = ui->streamHealthFrame->mapToGlobal(QPoint(0, 0));
    int x = topLeft.x();
    int y = topLeft.y() - sz.height() - 4;
    if (QScreen *scr = ui->streamHealthFrame->screen()) {
        const QRect avail = scr->availableGeometry();
        x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - sz.width()));
        y = std::max(avail.top(), y);
    }
    menu.exec(QPoint(x, y));
}

static QString formatRecDurationHhMmSs(double durationMs) {
    const qint64 totalSec = std::max<qint64>(0, static_cast<qint64>(durationMs / 1000.0));
    const qint64 hrs = totalSec / 3600;
    const qint64 mins = (totalSec % 3600) / 60;
    const qint64 secs = totalSec % 60;
    return QString("%1:%2:%3")
        .arg(hrs, 2, 10, QLatin1Char('0'))
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'));
}

void MainWindow::updateRecordStatusIndicator() {
    if (!m_engine || !ui->recStatusFrame || !ui->btnRecStatus)
        return;

    int primaryIdx = -1;
    int activeCount = 0;
    QStringList tipLines;

    for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
        if (!m_engine->isRecorderActive(r))
            continue;
        if (primaryIdx < 0 || r == 0)
            primaryIdx = r;
        ++activeCount;

        const RecordingConfig &rc = m_engine->recordingConfig(r);
        const int busIdx = std::clamp(rc.outputBusIndex, 0, BroadcastEngine::NUM_OUTPUT_BUSES - 1);
        const LRecorder::Stats rs = m_engine->recordingStats(r);
        const double mb = static_cast<double>(rs.fileSizeBytes) / (1024.0 * 1024.0);
        tipLines.append(tr("REC %1 (Out %2): %3 - %4 MB")
                            .arg(r + 1)
                            .arg(busIdx + 1)
                            .arg(formatRecDurationHhMmSs(rs.durationWrittenMs))
                            .arg(mb, 0, 'f', 1));
    }

    QString frameQss;
    QString btnQss;
    QString nextText;
    QString tip;

    if (activeCount == 0) {
        frameQss = QStringLiteral(
            "QFrame#recStatusFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #1a1d26, stop:1 #12141b); border: 1px solid #2e3342; border-radius: 5px; }");
        btnQss = QStringLiteral(
            "QPushButton { background: transparent; border: none; color: #9ca3af; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
            "QPushButton:hover { color: #ffffff; }");
        nextText = tr("REC: Offline  ▴");
        tip = tr("No active recordings. Click to inspect recording slots.");
    } else {
        frameQss = QStringLiteral(
            "QFrame#recStatusFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #351418, stop:1 #200b0e); border: 1px solid #dc2626; border-radius: 5px; }");
        btnQss = QStringLiteral(
            "QPushButton { background: transparent; border: none; color: #fecaca; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
            "QPushButton:hover { color: #ffffff; }");
        const LRecorder::Stats primStats = m_engine->recordingStats(primaryIdx);
        const QString durTxt = formatRecDurationHhMmSs(primStats.durationWrittenMs);
        const QString extra = (activeCount > 1) ? QString(" (+%1)").arg(activeCount - 1) : QString();
        nextText = QString("● REC %1  •  %2%3  ▴").arg(primaryIdx + 1).arg(durTxt, extra);
        tip = tipLines.join(QLatin1Char('\n'));
    }

    if (ui->recStatusFrame->styleSheet() != frameQss)
        ui->recStatusFrame->setStyleSheet(frameQss);
    if (ui->btnRecStatus->styleSheet() != btnQss)
        ui->btnRecStatus->setStyleSheet(btnQss);
    if (ui->btnRecStatus->text() != nextText)
        ui->btnRecStatus->setText(nextText);
    if (ui->recStatusFrame->toolTip() != tip)
        ui->recStatusFrame->setToolTip(tip);
    if (ui->btnRecStatus->toolTip() != tip)
        ui->btnRecStatus->setToolTip(tip);
}

void MainWindow::onRecStatusDropdownClicked() {
    if (!m_engine || !ui->recStatusFrame)
        return;

    QMenu menu(this);
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background-color: #181a20; border: 1px solid #3f4454; padding: 4px; color: #e4e4e7; font-size: 11px; }"
        "QMenu::item { padding: 6px 14px 6px 10px; border-radius: 3px; }"
        "QMenu::item:selected { background-color: #c2410c; color: #ffffff; }"
        "QMenu::item:disabled { color: #71717a; }"
        "QMenu::separator { height: 1px; background: #2f3340; margin: 4px 6px; }"));

    std::vector<std::pair<int, QAction *>> slotActions;
    for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
        const RecordingConfig &rc = m_engine->recordingConfig(r);
        const bool active = m_engine->isRecorderActive(r);
        if (!rc.enabled && !active)
            continue;

        QAction *act = menu.addAction(QString());
        slotActions.emplace_back(r, act);
        connect(act, &QAction::triggered, this, [this, r]() {
            if (!m_engine)
                return;
            if (m_engine->isRecorderActive(r)) {
                const auto ans = QMessageBox::question(
                    this,
                    tr("Stop Recording"),
                    tr("Are you sure you want to stop REC %1?").arg(r + 1),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                if (ans == QMessageBox::Yes) {
                    m_engine->stopRecorder(r);
                }
            } else {
                QString err;
                if (!m_engine->startRecorder(r, err)) {
                    QMessageBox::warning(this, tr("Recording"), err);
                }
            }
            updateRecordStatusIndicator();
            refreshOutputToggleButtons();
        });
    }

    if (slotActions.empty()) {
        QAction *emptyAct = menu.addAction(tr("No active recordings"));
        emptyAct->setEnabled(false);
    }

    menu.addSeparator();
    QAction *settingsAct = menu.addAction(tr("Recording Settings..."));
    connect(settingsAct, &QAction::triggered, this, [this]() {
        onOpenOutputSettingsTab(1);
    });

    auto refreshMenuActions = [this, &slotActions]() {
        if (!m_engine)
            return;
        for (const auto &pair : slotActions) {
            const int r = pair.first;
            QAction *act = pair.second;
            if (!act)
                continue;
            const RecordingConfig &rc = m_engine->recordingConfig(r);
            const int busIdx = std::clamp(rc.outputBusIndex, 0, BroadcastEngine::NUM_OUTPUT_BUSES - 1);
            const bool active = m_engine->isRecorderActive(r);
            if (!active) {
                act->setIcon(makeDropdownLedIcon(QColor(0x64, 0x74, 0x8b), false));
                act->setText(tr("REC %1 [Out %2]  -  Offline").arg(r + 1).arg(busIdx + 1));
                continue;
            }
            const LRecorder::Stats rs = m_engine->recordingStats(r);
            const QString durStr = formatRecDurationHhMmSs(rs.durationWrittenMs);
            const double mb = static_cast<double>(rs.fileSizeBytes) / (1024.0 * 1024.0);
            act->setIcon(makeDropdownLedIcon(QColor(0xef, 0x44, 0x44), true));
            act->setText(tr("REC %1 [Out %2]  -  %3  •  %4 MB")
                             .arg(r + 1)
                             .arg(busIdx + 1)
                             .arg(durStr)
                             .arg(mb, 0, 'f', 1));
        }
    };

    refreshMenuActions();
    QTimer *liveTimer = new QTimer(&menu);
    connect(liveTimer, &QTimer::timeout, &menu, refreshMenuActions);
    liveTimer->start(500);

    const QSize sz = menu.sizeHint();
    const QPoint topLeft = ui->recStatusFrame->mapToGlobal(QPoint(0, 0));
    int x = topLeft.x();
    int y = topLeft.y() - sz.height() - 4;
    if (QScreen *scr = ui->recStatusFrame->screen()) {
        const QRect avail = scr->availableGeometry();
        x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - sz.width()));
        y = std::max(avail.top(), y);
    }
    menu.exec(QPoint(x, y));
}

void MainWindow::balanceBottomBarWings() {
    if (!ui || !ui->atemBottomBar || !ui->atemBarLeftBox || !ui->atemBarRightBox)
        return;
    const int leftW = ui->atemBarLeftBox->sizeHint().width();
    const int rightHintW = ui->atemBarRightBox->sizeHint().width();
    const int centerW = ui->btnAtemTabInputs->width() +
                        ui->btnAtemTabAudio->width() +
                        ui->btnAtemSettings->width();
    const int availHalf = std::max(80, (ui->atemBottomBar->width() - 24 - centerW - 16) / 2);
    const int targetRightW = std::min(std::max(leftW, rightHintW), availHalf);
    if (ui->atemBarRightBox->width() != targetRightW) {
        ui->atemBarRightBox->setFixedWidth(targetRightW);
    }
}

void MainWindow::onPgmOutputBusChanged(int index) {
    m_monitoredPgmBus = std::clamp(index, 0, BroadcastEngine::NUM_OUTPUT_BUSES - 1);
    if (ui->comboPgmOutputBus && ui->comboPgmOutputBus->currentIndex() != m_monitoredPgmBus) {
        ui->comboPgmOutputBus->blockSignals(true);
        ui->comboPgmOutputBus->setCurrentIndex(m_monitoredPgmBus);
        ui->comboPgmOutputBus->blockSignals(false);
    }
    if (ui->pgmGroupBox) {
        ui->pgmGroupBox->setTitle(tr("PROGRAM  (Out %1)").arg(m_monitoredPgmBus + 1));
    }
    if (m_engine) {
        LObject *busObj = m_engine->outputMixer(m_monitoredPgmBus);
        m_engine->refreshOutputRouting();
        if (m_previewsInitialized && m_pgmPreview) {
            m_pgmPreview->previewObject(busObj);
        }
    }
    refreshTallyAndLabels();
}

void MainWindow::updateExtOutStatusIndicator() {
    if (!m_engine || !ui->extOutStatusFrame || !ui->btnExtOutStatus)
        return;

    int activeCount = 0;
    int primaryIdx = -1;
    QStringList tipLines;
    const int total = m_engine->externalOutputCount();
    for (int i = 0; i < total; ++i) {
        if (!m_engine->isExternalOutputSlotActive(i))
            continue;
        if (primaryIdx < 0)
            primaryIdx = i;
        ++activeCount;
        const QString line = m_engine->externalOutputLiveStatsText(i);
        if (!line.isEmpty()) {
            tipLines.append(line);
        }
    }

    QString frameQss;
    QString btnQss;
    QString nextText;
    QString tip;

    if (activeCount == 0) {
        frameQss = QStringLiteral(
            "QFrame#extOutStatusFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #1a1d26, stop:1 #12141b); border: 1px solid #2e3342; border-radius: 5px; }");
        btnQss = QStringLiteral(
            "QPushButton { background: transparent; border: none; color: #9ca3af; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
            "QPushButton:hover { color: #ffffff; }");
        nextText = tr("Out: Offline  ▴");
        tip = tr("No active external outputs. Click to inspect outputs.");
    } else {
        const ExternalOutputConfig &ec = m_engine->externalOutputConfig(primaryIdx);
        QString typeBadge = QStringLiteral("OUT");
        switch (ec.type) {
            case ExternalOutputType::Hardware: typeBadge = QStringLiteral("SDI"); break;
            case ExternalOutputType::Ndi: typeBadge = QStringLiteral("NDI"); break;
            case ExternalOutputType::Vtp: typeBadge = QStringLiteral("VTP"); break;
            case ExternalOutputType::Srt: typeBadge = QStringLiteral("SRT"); break;
        }
        const int busIdx = std::clamp(ec.outputBusIndex, 0, BroadcastEngine::NUM_OUTPUT_BUSES - 1);
        const QString custom = ec.label.trimmed();
        const QString shortLabel = custom.isEmpty()
                                       ? typeBadge
                                       : ((custom.size() > 10) ? (custom.left(9) + QStringLiteral("…")) : custom);
        const QString extra = (activeCount > 1) ? QString(" (+%1)").arg(activeCount - 1) : QString();

        frameQss = QStringLiteral(
            "QFrame#extOutStatusFrame { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #14281e, stop:1 #0d1a13); border: 1px solid #22884e; border-radius: 5px; }");
        btnQss = QStringLiteral(
            "QPushButton { background: transparent; border: none; color: #dcfce7; font-size: 10px; font-weight: bold; text-align: left; padding: 0px; }"
            "QPushButton:hover { color: #ffffff; }");
        nextText = QString("● %1 [O%2]%3  ▴").arg(shortLabel).arg(busIdx + 1).arg(extra);
        tip = tipLines.join(QLatin1Char('\n'));
    }

    const bool textChanged = (ui->btnExtOutStatus->text() != nextText);
    if (ui->extOutStatusFrame->styleSheet() != frameQss)
        ui->extOutStatusFrame->setStyleSheet(frameQss);
    if (ui->btnExtOutStatus->styleSheet() != btnQss)
        ui->btnExtOutStatus->setStyleSheet(btnQss);
    if (textChanged) {
        ui->btnExtOutStatus->setText(nextText);
        balanceBottomBarWings();
    }
    if (ui->extOutStatusFrame->toolTip() != tip)
        ui->extOutStatusFrame->setToolTip(tip);
    if (ui->btnExtOutStatus->toolTip() != tip)
        ui->btnExtOutStatus->setToolTip(tip);
}

void MainWindow::onExtOutStatusDropdownClicked() {
    if (!m_engine || !ui->extOutStatusFrame)
        return;

    QMenu menu(this);
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background-color: #181a20; border: 1px solid #3f4454; padding: 4px; color: #e4e4e7; font-size: 11px; }"
        "QMenu::item { padding: 6px 14px 6px 10px; border-radius: 3px; }"
        "QMenu::item:selected { background-color: #c2410c; color: #ffffff; }"
        "QMenu::item:disabled { color: #71717a; }"
        "QMenu::separator { height: 1px; background: #2f3340; margin: 4px 6px; }"));

    const int total = m_engine->externalOutputCount();
    std::vector<std::pair<int, QAction *>> slotActions;
    for (int i = 0; i < total; ++i) {
        const bool active = m_engine->isExternalOutputSlotActive(i);
        const ExternalOutputConfig &ec = m_engine->externalOutputConfig(i);
        if (!ec.enabled && !active)
            continue;

        QAction *act = menu.addAction(QString());
        slotActions.emplace_back(i, act);
        connect(act, &QAction::triggered, this, [this, i]() {
            if (!m_engine || i < 0 || i >= m_engine->externalOutputCount())
                return;
            if (m_engine->isExternalOutputSlotActive(i)) {
                const QString dispName = m_engine->externalOutputDisplayName(i);
                const auto ans = QMessageBox::question(
                    this,
                    tr("Stop Output"),
                    tr("Are you sure you want to stop %1?").arg(dispName),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                if (ans == QMessageBox::Yes) {
                    m_engine->stopExternalOutputSlot(i);
                }
            } else {
                QString err;
                if (!m_engine->startExternalOutputSlot(i, err)) {
                    QMessageBox::warning(this, tr("Output Error"), err);
                }
            }
            updateExtOutStatusIndicator();
            refreshOutputToggleButtons();
        });
    }

    if (slotActions.empty()) {
        QAction *emptyAct = menu.addAction(tr("No active external outputs"));
        emptyAct->setEnabled(false);
    }

    menu.addSeparator();
    QAction *settingsAct = menu.addAction(tr("Output Settings..."));
    connect(settingsAct, &QAction::triggered, this, [this]() {
        onOpenOutputSettingsTab(3);
    });

    auto refreshMenuActions = [this, &slotActions]() {
        if (!m_engine)
            return;
        for (const auto &pair : slotActions) {
            const int i = pair.first;
            QAction *act = pair.second;
            if (!act || i < 0 || i >= m_engine->externalOutputCount())
                continue;
            const bool active = m_engine->isExternalOutputSlotActive(i);
            if (!active) {
                act->setIcon(makeDropdownLedIcon(QColor(0xef, 0x44, 0x44), false));
                act->setText(tr("[%1]  %2  -  Offline")
                                 .arg(m_engine->externalOutputSourceLabel(i), m_engine->externalOutputDisplayName(i)));
                continue;
            }
            act->setIcon(makeDropdownLedIcon(QColor(0x22, 0xc5, 0x5e), true));
            act->setText(QString("[%1]  %2")
                             .arg(m_engine->externalOutputSourceLabel(i), m_engine->externalOutputLiveStatsText(i)));
        }
    };

    refreshMenuActions();
    QTimer *liveTimer = new QTimer(&menu);
    connect(liveTimer, &QTimer::timeout, &menu, refreshMenuActions);
    liveTimer->start(500);

    const QSize sz = menu.sizeHint();
    const QPoint topLeft = ui->extOutStatusFrame->mapToGlobal(QPoint(0, 0));
    int x = topLeft.x();
    int y = topLeft.y() - sz.height() - 4;
    if (QScreen *scr = ui->extOutStatusFrame->screen()) {
        const QRect avail = scr->availableGeometry();
        x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - sz.width()));
        y = std::max(avail.top(), y);
    }
    menu.exec(QPoint(x, y));
}

QString MainWindow::autoSaveSessionPath() {
#ifndef _WIN32
    return QDir::homePath() + QStringLiteral("/.config/now2media/now2mix/autosave_session.n2mix");
#else
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/autosave_session.n2mix");
#endif
}

void MainWindow::syncTransitionControlsFromEngine() {
    if (!m_engine || !ui->comboTransitionType)
        return;

    const QString tt = m_engine->transitionType();
    int idx = 0;
    if (tt == QLatin1String("dip"))
        idx = 1;
    else if (tt == QLatin1String("wipe_lr"))
        idx = 2;
    else if (tt == QLatin1String("wipe_rl"))
        idx = 3;
    else if (tt == QLatin1String("wipe_tb"))
        idx = 4;
    else if (tt == QLatin1String("wipe_bt"))
        idx = 5;
    else if (tt == QLatin1String("slide_lr"))
        idx = 6;
    else if (tt == QLatin1String("squeeze_lr"))
        idx = 7;
    else if (tt == QLatin1String("stinger"))
        idx = 8;
    else if (tt == QLatin1String("merge"))
        idx = 9;

    ui->comboTransitionType->blockSignals(true);
    ui->comboTransitionType->setCurrentIndex(idx);
    ui->comboTransitionType->blockSignals(false);
    if (idx == 8 && ui->spinTransitionMs) {
        ui->spinTransitionMs->blockSignals(true);
        ui->spinTransitionMs->setValue(m_engine->stingerDurationMs());
        ui->spinTransitionMs->blockSignals(false);
    }
}

void MainWindow::scheduleAutoSave() {
    if (!m_restoringSession && !m_isClosing && m_autoSaveTimer) {
        m_autoSaveTimer->start();
    }
}

static void writeProjectBytesSafe(const QString &path, const QByteArray &data) {
    if (path.isEmpty())
        return;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile sf(path);
    if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (sf.write(data) == data.size()) {
            sf.commit();
        }
    }
}

void MainWindow::ensureAutoSaveWorker() {
    if (m_autoSaveThread.joinable())
        return;
    m_autoSaveStopping = false;
    m_autoSaveThread = std::thread([this]() {
        while (true) {
            QString sessionPath;
            QString projectPath;
            QByteArray bytes;
            {
                std::unique_lock<std::mutex> lk(m_autoSaveMtx);
                m_autoSaveCv.wait(lk, [this]() {
                    return m_autoSaveStopping || m_autoSavePending;
                });
                if (m_autoSaveStopping && !m_autoSavePending)
                    return;
                m_autoSavePending = false;
                sessionPath = std::move(m_pendingAutoSaveSessionPath);
                projectPath = std::move(m_pendingAutoSaveProjectPath);
                bytes = std::move(m_pendingAutoSaveBytes);
            }
            std::lock_guard<std::mutex> writeLk(m_fileWriteMtx);
            writeProjectBytesSafe(sessionPath, bytes);
            if (!projectPath.isEmpty()) {
                writeProjectBytesSafe(projectPath, bytes);
            }
        }
    });
}

void MainWindow::shutdownAutoSaveWorker() {
    {
        std::lock_guard<std::mutex> lk(m_autoSaveMtx);
        m_autoSaveStopping = true;
    }
    m_autoSaveCv.notify_all();
    if (m_autoSaveThread.joinable()) {
        m_autoSaveThread.join();
    }
}

void MainWindow::flushAutoSave(bool onlyIfDirty) {
    if (!m_engine || m_restoringSession || m_isClosing)
        return;

    QSettings settings(QStringLiteral("now2media"), QStringLiteral("now2mix"));
    settings.setValue(QStringLiteral("transition/duration_ms"), ui->spinTransitionMs->value());
    settings.setValue(QStringLiteral("overlay/smooth_fade"), ui->chkOverlayFade->isChecked());
    settings.setValue(QStringLiteral("session/last_project_path"), m_engine->currentProjectPath());
    if (!onlyIfDirty) {
        settings.sync();
    }

    const QByteArray bytes = m_engine->serializeProjectJson();
    if (onlyIfDirty && bytes == m_lastAutoSavedJson)
        return;

    m_lastAutoSavedJson = bytes;
    const QString sessionPath = autoSaveSessionPath();
    const QString projectPath = m_engine->currentProjectPath();

    if (!onlyIfDirty) {
        {
            std::lock_guard<std::mutex> lk(m_autoSaveMtx);
            m_autoSavePending = false;
        }
        std::lock_guard<std::mutex> writeLk(m_fileWriteMtx);
        writeProjectBytesSafe(sessionPath, bytes);
        if (!projectPath.isEmpty()) {
            writeProjectBytesSafe(projectPath, bytes);
        }
    } else {
        ensureAutoSaveWorker();
        {
            std::lock_guard<std::mutex> lk(m_autoSaveMtx);
            if (m_autoSaveStopping)
                return;
            m_pendingAutoSaveSessionPath = sessionPath;
            m_pendingAutoSaveProjectPath = projectPath;
            m_pendingAutoSaveBytes = bytes;
            m_autoSavePending = true;
        }
        m_autoSaveCv.notify_one();
    }
}

void MainWindow::restoreAutoSavedSession() {
    if (!m_engine)
        return;

    m_restoringSession = true;
    QSettings settings(QStringLiteral("now2media"), QStringLiteral("now2mix"));
    if (ui->spinTransitionMs) {
        ui->spinTransitionMs->blockSignals(true);
        ui->spinTransitionMs->setValue(std::clamp(settings.value(QStringLiteral("transition/duration_ms"), 500).toInt(), 40, 10000));
        ui->spinTransitionMs->blockSignals(false);
    }
    if (ui->chkOverlayFade) {
        ui->chkOverlayFade->blockSignals(true);
        ui->chkOverlayFade->setChecked(settings.value(QStringLiteral("overlay/smooth_fade"), true).toBool());
        ui->chkOverlayFade->blockSignals(false);
    }

    const QString path = autoSaveSessionPath();
    if (QFileInfo::exists(path) && m_engine->loadAutoSession(path)) {
        const QString lastProj = settings.value(QStringLiteral("session/last_project_path")).toString();
        if (!lastProj.isEmpty() && QFileInfo::exists(lastProj)) {
            m_engine->setCurrentProjectPath(lastProj);
        }
        syncTransitionControlsFromEngine();
        m_lastAutoSavedJson = m_engine->serializeProjectJson();
    }
    m_restoringSession = false;
}

void MainWindow::syncMasterBusControls() {
    if (!m_engine)
        return;

    const int masterCh = std::clamp(m_engine->masterAudioChannels(), 2, 16);
    int chComboIdx = 0;
    switch (masterCh) {
        case 4: chComboIdx = 1; break;
        case 6: chComboIdx = 2; break;
        case 8: chComboIdx = 3; break;
        case 16: chComboIdx = 4; break;
        default: chComboIdx = 0; break;
    }
    if (ui->comboMasterChannels->currentIndex() != chComboIdx) {
        ui->comboMasterChannels->blockSignals(true);
        ui->comboMasterChannels->setCurrentIndex(chComboIdx);
        ui->comboMasterChannels->blockSignals(false);
    }

    int masterW = 118;
    if (masterCh > 8)
        masterW = 164;
    else if (masterCh > 6)
        masterW = 146;
    else if (masterCh > 4)
        masterW = 138;
    else if (masterCh > 2)
        masterW = 126;
    if (ui->masterMixerFrame->width() != masterW) {
        ui->masterMixerFrame->setFixedWidth(masterW);
    }
    if (m_masterFaderWell) {
        m_masterFaderWell->setChannelCount(masterCh);
    }

    const int mg = m_engine->masterGain();
    if (m_masterFaderWell)
        m_masterFaderWell->setValue(mg);
    const QString dbTxt = SoundcraftFaderWell::formatGainDb(mg);
    if (ui->lblMasterDb->text() != dbTxt)
        ui->lblMasterDb->setText(dbTxt);

    static const char *kMasterCapOff =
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
    static const char *kMasterCapBlue =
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
    static const char *kMasterCapAmber =
        "QPushButton {"
        " background-color: qradialgradient(cx:0.5, cy:0.5, radius:0.7, fx:0.5, fy:0.5,"
        " stop:0 rgba(255, 235, 110, 255),"
        " stop:0.5 rgba(215, 140, 0, 255),"
        " stop:1 rgba(70, 35, 0, 255));"
        " border-top: 2px solid #ffe680;"
        " border-left: 2px solid #cc8800;"
        " border-right: 2px solid #996600;"
        " border-bottom: 2px solid #996600;"
        " border-radius: 3px;"
        " color: #111111;"
        " font-size: 9px; font-weight: bold; padding: 0px;"
        "}";
    static const char *kMasterCapRed =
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

    auto applyMasterStyle = [](QWidget *w, const char *qss) {
        if (w && w->styleSheet() != QLatin1String(qss))
            w->setStyleSheet(QString::fromLatin1(qss));
    };

    const bool mainPvw = m_engine->isMainAudioPreviewEnabled();
    const QString soloId = m_engine->soloPreviewChannelId();
    const bool inputSoloActive = !soloId.isEmpty();
    if (ui->btnMasterPvw->isChecked() != mainPvw) {
        ui->btnMasterPvw->blockSignals(true);
        ui->btnMasterPvw->setChecked(mainPvw);
        ui->btnMasterPvw->blockSignals(false);
    }
    if (mainPvw && !inputSoloActive) {
        applyMasterStyle(ui->btnMasterPvw, kMasterCapBlue);
    } else if (mainPvw && inputSoloActive) {
        applyMasterStyle(ui->btnMasterPvw, kMasterCapAmber);
    } else {
        applyMasterStyle(ui->btnMasterPvw, kMasterCapOff);
    }

    if (m_previewsInitialized && m_pgmPreview) {
        m_pgmPreview->setAudio(mainPvw && !inputSoloActive);
    }
    for (ChannelCardWidget *card : m_channelCards) {
        if (card) {
            card->setPreviewAudioEnabled(inputSoloActive && card->channelId() == soloId);
        }
    }

    const bool globalMuted = m_engine->isMasterMuted();
    if (ui->btnMasterMute->isChecked() != globalMuted) {
        ui->btnMasterMute->blockSignals(true);
        ui->btnMasterMute->setChecked(globalMuted);
        ui->btnMasterMute->blockSignals(false);
    }
    applyMasterStyle(ui->btnMasterMute, globalMuted ? kMasterCapRed : kMasterCapOff);
}

void MainWindow::onMasterMuteToggled(bool checked) {
    if (m_engine) {
        m_engine->setMasterMute(checked);
        scheduleAutoSave();
    }
    syncMasterBusControls();
}

void MainWindow::onShowAboutDialog() {
    const QString version = QStringLiteral(APP_VERSION);
    QMessageBox::about(
        this,
        tr("About Now2Mix"),
        QString(
            "<h2>Now2Mix Live Production Studio</h2>"
            "<p><b>Version:</b> %1</p>"
            "<p>www.now2media.com<br>"
            "support@now2media.com - info@now2media.com</p>"
            "<p><i>Powered by <b>now2sdk</b> &amp; <b>VTP 2.0</b></i></p>"
            "<p>Copyright &copy; 2026 now2media</p>")
            .arg(version));
}

void MainWindow::onTelemetryTick() {
    if (!m_engine || !m_engine->switcher())
        return;

    m_engine->pollLiveDiscovery();

    if (m_previewsInitialized) {
        if (ChannelStrip *pvw = m_engine->findChannel(m_engine->previewChannelId())) {
            if (pvw->outputObject() != m_boundPstObject) {
                syncPreviewMonitorSource();
            }
        } else if (m_boundPstObject != nullptr) {
            syncPreviewMonitorSource();
        }
    }

    LSwitcher::SwitcherStats stats{};
    m_engine->switcher()->getStats(stats);

    if (!stats.timecode.empty()) {
        const QString tc = QString::fromStdString(stats.timecode);
        if (ui->lblPgmTimecode->text() != tc)
            ui->lblPgmTimecode->setText(tc);
    }
    if (stats.fps > 0.0) {
        const QString fpsTxt = QString("%1 FPS").arg(stats.fps, 0, 'f', 2);
        if (ui->lblPgmFps->text() != fpsTxt)
            ui->lblPgmFps->setText(fpsTxt);
    }

    const int curTab = ui->bottomWorkspaceTabs->currentIndex();
    if (curTab == 0) {
        for (ChannelCardWidget *card : m_channelCards) {
            card->refreshTelemetry();
        }
    } else if (curTab == 1) {
        for (AudioStripWidget *strip : m_audioStrips) {
            strip->updateLevels();
        }
        if (m_masterFaderWell) {
            const int masterCh = std::clamp(m_engine->masterAudioChannels(), 2, 16);
            float masterLevels[16] = {0.0f};
            bool masterLive[16] = {false};
            const bool live = !m_engine->isMasterMuted();
            for (int c = 0; c < masterCh && c < 16; ++c) {
                masterLevels[c] = std::clamp(m_engine->masterChannelLevel(c), 0.0f, 1.0f);
                masterLive[c] = live;
            }
            m_masterFaderWell->setMultiLevels(masterLevels, masterLive, masterCh);
        }
    }

    QString recInfo;
    if (m_engine->isRecording()) {
        int activeRecIdx = 0;
        for (int r = 0; r < BroadcastEngine::NUM_RECORDERS; ++r) {
            if (m_engine->isRecorderActive(r)) {
                activeRecIdx = r;
                break;
            }
        }
        const LRecorder::Stats rs = m_engine->recordingStats(activeRecIdx);
        const int sec = static_cast<int>(rs.durationWrittenMs / 1000.0);
        recInfo = QString("   |   REC %1:%2")
                      .arg(sec / 60, 2, 10, QLatin1Char('0'))
                      .arg(sec % 60, 2, 10, QLatin1Char('0'));
    }
    QString strInfo;
    if (m_engine->isStreaming()) {
        int activeStrIdx = 0;
        for (int s = 0; s < BroadcastEngine::NUM_STREAMERS; ++s) {
            if (m_engine->isStreamActive(s)) {
                activeStrIdx = s;
                break;
            }
        }
        const LStream::Stats ss = m_engine->streamingStats(activeStrIdx);
        strInfo = QString("   |   LIVE %1 Mbps").arg(ss.bitrateMbps, 0, 'f', 1);
    }

    const QString nextStatus = QString("Format: %1   |   Inputs: %2%3%4")
                                   .arg(m_engine->masterFormatLabel())
                                   .arg(m_engine->channels().size())
                                   .arg(recInfo, strInfo);
    if (nextStatus != m_lastStatusMessage) {
        m_lastStatusMessage = nextStatus;
        statusBar()->showMessage(nextStatus);
    }

    updateRecordStatusIndicator();
    updateExtOutStatusIndicator();

    if (++m_streamHealthTick >= 5) {
        m_streamHealthTick = 0;
        updateStreamHealthIndicator();
    }
    if (m_resourceMonitor && ui->lblSystemStats) {
        if (m_resourceTick == 0 || m_resourceTick >= 10) {
            m_resourceTick = 1;
            const ProcessResourceStats rs = m_resourceMonitor->latest();
            const QString gpuText = (rs.gpuPercent >= 0.0)
                                        ? QString("%1%").arg(qRound(rs.gpuPercent))
                                        : QStringLiteral("--");
            const QString ramText = (rs.ramMB >= 1024.0)
                                        ? QString("%1 GB").arg(rs.ramMB / 1024.0, 0, 'f', 1)
                                        : QString("%1 MB").arg(qRound(rs.ramMB));
            const QString nextResText =
                QStringLiteral("CPU %1%  •  GPU %2  •  RAM %3")
                    .arg(qRound(rs.cpuPercent))
                    .arg(gpuText, ramText);
            if (nextResText != m_lastResourceText) {
                const bool firstOrLenChanged =
                    m_lastResourceText.isEmpty() ||
                    std::abs(nextResText.size() - m_lastResourceText.size()) >= 2;
                m_lastResourceText = nextResText;
                ui->lblSystemStats->setText(nextResText);
                if (firstOrLenChanged) {
                    balanceBottomBarWings();
                }
            }
        } else {
            ++m_resourceTick;
        }
    }
    if (++m_autoSaveCheckTick >= 50) {
        m_autoSaveCheckTick = 0;
        flushAutoSave(true);
    }
}
