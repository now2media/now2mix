#include "MultiviewScopesDialog.h"
#include "BroadcastEngine.h"
#include "DisplayOutputWindow.h"
#include "LPreview.h"
#include "LScope.h"
#include "ui_MultiviewScopesDialog.h"

#include <QGuiApplication>
#include <QHideEvent>
#include <QScreen>
#include <QShowEvent>
#include <QTimer>
#include <QWindow>
#include <algorithm>

MultiviewScopesDialog::MultiviewScopesDialog(BroadcastEngine *engine, QWidget *parent)
    : QDialog(parent, Qt::Window | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint),
      ui(new Ui::MultiviewScopesDialog),
      m_engine(engine),
      m_mvPreview(std::make_unique<LPreview>()),
      m_scope(std::make_unique<LScope>()) {
    ui->setupUi(this);
    setAttribute(Qt::WA_QuitOnClose, false);

    ui->viewSplitter->setStretchFactor(0, 6);
    ui->viewSplitter->setStretchFactor(1, 4);

    refreshScopeSources();
    populateTargetScreens();

    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this](QScreen *) { populateTargetScreens(); });
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) { populateTargetScreens(); });

    connect(ui->comboMvLayout, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_engine)
            return;
        MultiviewOrientation ori = MultiviewOrientation::TOP;
        if (idx == 1) ori = MultiviewOrientation::BOTTOM;
        else if (idx == 2) ori = MultiviewOrientation::LEFT;
        else if (idx == 3) ori = MultiviewOrientation::RIGHT;
        m_engine->setMultiviewOrientation(ori);
    });

    connect(ui->comboScopeSource, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MultiviewScopesDialog::onScopeSourceChanged);
    connect(ui->comboScopeType, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MultiviewScopesDialog::onScopeTypeChanged);
    connect(ui->sliderScopeIntensity, &QSlider::valueChanged, this, [this](int val) {
        if (m_scope)
            m_scope->setIntensity(static_cast<float>(val) / 100.0f);
    });
    connect(ui->chkGraticule, &QCheckBox::toggled, this, [this](bool on) {
        if (m_scope)
            m_scope->setShowGraticule(on);
    });
    connect(ui->btnFullscreen, &QPushButton::toggled, this, [this](bool fs) {
        applyScreenFullscreen(fs);
    });
    connect(ui->comboTargetScreen, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (ui->btnFullscreen->isChecked()) {
            applyScreenFullscreen(true);
        }
    });

    if (m_engine) {
        connect(m_engine, &BroadcastEngine::channelsChanged, this, &MultiviewScopesDialog::refreshScopeSources);
        connect(m_engine, &BroadcastEngine::channelAboutToBeRemoved, this, [this](const QString &channelId) {
            if (!m_scope)
                return;
            const QString key = ui->comboScopeSource->currentData().toString();
            if (key == channelId || key == QLatin1String("__pvw__") || key == QLatin1String("__pgm__")) {
                m_scope->setSource(nullptr);
            }
        });
        connect(m_engine, &BroadcastEngine::projectAboutToReset, this, [this]() {
            if (m_scope) {
                m_scope->setSource(nullptr);
            }
            if (m_mvPreview) {
                m_mvPreview->previewObject(nullptr);
                m_mvPreview->clear();
            }
        });
        connect(m_engine, &BroadcastEngine::tallyChanged, this, [this]() {
            if (!isVisible() || !m_initialized)
                return;
            const QString key = ui->comboScopeSource->currentData().toString();
            if (key == QLatin1String("__pvw__")) {
                onScopeSourceChanged(ui->comboScopeSource->currentIndex());
            }
        });
    }
}

MultiviewScopesDialog::~MultiviewScopesDialog() {
    if (m_scope) {
        m_scope->setEnabled(false);
        m_scope->setSource(nullptr);
        m_scope->clear();
        m_scope.reset();
    }
    if (m_mvPreview) {
        m_mvPreview->previewObject(nullptr);
        m_mvPreview->clear();
        m_mvPreview.reset();
    }
    delete ui;
}

void MultiviewScopesDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    if (m_engine) {
        m_engine->setMultiviewWindowOpen(true);
        const int mvIdx = std::clamp(static_cast<int>(m_engine->multiviewOrientation()), 0, 3);
        if (ui->comboMvLayout->currentIndex() != mvIdx) {
            ui->comboMvLayout->blockSignals(true);
            ui->comboMvLayout->setCurrentIndex(mvIdx);
            ui->comboMvLayout->blockSignals(false);
        }
    }
    QTimer::singleShot(40, this, &MultiviewScopesDialog::ensureViewsInitialized);
    if (m_initialized && m_engine && m_mvPreview) {
        m_mvPreview->previewObject(m_engine->ensureMultiview());
    }
    if (m_scope && m_initialized) {
        onScopeSourceChanged(ui->comboScopeSource->currentIndex());
        m_scope->setEnabled(true);
    }
}

void MultiviewScopesDialog::hideEvent(QHideEvent *event) {
    if (m_mvPreview) {
        m_mvPreview->previewObject(nullptr);
        m_mvPreview->clear();
    }
    if (m_scope) {
        m_scope->setEnabled(false);
        m_scope->setSource(nullptr);
    }
    if (m_engine) {
        m_engine->setMultiviewWindowOpen(false);
    }
    QDialog::hideEvent(event);
}

void MultiviewScopesDialog::ensureViewsInitialized() {
    if (m_initialized || !m_engine || !isVisible())
        return;
    m_initialized = true;

    m_mvPreview->setProps("ui_framework", "qt");
    m_mvPreview->setProps("maintain_ar", "true");
    m_mvPreview->setProps("audio_meter", "false");
    m_mvPreview->previewEnable(ui->multiviewWidget, false, true);
    m_mvPreview->previewObject(m_engine->ensureMultiview());

    m_scope->scopeEnable(ui->scopeWidget);
    m_scope->setScopeType(LScope::Scope_QuadView);
    m_scope->setIntensity(1.2f);
    m_scope->setShowGraticule(true);
    m_scope->setEnabled(true);
    onScopeSourceChanged(ui->comboScopeSource->currentIndex());
}

void MultiviewScopesDialog::refreshScopeSources() {
    const QString prevData = ui->comboScopeSource->currentData().toString();
    ui->comboScopeSource->blockSignals(true);
    ui->comboScopeSource->clear();
    ui->comboScopeSource->addItem(tr("Program (Output 1)"), QStringLiteral("__pgm__"));
    ui->comboScopeSource->addItem(tr("Preview"), QStringLiteral("__pvw__"));
    if (m_engine) {
        for (const auto &ch : m_engine->channels()) {
            ui->comboScopeSource->addItem(ch->name(), ch->id());
        }
    }
    const int idx = ui->comboScopeSource->findData(prevData);
    ui->comboScopeSource->setCurrentIndex(std::max(0, idx));
    ui->comboScopeSource->blockSignals(false);
    onScopeSourceChanged(ui->comboScopeSource->currentIndex());
}

void MultiviewScopesDialog::onScopeSourceChanged(int index) {
    if (!isVisible() || !m_scope || !m_initialized || !m_engine || index < 0)
        return;
    const QString key = ui->comboScopeSource->itemData(index).toString();
    if (key == QLatin1String("__pgm__")) {
        m_scope->setSource(m_engine->programDirtySource());
    } else if (key == QLatin1String("__pvw__")) {
        m_scope->setSource(m_engine->presetPreviewSource());
    } else if (ChannelStrip *ch = m_engine->findChannel(key)) {
        m_scope->setSource(ch->outputObject());
    }
}

void MultiviewScopesDialog::onScopeTypeChanged(int index) {
    if (!m_scope)
        return;
    switch (index) {
        case 0: m_scope->setScopeType(LScope::Scope_QuadView); break;
        case 1: m_scope->setScopeType(LScope::Scope_WaveformLuma); break;
        case 2: m_scope->setScopeType(LScope::Scope_WaveformRGB); break;
        case 3: m_scope->setScopeType(LScope::Scope_ParadeRGB); break;
        case 4: m_scope->setScopeType(LScope::Scope_Vectorscope); break;
        case 5: m_scope->setScopeType(LScope::Scope_Histogram); break;
        default: m_scope->setScopeType(LScope::Scope_QuadView); break;
    }
}

void MultiviewScopesDialog::populateTargetScreens() {
    if (!ui->comboTargetScreen)
        return;
    const QString prevName = ui->comboTargetScreen->currentData().toString();
    const int prevIdx = ui->comboTargetScreen->currentIndex();

    ui->comboTargetScreen->blockSignals(true);
    ui->comboTargetScreen->clear();
    const auto screens = DisplayOutputWindow::detectScreens();
    for (const auto &s : screens) {
        ui->comboTargetScreen->addItem(s.label, s.name);
        ui->comboTargetScreen->setItemData(ui->comboTargetScreen->count() - 1, s.index, Qt::UserRole + 1);
    }
    int target = prevName.isEmpty() ? -1 : ui->comboTargetScreen->findData(prevName);
    if (target < 0 && prevIdx >= 0 && prevIdx < ui->comboTargetScreen->count())
        target = prevIdx;
    if (target < 0)
        target = (ui->comboTargetScreen->count() > 1) ? 1 : 0;
    ui->comboTargetScreen->setCurrentIndex(std::max(0, target));
    ui->comboTargetScreen->blockSignals(false);
}

void MultiviewScopesDialog::applyScreenFullscreen(bool fullscreen) {
    const QString scrName = ui->comboTargetScreen ? ui->comboTargetScreen->currentData().toString() : QString();
    const int scrIdx = ui->comboTargetScreen ? ui->comboTargetScreen->currentData(Qt::UserRole + 1).toInt() : 0;
    QScreen *target = DisplayOutputWindow::resolveScreen(scrName, scrIdx);

    winId();
    if (target) {
        if (QWindow *wh = windowHandle()) {
            wh->setScreen(target);
        }
        if (fullscreen) {
            setGeometry(target->geometry());
            showFullScreen();
            if (QWindow *wh = windowHandle()) {
                wh->setScreen(target);
                wh->setGeometry(target->geometry());
            }
        } else {
            showNormal();
            const QRect avail = target->availableGeometry();
            const int w = std::min(1280, std::max(640, (avail.width() * 4) / 5));
            const int h = std::min(720, std::max(400, (avail.height() * 4) / 5));
            setGeometry(avail.x() + (avail.width() - w) / 2, avail.y() + (avail.height() - h) / 2, w, h);
        }
    } else {
        if (fullscreen)
            showFullScreen();
        else
            showNormal();
    }
}
