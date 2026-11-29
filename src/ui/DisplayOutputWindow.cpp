#include "DisplayOutputWindow.h"
#include "LPreview.h"
#include "LScope.h"
#include "ui_DisplayOutputWindow.h"

#include <QAction>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QScreen>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <cmath>

namespace {
LScope::ScopeType mapScopeType(int index) {
    switch (index) {
        case 1: return LScope::Scope_WaveformLuma;
        case 2: return LScope::Scope_WaveformRGB;
        case 3: return LScope::Scope_ParadeRGB;
        case 4: return LScope::Scope_Vectorscope;
        case 5: return LScope::Scope_Histogram;
        case 0:
        default: return LScope::Scope_QuadView;
    }
}
} // namespace

DisplayOutputWindow::DisplayOutputWindow(QWidget *parent)
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint),
      ui(new Ui::DisplayOutputWindow),
      m_preview(std::make_unique<LPreview>()),
      m_scope(std::make_unique<LScope>()) {
    ui->setupUi(this);
    setAttribute(Qt::WA_QuitOnClose, false);
    setFocusPolicy(Qt::StrongFocus);

    ui->videoCanvas->installEventFilter(this);
    ui->scopeCanvas->installEventFilter(this);

    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) {
        if (m_closingInternally || !isVisible())
            return;
        QScreen *fallback = resolveScreen(m_targetScreenName, m_targetScreenIndex);
        if (!fallback)
            fallback = QGuiApplication::primaryScreen();
        if (fallback) {
            const int idx = static_cast<int>(QGuiApplication::screens().indexOf(fallback));
            m_targetScreenName = fallback->name();
            m_targetScreenIndex = std::max(0, idx);
            showOnScreen(m_targetScreenName, m_targetScreenIndex, m_fullscreen, windowTitle());
        }
    });
}

DisplayOutputWindow::~DisplayOutputWindow() {
    m_closingInternally = true;
    if (m_scope) {
        m_scope->setEnabled(false);
        m_scope->setSource(nullptr);
        m_scope->clear();
        m_scope.reset();
    }
    if (m_preview) {
        m_preview->previewObject(nullptr);
        m_preview->clear();
        m_preview.reset();
    }
    delete ui;
}

QList<DisplayOutputWindow::DetectedScreenInfo> DisplayOutputWindow::detectScreens() {
    QList<DetectedScreenInfo> list;
    const QList<QScreen *> screens = QGuiApplication::screens();
    QScreen *primary = QGuiApplication::primaryScreen();

    for (int i = 0; i < screens.size(); ++i) {
        QScreen *scr = screens.at(i);
        if (!scr)
            continue;
        DetectedScreenInfo info;
        info.index = i;
        info.name = scr->name();
        info.geometry = scr->geometry();
        info.isPrimary = (scr == primary);

        const int hz = static_cast<int>(std::lround(scr->refreshRate()));
        const QString res = hz > 0
                                ? QString("%1x%2 @ %3Hz").arg(info.geometry.width()).arg(info.geometry.height()).arg(hz)
                                : QString("%1x%2").arg(info.geometry.width()).arg(info.geometry.height());
        const QString devName = info.name.trimmed().isEmpty() ? QStringLiteral("Screen") : info.name.trimmed();
        info.label = QString("Display %1: %2 (%3)%4")
                         .arg(i + 1)
                         .arg(devName, res, info.isPrimary ? QStringLiteral(" [Primary]") : QString());
        list.append(info);
    }
    return list;
}

QScreen *DisplayOutputWindow::resolveScreen(const QString &preferredName, int preferredIndex) {
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (screens.isEmpty())
        return nullptr;

    if (!preferredName.trimmed().isEmpty()) {
        for (QScreen *scr : screens) {
            if (scr && scr->name() == preferredName.trimmed())
                return scr;
        }
    }

    if (preferredIndex >= 0 && preferredIndex < screens.size()) {
        return screens.at(preferredIndex);
    }

    if (screens.size() > 1) {
        return screens.at(1);
    }
    return QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen() : screens.first();
}

void DisplayOutputWindow::showOnScreen(const QString &screenName, int screenIndex, bool fullscreen, const QString &title) {
    m_targetScreenName = screenName;
    m_targetScreenIndex = screenIndex;
    m_fullscreen = fullscreen;

    if (!title.isEmpty())
        setWindowTitle(title);

    QScreen *target = resolveScreen(screenName, screenIndex);
    const Qt::WindowFlags wantFlags = fullscreen
                                          ? (Qt::Window | Qt::FramelessWindowHint)
                                          : (Qt::Window | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint);
    if (windowFlags() != wantFlags) {
        setWindowFlags(wantFlags);
    }

    winId();
    if (target) {
        if (QWindow *wh = windowHandle()) {
            wh->setScreen(target);
        }
        const QRect g = target->geometry();
        if (fullscreen) {
            setGeometry(g);
            showFullScreen();
            if (QWindow *wh = windowHandle()) {
                wh->setScreen(target);
                wh->setGeometry(g);
            }
        } else {
            const QRect avail = target->availableGeometry();
            const int w = std::min(1280, std::max(480, (avail.width() * 4) / 5));
            const int h = std::min(720, std::max(270, (avail.height() * 4) / 5));
            const int x = avail.x() + std::max(0, (avail.width() - w) / 2);
            const int y = avail.y() + std::max(0, (avail.height() - h) / 2);
            setGeometry(x, y, w, h);
            showNormal();
        }
    } else {
        if (fullscreen)
            showFullScreen();
        else
            showNormal();
    }

    QTimer::singleShot(30, this, [this]() {
        if (m_closingInternally)
            return;
        QScreen *scr = resolveScreen(m_targetScreenName, m_targetScreenIndex);
        if (scr) {
            if (QWindow *wh = windowHandle()) {
                wh->setScreen(scr);
            }
            if (m_fullscreen) {
                if (geometry() != scr->geometry())
                    setGeometry(scr->geometry());
                if (!isFullScreen())
                    showFullScreen();
                if (QWindow *wh = windowHandle()) {
                    wh->setScreen(scr);
                    wh->setGeometry(scr->geometry());
                }
            }
        }
        applyPendingContent();
    });
}

void DisplayOutputWindow::ensureVideoInitialized() {
    if (m_previewInitialized || !m_preview || !ui->videoCanvas)
        return;
    m_previewInitialized = true;
    m_preview->setProps("ui_framework", "qt");
    m_preview->setProps("maintain_ar", "true");
    m_preview->setProps("audio_meter", "false");
    m_preview->previewEnable(ui->videoCanvas, false, true);
    syncCanvasChildrenGeometry();
}

void DisplayOutputWindow::ensureScopeInitialized() {
    if (m_scopeInitialized || !m_scope || !ui->scopeCanvas)
        return;
    m_scopeInitialized = true;
    m_scope->scopeEnable(ui->scopeCanvas);
    syncCanvasChildrenGeometry();
}

void DisplayOutputWindow::applyPendingContent() {
    if (m_closingInternally)
        return;
    if (m_isScopeMode) {
        showScopes(m_pendingScopeSource, m_pendingScopeType, m_pendingScopeIntensity, m_pendingScopeGraticule);
    } else {
        showVideoSource(m_pendingVideoSource);
    }
}

void DisplayOutputWindow::showVideoSource(LObject *source) {
    m_isScopeMode = false;
    m_pendingVideoSource = source;

    if (ui->displayStack->currentIndex() != 0)
        ui->displayStack->setCurrentIndex(0);

    if (m_scope && m_scopeInitialized) {
        m_scope->setEnabled(false);
        m_scope->setSource(nullptr);
    }

    if (!isVisible())
        return;

    if (layout())
        layout()->activate();
    if (ui->pageVideo && ui->pageVideo->layout())
        ui->pageVideo->layout()->activate();

    ensureVideoInitialized();
    if (m_preview) {
        m_preview->previewObject(source);
    }
    syncCanvasChildrenGeometry();
}

void DisplayOutputWindow::showScopes(LObject *source, int scopeTypeIndex, int intensityPercent, bool showGraticule) {
    m_isScopeMode = true;
    m_pendingScopeSource = source;
    m_pendingScopeType = scopeTypeIndex;
    m_pendingScopeIntensity = std::clamp(intensityPercent, 20, 400);
    m_pendingScopeGraticule = showGraticule;

    if (ui->displayStack->currentIndex() != 1)
        ui->displayStack->setCurrentIndex(1);

    if (m_preview && m_previewInitialized) {
        m_preview->previewObject(nullptr);
    }

    if (!isVisible())
        return;

    if (layout())
        layout()->activate();
    if (ui->pageScope && ui->pageScope->layout())
        ui->pageScope->layout()->activate();

    ensureScopeInitialized();
    if (m_scope) {
        m_scope->setScopeType(mapScopeType(m_pendingScopeType));
        m_scope->setIntensity(static_cast<float>(m_pendingScopeIntensity) / 100.0f);
        m_scope->setShowGraticule(m_pendingScopeGraticule);
        m_scope->setSource(m_pendingScopeSource);
        m_scope->setEnabled(true);
    }
    syncCanvasChildrenGeometry();
}

void DisplayOutputWindow::shutdownCleanly() {
    m_closingInternally = true;
    m_pendingVideoSource = nullptr;
    m_pendingScopeSource = nullptr;
    if (m_scope && m_scopeInitialized) {
        m_scope->setEnabled(false);
        m_scope->setSource(nullptr);
        m_scope->clear();
    }
    if (m_preview && m_previewInitialized) {
        m_preview->previewObject(nullptr);
        m_preview->clear();
    }
    close();
}

void DisplayOutputWindow::syncCanvasChildrenGeometry() {
    if (!ui)
        return;
    for (QWidget *canvas : {ui->videoCanvas, ui->scopeCanvas}) {
        if (!canvas)
            continue;
        const QRect r = canvas->rect();
        for (QObject *child : canvas->children()) {
            if (auto *cw = qobject_cast<QWidget *>(child)) {
                if (cw->geometry() != r) {
                    cw->setGeometry(r);
                }
            }
        }
    }
}

bool DisplayOutputWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched == ui->videoCanvas || watched == ui->scopeCanvas) {
        const QEvent::Type t = event->type();
        if (t == QEvent::Resize || t == QEvent::Show || t == QEvent::LayoutRequest) {
            syncCanvasChildrenGeometry();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void DisplayOutputWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    syncCanvasChildrenGeometry();
}

void DisplayOutputWindow::toggleFullscreenOnCurrentScreen() {
    m_fullscreen = !m_fullscreen;
    QScreen *scr = screen();
    if (scr) {
        m_targetScreenName = scr->name();
        const int idx = static_cast<int>(QGuiApplication::screens().indexOf(scr));
        if (idx >= 0)
            m_targetScreenIndex = idx;
    }
    showOnScreen(m_targetScreenName, m_targetScreenIndex, m_fullscreen, windowTitle());
    emit displayPlacementChanged(m_targetScreenName, m_targetScreenIndex, m_fullscreen);
}

void DisplayOutputWindow::moveToDetectedScreen(const DetectedScreenInfo &info, bool fullscreen) {
    m_targetScreenName = info.name;
    m_targetScreenIndex = info.index;
    m_fullscreen = fullscreen;
    showOnScreen(m_targetScreenName, m_targetScreenIndex, m_fullscreen, windowTitle());
    emit displayPlacementChanged(m_targetScreenName, m_targetScreenIndex, m_fullscreen);
}

void DisplayOutputWindow::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    if (event->key() == Qt::Key_F11) {
        toggleFullscreenOnCurrentScreen();
        return;
    }
    QWidget::keyPressEvent(event);
}

void DisplayOutputWindow::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        toggleFullscreenOnCurrentScreen();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void DisplayOutputWindow::contextMenuEvent(QContextMenuEvent *event) {
    QMenu menu(this);
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background-color: #181a20; border: 1px solid #3f4454; padding: 4px; color: #e4e4e7; font-size: 11px; }"
        "QMenu::item { padding: 6px 14px 6px 10px; border-radius: 3px; }"
        "QMenu::item:selected { background-color: #1d4ed8; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #2f3340; margin: 4px 6px; }"));

    QAction *fsAct = menu.addAction(tr("Fullscreen (F11)"));
    fsAct->setCheckable(true);
    fsAct->setChecked(m_fullscreen);
    connect(fsAct, &QAction::triggered, this, &DisplayOutputWindow::toggleFullscreenOnCurrentScreen);

    QMenu *moveMenu = menu.addMenu(tr("Move to Display"));
    const auto screens = detectScreens();
    QScreen *curScr = screen();
    for (const auto &s : screens) {
        QAction *sa = moveMenu->addAction(s.label);
        sa->setCheckable(true);
        sa->setChecked(curScr && curScr->name() == s.name);
        connect(sa, &QAction::triggered, this, [this, s]() {
            moveToDetectedScreen(s, m_fullscreen);
        });
    }

    menu.addSeparator();
    QAction *stopAct = menu.addAction(tr("Stop Display Output (Esc)"));
    connect(stopAct, &QAction::triggered, this, &QWidget::close);

    menu.exec(event->globalPos());
}

void DisplayOutputWindow::closeEvent(QCloseEvent *event) {
    if (m_scope && m_scopeInitialized) {
        m_scope->setEnabled(false);
        m_scope->setSource(nullptr);
        m_scope->clear();
    }
    if (m_preview && m_previewInitialized) {
        m_preview->previewObject(nullptr);
        m_preview->clear();
    }
    QWidget::closeEvent(event);
    if (!m_closingInternally) {
        emit closedByUser();
    }
}
