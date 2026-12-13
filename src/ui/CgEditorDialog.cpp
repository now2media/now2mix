#include "CgEditorDialog.h"
#include "BroadcastEngine.h"
#include "ChannelStrip.h"
#include "LCharacter.h"
#include "LFrame.h"
#include "ui_CgEditorDialog.h"

#include <QColorDialog>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QImageReader>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QShowEvent>
#include <QStandardPaths>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>

namespace {

enum CgHandleIdx {
    HandleTL = 0,
    HandleT  = 1,
    HandleTR = 2,
    HandleR  = 3,
    HandleBR = 4,
    HandleB  = 5,
    HandleBL = 6,
    HandleL  = 7
};

static std::array<QPointF, 8> computeHandlePoints(const QRectF &r) {
    return {{
        r.topLeft(),
        QPointF(r.center().x(), r.top()),
        r.topRight(),
        QPointF(r.right(), r.center().y()),
        r.bottomRight(),
        QPointF(r.center().x(), r.bottom()),
        r.bottomLeft(),
        QPointF(r.left(), r.center().y())
    }};
}

static Qt::CursorShape cursorForHandle(int idx) {
    switch (idx) {
    case HandleTL:
    case HandleBR:
        return Qt::SizeFDiagCursor;
    case HandleTR:
    case HandleBL:
        return Qt::SizeBDiagCursor;
    case HandleL:
    case HandleR:
        return Qt::SizeHorCursor;
    case HandleT:
    case HandleB:
        return Qt::SizeVerCursor;
    default:
        return Qt::ArrowCursor;
    }
}

static QString defaultPackagesDir() {
    const QString appTemplateDir = QCoreApplication::applicationDirPath() + QStringLiteral("/templates/cg");
    if (QDir(appTemplateDir).exists())
        return appTemplateDir;

    QString local = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (local.isEmpty())
        local = QDir::homePath();
    const QString pkgDir = QDir(local).filePath(QStringLiteral("cg_packages"));
    QDir().mkpath(pkgDir);
    return pkgDir;
}

} // namespace

CgEditorDialog::CgEditorDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent)
    : QDialog(parent),
      ui(new Ui::CgEditorDialog),
      m_engine(engine),
      m_strip(strip),
      m_previewCg(std::make_unique<LCharacter>()),
      m_frameReader(std::make_unique<LFrame>()),
      m_framePollTimer(new QTimer(this)),
      m_previewRebuildTimer(new QTimer(this)),
      m_liveSyncTimer(new QTimer(this)) {
    ui->setupUi(this);
    setWindowFlags(Qt::Window |
                   Qt::WindowTitleHint |
                   Qt::WindowSystemMenuHint |
                   Qt::WindowMinimizeButtonHint |
                   Qt::WindowMaximizeButtonHint |
                   Qt::WindowFullscreenButtonHint |
                   Qt::WindowCloseButtonHint);
    setSizeGripEnabled(true);

    setWindowTitle(tr("CG Designer"));
    if (m_strip) {
        if (m_strip->isGfx()) {
            m_working = CgProjectData::fromGfxSequence(m_strip->gfxData());
            ui->btnSavePackage->setText(tr("Save .gfxs"));
        } else {
            m_working = m_strip->cgData();
        }
    }
    if (m_engine && m_engine->videoFormat().width > 0 && m_engine->videoFormat().height > 0) {
        if (m_working.items().empty()) {
            m_working.setRefCanvasSize(m_engine->videoFormat().width, m_engine->videoFormat().height);
        }
    }

    ui->comboStarterPreset->setCurrentIndex(m_working.items().empty() ? 0 : 1);

    ui->cgCanvasViewport->setAttribute(Qt::WA_OpaquePaintEvent, true);
    ui->cgCanvasViewport->setAutoFillBackground(false);
    ui->cgCanvasViewport->setMouseTracking(true);
    ui->cgCanvasViewport->setFocusPolicy(Qt::StrongFocus);
    ui->cgCanvasViewport->installEventFilter(this);

    m_previewRebuildTimer->setSingleShot(true);
    m_previewRebuildTimer->setInterval(20);
    connect(m_previewRebuildTimer, &QTimer::timeout, this, [this]() {
        rebuildPreviewEngine(true);
    });

    m_liveSyncTimer->setSingleShot(true);
    m_liveSyncTimer->setInterval(45);
    connect(m_liveSyncTimer, &QTimer::timeout, this, &CgEditorDialog::pushWorkingDataToChannel);

    m_framePollTimer->setInterval(30);
    connect(m_framePollTimer, &QTimer::timeout, this, &CgEditorDialog::pollPreviewFrame);

    // Toolbar actions
    connect(ui->btnApplyStarterPreset, &QPushButton::clicked, this, &CgEditorDialog::onApplyStarterPreset);
    connect(ui->btnAddBox, &QPushButton::clicked, this, &CgEditorDialog::onAddBoxClicked);
    connect(ui->btnAddText, &QPushButton::clicked, this, &CgEditorDialog::onAddTextClicked);
    connect(ui->btnAddImage, &QPushButton::clicked, this, &CgEditorDialog::onAddImageClicked);
    connect(ui->btnAddCrawl, &QPushButton::clicked, this, &CgEditorDialog::onAddCrawlClicked);
    connect(ui->btnAddDateTime, &QPushButton::clicked, this, &CgEditorDialog::onAddDateTimeClicked);
    connect(ui->btnAddTimer, &QPushButton::clicked, this, &CgEditorDialog::onAddTimerClicked);

    connect(ui->btnPreviewIn, &QPushButton::clicked, this, &CgEditorDialog::onTestInClicked);
    connect(ui->btnPreviewOut, &QPushButton::clicked, this, &CgEditorDialog::onTestOutClicked);
    connect(ui->btnLoadPackage, &QPushButton::clicked, this, &CgEditorDialog::onLoadPackageClicked);
    connect(ui->btnSavePackage, &QPushButton::clicked, this, &CgEditorDialog::onSavePackageClicked);

    // Layer list actions
    connect(ui->listCgItems, &QListWidget::currentRowChanged, this, &CgEditorDialog::onSelectedRowChanged);
    connect(ui->btnItemUp, &QPushButton::clicked, this, &CgEditorDialog::onMoveItemUp);
    connect(ui->btnItemDown, &QPushButton::clicked, this, &CgEditorDialog::onMoveItemDown);
    connect(ui->btnItemDuplicate, &QPushButton::clicked, this, &CgEditorDialog::onDuplicateItem);
    connect(ui->btnItemRemove, &QPushButton::clicked, this, &CgEditorDialog::onRemoveItem);

    // Global transition
    connect(ui->comboAnimPreset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingUi)
            return;
        m_working.setAnimPreset(static_cast<CgAnimPreset>(std::clamp(idx, 0, 5)));
        rebuildPreviewEngine(true);
        scheduleChannelLiveSync();
    });
    connect(ui->spinAnimDuration, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int ms) {
        if (m_updatingUi)
            return;
        m_working.setAnimDurationMs(ms);
        rebuildPreviewEngine(true);
        scheduleChannelLiveSync();
    });

    // Geometry & Inspector
    connect(ui->editItemName, &QLineEdit::textEdited, this, &CgEditorDialog::onInspectorEdited);
    connect(ui->chkItemVisible, &QCheckBox::toggled, this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinItemX, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinItemY, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinItemW, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinItemH, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinItemOpacity, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);

    // Text & Crawl
    connect(ui->editTextContent, &QPlainTextEdit::textChanged, this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinCrawlSpeed, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->editCrawlSeparator, &QLineEdit::textEdited, this, &CgEditorDialog::onInspectorEdited);

    // Image
    connect(ui->btnPickImageAsset, &QPushButton::clicked, this, &CgEditorDialog::onPickImageAsset);
    connect(ui->chkImageAspectLock, &QCheckBox::toggled, this, &CgEditorDialog::onInspectorEdited);

    // DateTime
    connect(ui->comboDateTimePreset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingUi)
            return;
        static const char *kPatterns[] = {
            "HH:mm:ss",
            "HH:mm",
            "dd.MM.yyyy",
            "dd.MM.yyyy HH:mm:ss"
        };
        if (idx >= 0 && idx < 4) {
            ui->editDateTimeFormat->setText(QString::fromLatin1(kPatterns[idx]));
            onInspectorEdited();
        }
    });
    connect(ui->editDateTimeFormat, &QLineEdit::textEdited, this, &CgEditorDialog::onInspectorEdited);

    // Timer
    connect(ui->comboTimerMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->comboTimerFormat, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinTimerMin, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinTimerSec, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->btnTimerStartPause, &QPushButton::clicked, this, [this]() {
        if (!m_strip)
            return;
        pushWorkingDataToChannel();
        m_strip->toggleCgTimer();
        updateTimerControlButtons();
        emit cgModified();
    });
    connect(ui->btnTimerReset, &QPushButton::clicked, this, [this]() {
        if (!m_strip)
            return;
        pushWorkingDataToChannel();
        m_strip->resetCgTimer();
        m_lastPreviewDynText.clear();
        updateTimerControlButtons();
        emit cgModified();
    });

    // Typography
    connect(ui->fontComboBox, &QFontComboBox::currentFontChanged, this, [this](const QFont &) {
        onInspectorEdited();
    });
    connect(ui->spinFontSize, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->comboHAlign, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinPadding, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinOutlineWidth, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->chkAutoShrink, &QCheckBox::toggled, this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinTextShadow, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);

    auto pickItemColor = [this](auto getter, auto setter, QPushButton *btn, const QString &title) {
        const int row = ui->listCgItems->currentRow();
        if (row < 0 || row >= static_cast<int>(m_working.items().size()))
            return;
        auto &it = m_working.items()[static_cast<size_t>(row)];
        const QColor cur(getter(it));
        const QColor picked = QColorDialog::getColor(cur.isValid() ? cur : QColor(Qt::white), this, title);
        if (!picked.isValid())
            return;
        setter(it, picked.name(QColor::HexRgb));
        updateColorSwatchButton(btn, getter(it));
        rebuildPreviewEngine(true);
        scheduleChannelLiveSync();
    };

    connect(ui->btnTextColor, &QPushButton::clicked, this, [pickItemColor, this]() {
        pickItemColor(
            [](const CgLayerItem &i) { return i.textColor; },
            [](CgLayerItem &i, const QString &c) { i.textColor = c; },
            ui->btnTextColor, tr("Select Text Color"));
    });
    connect(ui->btnOutlineColor, &QPushButton::clicked, this, [pickItemColor, this]() {
        pickItemColor(
            [](const CgLayerItem &i) { return i.outlineColor; },
            [](CgLayerItem &i, const QString &c) { i.outlineColor = c; },
            ui->btnOutlineColor, tr("Select Outline Color"));
    });
    connect(ui->btnFillColor, &QPushButton::clicked, this, [pickItemColor, this]() {
        pickItemColor(
            [](const CgLayerItem &i) { return i.fillColor; },
            [](CgLayerItem &i, const QString &c) { i.fillColor = c; },
            ui->btnFillColor, tr("Select Fill Color"));
    });
    connect(ui->btnGradColor2, &QPushButton::clicked, this, [pickItemColor, this]() {
        pickItemColor(
            [](const CgLayerItem &i) { return i.gradientColor2; },
            [](CgLayerItem &i, const QString &c) { i.gradientColor2 = c; },
            ui->btnGradColor2, tr("Select Gradient End Color"));
    });
    connect(ui->btnBorderColor, &QPushButton::clicked, this, [pickItemColor, this]() {
        pickItemColor(
            [](const CgLayerItem &i) { return i.borderColor; },
            [](CgLayerItem &i, const QString &c) { i.borderColor = c; },
            ui->btnBorderColor, tr("Select Border Color"));
    });

    // Box style
    connect(ui->spinBgAlpha, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->comboGradientMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinRadius, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinBoxShadow, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);
    connect(ui->spinBorderWidth, QOverload<int>::of(&QSpinBox::valueChanged), this, &CgEditorDialog::onInspectorEdited);

    // Top header controls
    connect(ui->editCgPackageName, &QLineEdit::textEdited, this, [this](const QString &txt) {
        m_working.setName(txt.trimmed());
        scheduleChannelLiveSync();
    });
    connect(ui->editCgPackageName, &QLineEdit::returnPressed, this, &CgEditorDialog::pushWorkingDataToChannel);
    connect(ui->btnApplyLive, &QPushButton::clicked, this, &CgEditorDialog::onApplyToChannelClicked);
    connect(ui->btnCloseEditor, &QPushButton::clicked, this, [this]() {
        pushWorkingDataToChannel();
        accept();
    });

    m_frameReader->readerObject(m_previewCg.get());
    syncUiFromWorkingData(m_working.items().empty() ? -1 : static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
}

CgEditorDialog::~CgEditorDialog() {
    if (m_framePollTimer)
        m_framePollTimer->stop();
    if (m_previewRebuildTimer)
        m_previewRebuildTimer->stop();
    if (m_liveSyncTimer)
        m_liveSyncTimer->stop();
    if (m_frameReader)
        m_frameReader->readerObject(nullptr);
    if (m_previewCg)
        m_previewCg->shutdownPlayback();
    delete ui;
}

void CgEditorDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    if (m_framePollTimer && !m_framePollTimer->isActive()) {
        m_framePollTimer->start();
    }
    pollPreviewFrame();
    ui->cgCanvasViewport->update();
}

QString CgEditorDialog::typeBadgeForItem(CgItemType t) const {
    switch (t) {
    case CgItemType::Box:      return QStringLiteral("BOX");
    case CgItemType::Text:     return QStringLiteral("TEXT");
    case CgItemType::Image:    return QStringLiteral("LOGO");
    case CgItemType::Crawl:    return QStringLiteral("CRAWL");
    case CgItemType::DateTime: return QStringLiteral("CLOCK");
    case CgItemType::Timer:    return QStringLiteral("TIMER");
    }
    return QStringLiteral("ITEM");
}

QString CgEditorDialog::itemListLabel(int idx, const CgLayerItem &it) const {
    const QString visPrefix = it.visible ? QString() : QStringLiteral("[Hidden] ");
    return QStringLiteral("%1#%2 [%3]  %4")
        .arg(visPrefix)
        .arg(idx + 1)
        .arg(typeBadgeForItem(it.type), it.name.isEmpty() ? it.id : it.name);
}

void CgEditorDialog::updateColorSwatchButton(QPushButton *btn, const QString &hex) {
    if (!btn)
        return;
    const QColor c(hex.isEmpty() ? QStringLiteral("#ffffff") : hex);
    const QString clean = c.name(QColor::HexRgb).toUpper();
    const QString fg = (c.lightness() > 140) ? QStringLiteral("#0f172a") : QStringLiteral("#ffffff");
    btn->setText(clean);
    btn->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: %2; border: 1px solid #475569; border-radius: 4px; font-weight: bold; padding: 2px 6px; }")
            .arg(clean, fg));
}

void CgEditorDialog::syncUiFromWorkingData(int selectRow) {
    m_updatingUi = true;

    ui->editCgPackageName->setText(m_working.name());
    ui->comboAnimPreset->setCurrentIndex(std::clamp(static_cast<int>(m_working.animPreset()), 0, 5));
    ui->spinAnimDuration->setValue(m_working.animDurationMs());

    ui->listCgItems->blockSignals(true);
    ui->listCgItems->clear();
    for (size_t i = 0; i < m_working.items().size(); ++i) {
        ui->listCgItems->addItem(itemListLabel(static_cast<int>(i), m_working.items()[i]));
    }
    ui->listCgItems->blockSignals(false);

    int target = selectRow;
    if (target < 0 && !m_working.items().empty())
        target = static_cast<int>(m_working.items().size()) - 1;
    if (target >= static_cast<int>(m_working.items().size()))
        target = static_cast<int>(m_working.items().size()) - 1;

    ui->listCgItems->setCurrentRow(target);
    m_updatingUi = false;

    populateInspectorForRow(target);
    updatePackageStatusLabel();
    updateTimerControlButtons();
}

void CgEditorDialog::populateInspectorForRow(int row) {
    const bool valid = (row >= 0 && row < static_cast<int>(m_working.items().size()));
    ui->groupGeometry->setEnabled(valid);
    ui->groupTextContent->setEnabled(valid);
    ui->groupImageAsset->setEnabled(valid);
    ui->groupDateTimeProps->setEnabled(valid);
    ui->groupTimerProps->setEnabled(valid);
    ui->groupTypography->setEnabled(valid);
    ui->groupBoxStyle->setEnabled(valid);

    if (!valid) {
        ui->groupTextContent->setVisible(false);
        ui->groupImageAsset->setVisible(false);
        ui->groupDateTimeProps->setVisible(false);
        ui->groupTimerProps->setVisible(false);
        ui->groupTypography->setVisible(false);
        ui->groupBoxStyle->setVisible(true);
        return;
    }

    m_updatingUi = true;
    const CgLayerItem &it = m_working.items()[static_cast<size_t>(row)];

    ui->editItemName->setText(it.name);
    ui->chkItemVisible->setChecked(it.visible);
    ui->spinItemX->setValue(static_cast<int>(std::lround(it.x)));
    ui->spinItemY->setValue(static_cast<int>(std::lround(it.y)));
    ui->spinItemW->setValue(std::max(16, static_cast<int>(std::lround(it.w))));
    ui->spinItemH->setValue(std::max(16, static_cast<int>(std::lround(it.h))));
    ui->spinItemOpacity->setValue(it.opacity);

    const bool isTextOrCrawl = (it.type == CgItemType::Text || it.type == CgItemType::Crawl);
    const bool isImage = (it.type == CgItemType::Image);
    const bool isDateTime = (it.type == CgItemType::DateTime);
    const bool isTimer = (it.type == CgItemType::Timer);
    const bool hasTextTypo = (isTextOrCrawl || isDateTime || isTimer);

    ui->groupTextContent->setVisible(isTextOrCrawl);
    ui->groupImageAsset->setVisible(isImage);
    ui->groupDateTimeProps->setVisible(isDateTime);
    ui->groupTimerProps->setVisible(isTimer);
    ui->groupTypography->setVisible(hasTextTypo);
    ui->groupBoxStyle->setVisible(true);

    if (isTextOrCrawl) {
        ui->groupTextContent->setTitle(it.type == CgItemType::Crawl ? tr("Crawl Ticker Content") : tr("Text Content"));
        ui->editTextContent->setPlainText(it.text);
        ui->crawlExtraWidget->setVisible(it.type == CgItemType::Crawl);
        ui->spinCrawlSpeed->setValue(std::clamp(static_cast<int>(std::lround(it.crawlSpeed)), -5, 5));
        ui->editCrawlSeparator->setText(it.crawlSeparator);
    } else if (isImage) {
        ui->lblImageAssetInfo->setText(
            it.assetKey.isEmpty()
                ? tr("No image embedded yet (Click 'Embed Image...')")
                : tr("Embedded in .n2mcg: %1").arg(QFileInfo(it.assetKey).fileName()));
        ui->chkImageAspectLock->setChecked(it.aspectLock);
    } else if (isDateTime) {
        ui->editDateTimeFormat->setText(it.dateTimeFormat);
        if (it.dateTimeFormat == QLatin1String("HH:mm:ss"))
            ui->comboDateTimePreset->setCurrentIndex(0);
        else if (it.dateTimeFormat == QLatin1String("HH:mm"))
            ui->comboDateTimePreset->setCurrentIndex(1);
        else if (it.dateTimeFormat == QLatin1String("dd.MM.yyyy"))
            ui->comboDateTimePreset->setCurrentIndex(2);
        else if (it.dateTimeFormat == QLatin1String("dd.MM.yyyy HH:mm:ss"))
            ui->comboDateTimePreset->setCurrentIndex(3);
        else
            ui->comboDateTimePreset->setCurrentIndex(4);
    } else if (isTimer) {
        ui->comboTimerMode->setCurrentIndex(std::clamp(it.timerMode, 0, 1));
        ui->comboTimerFormat->setCurrentIndex(std::clamp(it.timerFormat, 0, 2));
        ui->spinTimerMin->setValue(it.timerInitialSec / 60);
        ui->spinTimerSec->setValue(it.timerInitialSec % 60);
        updateTimerControlButtons();
    }

    ui->fontComboBox->setCurrentFont(QFont(it.fontFamily));
    ui->spinFontSize->setValue(it.fontSize);
    updateColorSwatchButton(ui->btnTextColor, it.textColor);
    if (it.hAlign.compare(QLatin1String("Center"), Qt::CaseInsensitive) == 0)
        ui->comboHAlign->setCurrentIndex(1);
    else if (it.hAlign.compare(QLatin1String("Right"), Qt::CaseInsensitive) == 0)
        ui->comboHAlign->setCurrentIndex(2);
    else
        ui->comboHAlign->setCurrentIndex(0);
    ui->spinPadding->setValue(it.padding);
    ui->spinOutlineWidth->setValue(it.outlineWidth);
    updateColorSwatchButton(ui->btnOutlineColor, it.outlineColor);
    ui->chkAutoShrink->setChecked(it.autoShrink);
    ui->spinTextShadow->setValue(it.textShadowAlpha);

    updateColorSwatchButton(ui->btnFillColor, it.fillColor);
    ui->spinBgAlpha->setValue(it.bgAlpha);
    ui->comboGradientMode->setCurrentIndex(std::clamp(it.gradientMode, 0, 2));
    updateColorSwatchButton(ui->btnGradColor2, it.gradientColor2);
    ui->btnGradColor2->setEnabled(it.gradientMode > 0);
    ui->spinRadius->setValue(it.radius);
    ui->spinBoxShadow->setValue(it.shadowAlpha);
    ui->spinBorderWidth->setValue(it.borderWidth);
    updateColorSwatchButton(ui->btnBorderColor, it.borderColor);

    m_updatingUi = false;
}

void CgEditorDialog::onSelectedRowChanged(int row) {
    if (m_updatingUi)
        return;
    populateInspectorForRow(row);
    ui->cgCanvasViewport->update();
}

void CgEditorDialog::onInspectorEdited() {
    if (m_updatingUi)
        return;
    const int row = ui->listCgItems->currentRow();
    if (row < 0 || row >= static_cast<int>(m_working.items().size()))
        return;

    CgLayerItem &it = m_working.items()[static_cast<size_t>(row)];
    it.name = ui->editItemName->text().trimmed();
    it.visible = ui->chkItemVisible->isChecked();
    it.x = static_cast<float>(ui->spinItemX->value());
    it.y = static_cast<float>(ui->spinItemY->value());
    it.w = static_cast<float>(ui->spinItemW->value());
    it.h = static_cast<float>(ui->spinItemH->value());
    it.opacity = ui->spinItemOpacity->value();

    if (it.type == CgItemType::Text || it.type == CgItemType::Crawl) {
        it.text = ui->editTextContent->toPlainText();
        if (it.type == CgItemType::Crawl) {
            it.crawlSpeed = static_cast<float>(ui->spinCrawlSpeed->value());
            it.crawlSeparator = ui->editCrawlSeparator->text();
        }
    } else if (it.type == CgItemType::Image) {
        it.aspectLock = ui->chkImageAspectLock->isChecked();
    } else if (it.type == CgItemType::DateTime) {
        it.dateTimeFormat = ui->editDateTimeFormat->text();
    } else if (it.type == CgItemType::Timer) {
        it.timerMode = ui->comboTimerMode->currentIndex();
        it.timerFormat = ui->comboTimerFormat->currentIndex();
        it.timerInitialSec = ui->spinTimerMin->value() * 60 + ui->spinTimerSec->value();
    }

    it.fontFamily = ui->fontComboBox->currentFont().family();
    it.fontSize = ui->spinFontSize->value();
    const int alignIdx = ui->comboHAlign->currentIndex();
    it.hAlign = (alignIdx == 1) ? QStringLiteral("Center")
                                : (alignIdx == 2 ? QStringLiteral("Right") : QStringLiteral("Left"));
    it.padding = ui->spinPadding->value();
    it.outlineWidth = ui->spinOutlineWidth->value();
    it.autoShrink = ui->chkAutoShrink->isChecked();
    it.textShadowAlpha = ui->spinTextShadow->value();

    it.bgAlpha = ui->spinBgAlpha->value();
    it.gradientMode = ui->comboGradientMode->currentIndex();
    ui->btnGradColor2->setEnabled(it.gradientMode > 0);
    it.radius = ui->spinRadius->value();
    it.shadowAlpha = ui->spinBoxShadow->value();
    it.borderWidth = ui->spinBorderWidth->value();

    if (QListWidgetItem *li = ui->listCgItems->item(row)) {
        li->setText(itemListLabel(row, it));
    }

    m_lastPreviewDynText.clear();
    rebuildPreviewEngine(true);
    ui->cgCanvasViewport->update();
    scheduleChannelLiveSync();
}

void CgEditorDialog::onApplyStarterPreset() {
    const int idx = std::clamp(ui->comboStarterPreset->currentIndex(), 0, 4);
    const int cw = m_working.refCanvasWidth();
    const int ch = m_working.refCanvasHeight();
    m_working.loadStarterPreset(static_cast<CgStarterPreset>(idx), cw, ch);
    m_lastPreviewDynText.clear();
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onAddBoxClicked() {
    CgLayerItem it;
    it.id = m_working.nextItemId();
    it.name = tr("Box %1").arg(m_working.items().size() + 1);
    it.type = CgItemType::Box;
    it.x = std::round(m_working.refCanvasWidth() * 0.06f);
    it.y = std::round(m_working.refCanvasHeight() * 0.80f);
    it.w = std::round(m_working.refCanvasWidth() * 0.44f);
    it.h = std::round(m_working.refCanvasHeight() * 0.10f);
    it.fillColor = QStringLiteral("#0f172a");
    it.gradientMode = 2;
    it.gradientColor2 = QStringLiteral("#1e3a8a");
    it.bgAlpha = 92;
    it.radius = 8;
    it.shadowAlpha = 45;
    m_working.items().push_back(it);
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onAddTextClicked() {
    CgLayerItem it;
    it.id = m_working.nextItemId();
    it.name = tr("Text %1").arg(m_working.items().size() + 1);
    it.type = CgItemType::Text;
    it.x = std::round(m_working.refCanvasWidth() * 0.08f);
    it.y = std::round(m_working.refCanvasHeight() * 0.81f);
    it.w = std::round(m_working.refCanvasWidth() * 0.40f);
    it.h = std::round(m_working.refCanvasHeight() * 0.065f);
    it.text = tr("Headline Text");
    it.fontSize = 38;
    it.bgAlpha = 0;
    it.shadowAlpha = 0;
    m_working.items().push_back(it);
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onAddImageClicked() {
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Embed Image / Logo into CG Package"),
        QString(),
        tr("Images (*.png *.webp *.jpg *.jpeg *.bmp *.svg);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    const QString key = m_working.importImageAsset(path);
    if (key.isEmpty())
        return;

    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize imgSz = reader.size();

    CgLayerItem it;
    it.id = m_working.nextItemId();
    it.name = QFileInfo(path).completeBaseName();
    it.type = CgItemType::Image;
    it.assetKey = key;
    it.runtimeFilePath = m_working.resolveAssetRuntimePath(key);
    it.bgAlpha = 0;
    it.shadowAlpha = 0;

    const float cw = static_cast<float>(m_working.refCanvasWidth());
    const float ch = static_cast<float>(m_working.refCanvasHeight());
    if (imgSz.width() > 0 && imgSz.height() > 0) {
        const double maxW = cw * 0.22;
        const double maxH = ch * 0.22;
        const double sc = std::min({1.0, maxW / imgSz.width(), maxH / imgSz.height()});
        it.w = std::max(24.0f, static_cast<float>(std::round(imgSz.width() * sc)));
        it.h = std::max(24.0f, static_cast<float>(std::round(imgSz.height() * sc)));
    } else {
        it.w = std::round(cw * 0.14f);
        it.h = std::round(cw * 0.14f);
    }
    it.x = std::round(cw - it.w - cw * 0.04f);
    it.y = std::round(ch * 0.05f);

    m_working.items().push_back(it);
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onPickImageAsset() {
    const int row = ui->listCgItems->currentRow();
    if (row < 0 || row >= static_cast<int>(m_working.items().size()))
        return;
    CgLayerItem &it = m_working.items()[static_cast<size_t>(row)];
    if (it.type != CgItemType::Image)
        return;

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Replace Embedded Package Image"),
        QString(),
        tr("Images (*.png *.webp *.jpg *.jpeg *.bmp *.svg);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    const QString key = m_working.importImageAsset(path);
    if (key.isEmpty())
        return;

    it.assetKey = key;
    it.runtimeFilePath = m_working.resolveAssetRuntimePath(key);
    populateInspectorForRow(row);
    updatePackageStatusLabel();
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onAddCrawlClicked() {
    CgLayerItem it;
    it.id = m_working.nextItemId();
    it.name = tr("Crawl Ticker");
    it.type = CgItemType::Crawl;
    it.x = 0.0f;
    it.y = std::round(m_working.refCanvasHeight() * 0.93f);
    it.w = static_cast<float>(m_working.refCanvasWidth());
    it.h = std::round(m_working.refCanvasHeight() * 0.062f);
    it.text = tr("Breaking news headlines and live studio updates scroll here");
    it.fontSize = 28;
    it.fillColor = QStringLiteral("#090d16");
    it.bgAlpha = 90;
    it.radius = 0;
    it.shadowAlpha = 0;
    it.crawlSpeed = -1.0f;
    m_working.items().push_back(it);
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onAddDateTimeClicked() {
    CgLayerItem it;
    it.id = m_working.nextItemId();
    it.name = tr("Live Clock");
    it.type = CgItemType::DateTime;
    it.w = std::round(m_working.refCanvasWidth() * 0.12f);
    it.h = std::round(m_working.refCanvasHeight() * 0.052f);
    it.x = std::round(m_working.refCanvasWidth() - it.w - m_working.refCanvasWidth() * 0.04f);
    it.y = std::round(m_working.refCanvasHeight() * 0.05f);
    it.dateTimeFormat = QStringLiteral("HH:mm:ss");
    it.fontSize = 28;
    it.hAlign = QStringLiteral("Center");
    it.fillColor = QStringLiteral("#0f172a");
    it.bgAlpha = 88;
    it.radius = 6;
    m_working.items().push_back(it);
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onAddTimerClicked() {
    CgLayerItem it;
    it.id = m_working.nextItemId();
    it.name = tr("Countdown / Timer");
    it.type = CgItemType::Timer;
    it.w = std::round(m_working.refCanvasWidth() * 0.11f);
    it.h = std::round(m_working.refCanvasHeight() * 0.055f);
    it.x = std::round(m_working.refCanvasWidth() * 0.05f);
    it.y = std::round(m_working.refCanvasHeight() * 0.05f);
    it.timerMode = 0;   // Countdown
    it.timerFormat = 0; // mm:ss
    it.timerInitialSec = 300;
    it.fontSize = 30;
    it.hAlign = QStringLiteral("Center");
    it.fillColor = QStringLiteral("#b91c1c");
    it.bgAlpha = 92;
    it.radius = 6;
    m_working.items().push_back(it);
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onMoveItemUp() {
    const int row = ui->listCgItems->currentRow();
    if (row > 0 && row < static_cast<int>(m_working.items().size())) {
        std::swap(m_working.items()[static_cast<size_t>(row)], m_working.items()[static_cast<size_t>(row - 1)]);
        syncUiFromWorkingData(row - 1);
        rebuildPreviewEngine(true);
        scheduleChannelLiveSync();
    }
}

void CgEditorDialog::onMoveItemDown() {
    const int row = ui->listCgItems->currentRow();
    if (row >= 0 && row + 1 < static_cast<int>(m_working.items().size())) {
        std::swap(m_working.items()[static_cast<size_t>(row)], m_working.items()[static_cast<size_t>(row + 1)]);
        syncUiFromWorkingData(row + 1);
        rebuildPreviewEngine(true);
        scheduleChannelLiveSync();
    }
}

void CgEditorDialog::onDuplicateItem() {
    const int row = ui->listCgItems->currentRow();
    if (row < 0 || row >= static_cast<int>(m_working.items().size()))
        return;
    CgLayerItem copy = m_working.items()[static_cast<size_t>(row)];
    copy.id = m_working.nextItemId();
    copy.name += tr(" Copy");
    copy.x += 24.0f;
    copy.y += 24.0f;
    m_working.items().push_back(copy);
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onRemoveItem() {
    const int row = ui->listCgItems->currentRow();
    if (row < 0 || row >= static_cast<int>(m_working.items().size()))
        return;
    m_working.items().erase(m_working.items().begin() + row);
    syncUiFromWorkingData(std::min(row, static_cast<int>(m_working.items().size()) - 1));
    rebuildPreviewEngine(true);
    scheduleChannelLiveSync();
}

void CgEditorDialog::onTestInClicked() {
    if (!m_previewCg || m_working.items().empty())
        return;
    m_previewAnimating = true;
    m_previewCg->seekPlayback(0);
    m_previewCg->startPlayback();
    m_previewCg->forceUpdate();
}

void CgEditorDialog::onTestOutClicked() {
    if (!m_previewCg || m_working.items().empty())
        return;
    m_previewAnimating = true;
    m_previewCg->stopPlayback();
    m_previewCg->forceUpdate();
}

QImage CgEditorDialog::buildPackageThumbnailImage() const {
    QImage thumb(320, 180, QImage::Format_ARGB32_Premultiplied);
    thumb.fill(QColor(11, 15, 25));
    QPainter p(&thumb);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (!m_frameImage.isNull()) {
        p.drawImage(thumb.rect(), m_frameImage);
    }
    p.setPen(QColor(51, 65, 85));
    p.drawRect(0, 0, thumb.width() - 1, thumb.height() - 1);
    return thumb;
}

void CgEditorDialog::onLoadPackageClicked() {
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Open Now2Mix CG Package"),
        defaultPackagesDir(),
        tr("Now2Mix CG Package (*.n2mcg);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    CgProjectData loaded;
    if (!loaded.loadFromPackage(path)) {
        QMessageBox::warning(this, tr("Open .n2mcg"), tr("Could not open .n2mcg package file."));
        return;
    }

    m_working = std::move(loaded);
    m_lastPreviewDynText.clear();
    syncUiFromWorkingData(static_cast<int>(m_working.items().size()) - 1);
    rebuildPreviewEngine(true);
    pushWorkingDataToChannel();
}

void CgEditorDialog::onSavePackageClicked() {
    if (m_strip && m_strip->isGfx() && !m_strip->gfxData().filePath().isEmpty()) {
        if (!m_strip->applyGfxFromCgData(m_working, true, true, buildPackageThumbnailImage())) {
            QMessageBox::warning(this, tr("Save .gfxs"), tr("Failed to save .gfxs template file."));
            return;
        }
        emit cgModified();
        return;
    }

    const QString suggestedName = m_working.name().trimmed().isEmpty()
                                      ? QStringLiteral("custom_cg.n2mcg")
                                      : (m_working.name().trimmed() + QStringLiteral(".n2mcg"));
    const QString startFile = QDir(defaultPackagesDir()).filePath(suggestedName);

    QString path = QFileDialog::getSaveFileName(
        this,
        tr("Save Self-Contained CG Package (.n2mcg)"),
        startFile,
        tr("Now2Mix CG Package (*.n2mcg)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    if (!path.endsWith(QStringLiteral(".n2mcg"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".n2mcg");
    }

    const QImage thumb = buildPackageThumbnailImage();
    if (!m_working.saveToPackage(path, thumb)) {
        QMessageBox::warning(this, tr("Save .n2mcg"), tr("Failed to write .n2mcg package."));
        return;
    }

    ui->editCgPackageName->setText(m_working.name());
    updatePackageStatusLabel();
    pushWorkingDataToChannel();
}

void CgEditorDialog::onApplyToChannelClicked() {
    if (m_strip && m_strip->isGfx()) {
        if (!m_strip->gfxData().filePath().isEmpty()) {
            if (!m_strip->applyGfxFromCgData(m_working, true, true, buildPackageThumbnailImage())) {
                QMessageBox::warning(this, tr("Save .gfxs"), tr("Failed to save .gfxs template file."));
                return;
            }
        } else {
            m_strip->applyGfxFromCgData(m_working, true, false);
        }
        emit cgModified();
        return;
    }
    pushWorkingDataToChannel();
}

void CgEditorDialog::updatePackageStatusLabel() {
    int imgCount = 0;
    for (const auto &it : m_working.items()) {
        if (it.type == CgItemType::Image && !it.assetKey.isEmpty())
            ++imgCount;
    }
    const QString pkgInfo = m_working.packagePath().isEmpty()
                                ? tr("Embedded in project")
                                : QFileInfo(m_working.packagePath()).fileName();
    ui->lblPackageStatus->setText(
        tr("%1  •  %2 layer(s), %3 embedded image(s)")
            .arg(pkgInfo)
            .arg(m_working.items().size())
            .arg(imgCount));
}

void CgEditorDialog::updateTimerControlButtons() {
    const bool running = m_strip && m_strip->isCgTimerRunning();
    ui->btnTimerStartPause->setText(running ? tr("⏸ Pause") : tr("▶ Start"));
}

void CgEditorDialog::rebuildPreviewEngine(bool parkAtInStop) {
    if (!m_previewCg)
        return;

    // LCharacter's internal m_compFrame is allocated at 1920x1080 in now2sdk;
    // render preview at 1920x1080 so canvas items and selection handles match 1:1
    videoFormatProps pvf{};
    pvf.setVideoFormat = vF::HD1080_50p;
    pvf.width = 1920;
    pvf.height = 1080;
    pvf.fps = (m_engine && m_engine->videoFormat().fps > 0.0) ? m_engine->videoFormat().fps : 50.0;
    pvf.colorSpace = cS::fcc_YUVA420P;

    const int curTmr = m_strip ? m_strip->currentCgTimerSeconds() : m_working.primaryTimerInitialSeconds();
    m_previewAnimating = !parkAtInStop;
    m_working.applyToCharacter(m_previewCg.get(), pvf, curTmr, parkAtInStop, false);
}

void CgEditorDialog::scheduleChannelLiveSync() {
    updatePackageStatusLabel();
    if (ui->chkLiveSync->isChecked() && m_liveSyncTimer) {
        m_liveSyncTimer->start();
    }
}

void CgEditorDialog::pushWorkingDataToChannel() {
    if (!m_strip)
        return;
    if (m_strip->isCg()) {
        m_working.setPreviewImage(buildPackageThumbnailImage());
        m_strip->applyCgData(m_working, true);
        updateTimerControlButtons();
        emit cgModified();
    } else if (m_strip->isGfx()) {
        m_strip->applyGfxFromCgData(m_working, true);
        emit cgModified();
    }
}

void CgEditorDialog::pollPreviewFrame() {
    if (!isVisible() || !m_previewCg || !m_frameReader)
        return;

    if (m_previewAnimating && m_previewCg->isPlaybackFinished()) {
        // After Test OUT finishes, automatically return to stationary edit frame after a brief beat
        m_previewAnimating = false;
        const double fps = (m_engine && m_engine->videoFormat().fps > 0.0) ? m_engine->videoFormat().fps : 50.0;
        m_previewCg->seekPlayback(m_working.bakedInStopFrame(fps));
    }

    // Tick live DateTime & Timer inside the editor preview as well
    const int tmrSec = m_strip ? m_strip->currentCgTimerSeconds() : m_working.primaryTimerInitialSeconds();
    for (const auto &it : m_working.items()) {
        if (!it.visible)
            continue;
        if (it.type == CgItemType::DateTime) {
            const QString txt = CgProjectData::formatDateTimeItem(it);
            if (m_lastPreviewDynText.value(it.id) != txt) {
                m_lastPreviewDynText.insert(it.id, txt);
                m_working.updateLiveTextInCharacter(m_previewCg.get(), it.id, txt);
            }
        } else if (it.type == CgItemType::Timer) {
            const QString txt = CgProjectData::formatTimerSeconds(tmrSec, it.timerFormat);
            if (m_lastPreviewDynText.value(it.id) != txt) {
                m_lastPreviewDynText.insert(it.id, txt);
                m_working.updateLiveTextInCharacter(m_previewCg.get(), it.id, txt);
            }
        }
    }
    updateTimerControlButtons();

    if (m_working.items().empty()) {
        if (!m_frameImage.isNull()) {
            m_frameImage = QImage();
            m_pixelBuffer.clear();
            ui->cgCanvasViewport->update();
        }
        return;
    }

    LFrame::Video v = m_frameReader->getVideo();
    if (!v.isValid() || v.linesize < v.width * 4)
        return;
    const size_t minBytes = static_cast<size_t>(v.linesize) * static_cast<size_t>(v.height);
    if (v.data.size() < minBytes)
        return;

    m_pixelBuffer = std::move(v.data);
    m_frameImage = QImage(m_pixelBuffer.data(), v.width, v.height, v.linesize, QImage::Format_RGBA8888);
    ui->cgCanvasViewport->update();
}

QRectF CgEditorDialog::canvasStageRect() const {
    const double cw = std::max(1, m_working.refCanvasWidth());
    const double ch = std::max(1, m_working.refCanvasHeight());
    const double aspect = cw / ch;
    const double vw = std::max(1, ui->cgCanvasViewport->width());
    const double vh = std::max(1, ui->cgCanvasViewport->height());

    double sw = vw;
    double sh = vh;
    if ((vw / vh) > aspect)
        sw = vh * aspect;
    else
        sh = vw / aspect;
    return QRectF((vw - sw) * 0.5, (vh - sh) * 0.5, sw, sh);
}

QRectF CgEditorDialog::itemToWidgetRect(const CgLayerItem &it, const QRectF &stageRect) const {
    const double sx = stageRect.width() / std::max(1, m_working.refCanvasWidth());
    const double sy = stageRect.height() / std::max(1, m_working.refCanvasHeight());
    return QRectF(stageRect.left() + it.x * sx,
                  stageRect.top() + it.y * sy,
                  it.w * sx,
                  it.h * sy);
}

int CgEditorDialog::hitTestHandle(const QRectF &itemRect, const QPointF &pt) const {
    const auto pts = computeHandlePoints(itemRect);
    constexpr double kRadiusSq = 8.5 * 8.5;
    int best = -1;
    double bestD2 = kRadiusSq;
    for (int i = 0; i < 8; ++i) {
        const double dx = pt.x() - pts[static_cast<size_t>(i)].x();
        const double dy = pt.y() - pts[static_cast<size_t>(i)].y();
        const double d2 = dx * dx + dy * dy;
        if (d2 <= bestD2) {
            bestD2 = d2;
            best = i;
        }
    }
    return best;
}

int CgEditorDialog::hitTestItem(const QPointF &pt, const QRectF &stageRect) const {
    for (int i = static_cast<int>(m_working.items().size()) - 1; i >= 0; --i) {
        const auto &it = m_working.items()[static_cast<size_t>(i)];
        if (!it.visible)
            continue;
        if (itemToWidgetRect(it, stageRect).adjusted(-3.0, -3.0, 3.0, 3.0).contains(pt))
            return i;
    }
    return -1;
}

void CgEditorDialog::updateCanvasCursor(const QPointF &pt) {
    const QRectF stage = canvasStageRect();
    const int sel = ui->listCgItems->currentRow();
    int nh = -1;
    int ni = -1;

    if (sel >= 0 && sel < static_cast<int>(m_working.items().size()) &&
        m_working.items()[static_cast<size_t>(sel)].visible) {
        nh = hitTestHandle(itemToWidgetRect(m_working.items()[static_cast<size_t>(sel)], stage), pt);
    }
    if (nh >= 0) {
        ui->cgCanvasViewport->setCursor(cursorForHandle(nh));
    } else {
        ni = hitTestItem(pt, stage);
        ui->cgCanvasViewport->setCursor(
            ni >= 0 ? (ni == sel ? Qt::SizeAllCursor : Qt::PointingHandCursor) : Qt::ArrowCursor);
    }

    if (nh != m_hoverHandle || ni != m_hoverItem) {
        m_hoverHandle = nh;
        m_hoverItem = ni;
        ui->cgCanvasViewport->update();
    }
}

void CgEditorDialog::paintCanvas(QWidget *viewport) {
    QPainter p(viewport);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRect full = viewport->rect();
    const QRectF stage = canvasStageRect();
    const QRect stageI = stage.toAlignedRect();
    const int cw = m_working.refCanvasWidth();
    const int ch = m_working.refCanvasHeight();

    p.fillRect(full, QColor(7, 10, 18));

    // Alpha checkerboard + LCharacter RGBA frame (LCharacter is top-down Cairo -> direct drawImage)
    p.save();
    p.setClipRect(stage);
    constexpr int kCell = 16;
    const QColor cDark(15, 21, 34);
    const QColor cLight(26, 35, 54);
    for (int y = stageI.top(); y < stageI.bottom(); y += kCell) {
        const int cy = (y - stageI.top()) / kCell;
        for (int x = stageI.left(); x < stageI.right(); x += kCell) {
            const int cx = (x - stageI.left()) / kCell;
            p.fillRect(QRect(x, y, kCell, kCell), ((cx + cy) % 2 == 0) ? cLight : cDark);
        }
    }

    if (!m_working.items().empty() && !m_frameImage.isNull()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(stage, m_frameImage, QRectF(0.0, 0.0, m_frameImage.width(), m_frameImage.height()));
    } else if (m_working.items().empty()) {
        p.setPen(QColor(148, 163, 184, 210));
        QFont hf = p.font();
        hf.setPointSize(10);
        hf.setBold(true);
        p.setFont(hf);
        p.drawText(stage, Qt::AlignCenter,
                   tr("Empty CG Canvas\nUse '+ Box', '+ Text', '+ Logo', '+ Crawl', '+ DateTime', or '+ Timer' above"));
    }

    // Broadcast title-safe (90% & 80%) subtle guides + center ticks
    p.setPen(QPen(QColor(255, 255, 255, 32), 1.0, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(stage.adjusted(stage.width() * 0.05, stage.height() * 0.05,
                              -stage.width() * 0.05, -stage.height() * 0.05));
    p.setPen(QPen(QColor(255, 255, 255, 65), 1.0));
    const double cx = stage.center().x();
    const double cy = stage.center().y();
    p.drawLine(QPointF(cx, stage.top()), QPointF(cx, stage.top() + 10.0));
    p.drawLine(QPointF(cx, stage.bottom() - 10.0), QPointF(cx, stage.bottom()));
    p.drawLine(QPointF(stage.left(), cy), QPointF(stage.left() + 10.0, cy));
    p.drawLine(QPointF(stage.right() - 10.0, cy), QPointF(stage.right(), cy));
    p.restore();

    p.setPen(QPen(QColor(71, 85, 105, 220), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(stage.adjusted(0.5, 0.5, -0.5, -0.5));

    const int sel = ui->listCgItems->currentRow();
    QFont bf = p.font();
    bf.setPointSize(8);
    bf.setBold(true);
    p.setFont(bf);
    const QFontMetrics fm(bf);

    if (!m_previewAnimating) {
        for (int i = 0; i < static_cast<int>(m_working.items().size()); ++i) {
            const auto &it = m_working.items()[static_cast<size_t>(i)];
            if (i == sel || !it.visible)
                continue;
            const QRectF ir = itemToWidgetRect(it, stage);
            const bool hov = (i == m_hoverItem && m_dragMode == 0);
            p.setPen(QPen(hov ? QColor(56, 189, 248, 220) : QColor(148, 163, 184, 110),
                          hov ? 1.4 : 1.0,
                          hov ? Qt::SolidLine : Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRect(ir);
        }

        if (m_dragMode != 0) {
            p.setPen(QPen(QColor(251, 146, 60, 225), 1.2, Qt::DashLine));
            if (m_snapX) {
                const double sx = stage.left() + (m_snapCanvasX / std::max(1, cw)) * stage.width();
                p.drawLine(QPointF(sx, stage.top()), QPointF(sx, stage.bottom()));
            }
            if (m_snapY) {
                const double sy = stage.top() + (m_snapCanvasY / std::max(1, ch)) * stage.height();
                p.drawLine(QPointF(stage.left(), sy), QPointF(stage.right(), sy));
            }
        }

        if (sel >= 0 && sel < static_cast<int>(m_working.items().size())) {
            const auto &it = m_working.items()[static_cast<size_t>(sel)];
            if (it.visible) {
                const QRectF ir = itemToWidgetRect(it, stage);
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(QColor(0, 162, 232), 1.6));
                p.drawRect(ir);

                const auto handles = computeHandlePoints(ir);
                for (int h = 0; h < 8; ++h) {
                    const bool act = (m_dragMode == h + 2) || (m_dragMode == 0 && m_hoverHandle == h);
                    const double hs = act ? 9.0 : 8.0;
                    const QPointF hp = handles[static_cast<size_t>(h)];
                    p.setPen(QPen(QColor(15, 23, 42), 1.0));
                    p.setBrush(act ? QColor(251, 146, 60) : QColor(255, 255, 255));
                    if (h == HandleT || h == HandleR || h == HandleB || h == HandleL) {
                        const QPointF d[4] = {
                            QPointF(hp.x(), hp.y() - hs * 0.5),
                            QPointF(hp.x() + hs * 0.5, hp.y()),
                            QPointF(hp.x(), hp.y() + hs * 0.5),
                            QPointF(hp.x() - hs * 0.5, hp.y())
                        };
                        p.drawPolygon(d, 4);
                    } else {
                        p.drawRect(QRectF(hp.x() - hs * 0.5, hp.y() - hs * 0.5, hs, hs));
                    }
                }

                const QString hud = QStringLiteral("[%1] %2   •   %3,%4   %5×%6")
                                        .arg(typeBadgeForItem(it.type),
                                             it.name.isEmpty() ? it.id : it.name)
                                        .arg(static_cast<int>(std::lround(it.x)))
                                        .arg(static_cast<int>(std::lround(it.y)))
                                        .arg(static_cast<int>(std::lround(it.w)))
                                        .arg(static_cast<int>(std::lround(it.h)));
                const double pw = std::min(stage.width() - 12.0, static_cast<double>(fm.horizontalAdvance(hud) + 16));
                const double px = std::clamp(ir.left(), stage.left() + 4.0, std::max(stage.left() + 4.0, stage.right() - pw - 4.0));
                double py = (ir.top() >= stage.top() + 24.0) ? (ir.top() - 22.0) : (ir.bottom() + 4.0);
                py = std::clamp(py, stage.top() + 4.0, std::max(stage.top() + 4.0, stage.bottom() - 22.0));
                const QRectF pill(px, py, pw, 19.0);
                p.setPen(QPen(QColor(0, 162, 232, 210), 1.0));
                p.setBrush(QColor(15, 23, 42, 215));
                p.drawRoundedRect(pill, 3.5, 3.5);
                p.setPen(QColor(241, 245, 249));
                p.drawText(pill.adjusted(6.0, 0.0, -6.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft,
                           fm.elidedText(hud, Qt::ElideMiddle, std::max(8, static_cast<int>(pill.width()) - 12)));
            }
        }
    }
}

bool CgEditorDialog::eventFilter(QObject *watched, QEvent *event) {
    if (watched == ui->cgCanvasViewport && ui->cgCanvasViewport != nullptr) {
        if (event->type() == QEvent::Paint) {
            paintCanvas(ui->cgCanvasViewport);
            return true;
        }

        switch (event->type()) {
        case QEvent::Leave:
            if (m_dragMode == 0 && (m_hoverHandle != -1 || m_hoverItem != -1)) {
                m_hoverHandle = -1;
                m_hoverItem = -1;
                ui->cgCanvasViewport->update();
            }
            return false;

        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() != Qt::LeftButton)
                return false;
            ui->cgCanvasViewport->setFocus();
            if (m_previewAnimating) {
                rebuildPreviewEngine(true);
            }

            const QPointF pt = me->position();
            const QRectF stage = canvasStageRect();
            int sel = ui->listCgItems->currentRow();

            if (sel >= 0 && sel < static_cast<int>(m_working.items().size()) &&
                m_working.items()[static_cast<size_t>(sel)].visible) {
                const int hh = hitTestHandle(itemToWidgetRect(m_working.items()[static_cast<size_t>(sel)], stage), pt);
                if (hh >= 0) {
                    m_dragMode = hh + 2;
                    m_dragStartMouse = pt;
                    m_dragStartItem = m_working.items()[static_cast<size_t>(sel)];
                    m_dragStartAspect = std::max(0.05, static_cast<double>(m_dragStartItem.w) / std::max(1.0f, m_dragStartItem.h));
                    m_snapX = m_snapY = false;
                    ui->cgCanvasViewport->setCursor(cursorForHandle(hh));
                    ui->cgCanvasViewport->update();
                    return true;
                }
            }

            const int hit = hitTestItem(pt, stage);
            if (hit >= 0) {
                if (hit != sel) {
                    ui->listCgItems->setCurrentRow(hit);
                    populateInspectorForRow(hit);
                    sel = hit;
                }
                m_dragMode = 1;
                m_dragStartMouse = pt;
                m_dragStartItem = m_working.items()[static_cast<size_t>(sel)];
                m_snapX = m_snapY = false;
                ui->cgCanvasViewport->setCursor(Qt::SizeAllCursor);
                ui->cgCanvasViewport->update();
                return true;
            }
            return true;
        }

        case QEvent::MouseMove: {
            auto *me = static_cast<QMouseEvent *>(event);
            const QPointF pt = me->position();
            if (m_dragMode == 0) {
                updateCanvasCursor(pt);
                return true;
            }

            const int sel = ui->listCgItems->currentRow();
            if (sel < 0 || sel >= static_cast<int>(m_working.items().size())) {
                m_dragMode = 0;
                return true;
            }

            const int cw = m_working.refCanvasWidth();
            const int ch = m_working.refCanvasHeight();
            const QRectF stage = canvasStageRect();
            const double scaleX = static_cast<double>(cw) / std::max(1.0, stage.width());
            const double scaleY = static_cast<double>(ch) / std::max(1.0, stage.height());
            const float dx = static_cast<float>((pt.x() - m_dragStartMouse.x()) * scaleX);
            const float dy = static_cast<float>((pt.y() - m_dragStartMouse.y()) * scaleY);
            const bool allowSnap = !(me->modifiers() & Qt::AltModifier);
            const float tolX = static_cast<float>(6.0 * scaleX);
            const float tolY = static_cast<float>(6.0 * scaleY);

            m_snapX = m_snapY = false;
            auto &it = m_working.items()[static_cast<size_t>(sel)];

            if (m_dragMode == 1) {
                float nx = m_dragStartItem.x + dx;
                float ny = m_dragStartItem.y + dy;
                if (allowSnap) {
                    const std::array<std::pair<float, float>, 3> xt = {{
                        {0.0f, 0.0f},
                        {cw * 0.5f - it.w * 0.5f, cw * 0.5f},
                        {static_cast<float>(cw) - it.w, static_cast<float>(cw)}
                    }};
                    for (const auto &t : xt) {
                        if (std::abs(nx - t.first) <= tolX) {
                            nx = t.first;
                            m_snapX = true;
                            m_snapCanvasX = t.second;
                            break;
                        }
                    }
                    const std::array<std::pair<float, float>, 3> yt = {{
                        {0.0f, 0.0f},
                        {ch * 0.5f - it.h * 0.5f, ch * 0.5f},
                        {static_cast<float>(ch) - it.h, static_cast<float>(ch)}
                    }};
                    for (const auto &t : yt) {
                        if (std::abs(ny - t.first) <= tolY) {
                            ny = t.first;
                            m_snapY = true;
                            m_snapCanvasY = t.second;
                            break;
                        }
                    }
                }
                it.x = std::clamp(std::round(nx), -1920.0f, 3840.0f);
                it.y = std::clamp(std::round(ny), -1080.0f, 2160.0f);
            } else {
                const int h = m_dragMode - 2;
                const float sL = m_dragStartItem.x;
                const float sT = m_dragStartItem.y;
                const float sR = sL + m_dragStartItem.w;
                const float sB = sT + m_dragStartItem.h;
                float nL = sL, nR = sR, nT = sT, nB = sB;

                const bool mvL = (h == HandleTL || h == HandleL || h == HandleBL);
                const bool mvR = (h == HandleTR || h == HandleR || h == HandleBR);
                const bool mvT = (h == HandleTL || h == HandleT || h == HandleTR);
                const bool mvB = (h == HandleBL || h == HandleB || h == HandleBR);

                if (mvL) nL = std::min(sR - 16.0f, sL + dx);
                if (mvR) nR = std::max(sL + 16.0f, sR + dx);
                if (mvT) nT = std::min(sB - 16.0f, sT + dy);
                if (mvB) nB = std::max(sT + 16.0f, sB + dy);

                float fw = std::clamp(nR - nL, 16.0f, 3840.0f);
                float fh = std::clamp(nB - nT, 16.0f, 2160.0f);
                const bool lockAr = ((it.type == CgItemType::Image && it.aspectLock) ^
                                     static_cast<bool>(me->modifiers() & Qt::ShiftModifier));
                if (lockAr && !mvT && !mvB) {
                    fh = std::clamp(static_cast<float>(fw / m_dragStartAspect), 16.0f, 2160.0f);
                } else if (lockAr) {
                    fh = std::clamp(static_cast<float>(fw / m_dragStartAspect), 16.0f, 2160.0f);
                    nT = mvT ? (sB - fh) : sT;
                }
                it.x = std::round(mvL ? (sR - fw) : nL);
                it.y = std::round(nT);
                it.w = std::round(fw);
                it.h = std::round(fh);
            }

            m_updatingUi = true;
            ui->spinItemX->setValue(static_cast<int>(it.x));
            ui->spinItemY->setValue(static_cast<int>(it.y));
            ui->spinItemW->setValue(static_cast<int>(it.w));
            ui->spinItemH->setValue(static_cast<int>(it.h));
            m_updatingUi = false;

            if (m_previewRebuildTimer && !m_previewRebuildTimer->isActive()) {
                m_previewRebuildTimer->start();
            }
            ui->cgCanvasViewport->update();
            scheduleChannelLiveSync();
            return true;
        }

        case QEvent::MouseButtonRelease: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() == Qt::LeftButton && m_dragMode != 0) {
                m_dragMode = 0;
                m_snapX = m_snapY = false;
                if (m_previewRebuildTimer && m_previewRebuildTimer->isActive()) {
                    m_previewRebuildTimer->stop();
                    rebuildPreviewEngine(true);
                }
                updateCanvasCursor(me->position());
                ui->cgCanvasViewport->update();
                return true;
            }
            return false;
        }

        case QEvent::Wheel: {
            auto *we = static_cast<QWheelEvent *>(event);
            const int sel = ui->listCgItems->currentRow();
            if (sel < 0 || sel >= static_cast<int>(m_working.items().size()) || we->angleDelta().y() == 0)
                return false;

            auto &it = m_working.items()[static_cast<size_t>(sel)];
            const float step = (we->modifiers() & Qt::ShiftModifier) ? 0.02f : 0.05f;
            const float factor = (we->angleDelta().y() > 0) ? (1.0f + step) : (1.0f - step);
            const float cx = it.x + it.w * 0.5f;
            const float cy = it.y + it.h * 0.5f;
            it.w = std::clamp(std::round(it.w * factor), 16.0f, 3840.0f);
            it.h = std::clamp(std::round(it.h * factor), 16.0f, 2160.0f);
            it.x = std::round(cx - it.w * 0.5f);
            it.y = std::round(cy - it.h * 0.5f);

            populateInspectorForRow(sel);
            rebuildPreviewEngine(true);
            ui->cgCanvasViewport->update();
            scheduleChannelLiveSync();
            we->accept();
            return true;
        }

        case QEvent::KeyPress: {
            auto *ke = static_cast<QKeyEvent *>(event);
            const int sel = ui->listCgItems->currentRow();
            if (sel < 0 || sel >= static_cast<int>(m_working.items().size()))
                return false;
            const float step = (ke->modifiers() & Qt::ShiftModifier) ? 10.0f : 1.0f;
            auto &it = m_working.items()[static_cast<size_t>(sel)];
            switch (ke->key()) {
            case Qt::Key_Left:  it.x -= step; break;
            case Qt::Key_Right: it.x += step; break;
            case Qt::Key_Up:    it.y -= step; break;
            case Qt::Key_Down:  it.y += step; break;
            case Qt::Key_Delete:
            case Qt::Key_Backspace:
                onRemoveItem();
                return true;
            default:
                return false;
            }
            populateInspectorForRow(sel);
            rebuildPreviewEngine(true);
            ui->cgCanvasViewport->update();
            scheduleChannelLiveSync();
            return true;
        }

        default:
            break;
        }
    }

    return QDialog::eventFilter(watched, event);
}
