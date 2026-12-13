#include "ChannelSettingsDialog.h"
#include "AddInputDialog.h"
#include "AudioSettingsDialog.h"
#include "BroadcastEngine.h"
#include "CgEditorDialog.h"
#include "LColor.h"
#include "LFrame.h"
#include "ui_ChannelSettingsDialog.h"

#include <QColorDialog>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QShowEvent>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QWheelEvent>
#include <QWidgetAction>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

ChannelSettingsDialog::ChannelSettingsDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent)
    : QDialog(parent),
      ui(new Ui::ChannelSettingsDialog),
      m_engine(engine),
      m_strip(strip),
      m_sceneFrameReader(std::make_unique<LFrame>()),
      m_sceneFrameTimer(new QTimer(this)) {
    ui->setupUi(this);
    const bool allowFullscreen = (m_strip && m_strip->isScene());
    if (allowFullscreen) {
        setWindowFlags(Qt::Window |
                       Qt::WindowTitleHint |
                       Qt::WindowSystemMenuHint |
                       Qt::WindowMinimizeButtonHint |
                       Qt::WindowMaximizeButtonHint |
                       Qt::WindowFullscreenButtonHint |
                       Qt::WindowCloseButtonHint);
        setSizeGripEnabled(true);
        setMinimumSize(minimumSizeHint());
    } else {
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
    }

    if (m_strip) {
        setWindowTitle(tr("Input Settings - %1").arg(m_strip->name()));
    }

    m_sceneFrameTimer->setInterval(30);
    connect(m_sceneFrameTimer, &QTimer::timeout, this, &ChannelSettingsDialog::pollSceneCanvasFrame);

    if (ui->sceneCanvasViewport) {
        ui->sceneCanvasViewport->setAttribute(Qt::WA_OpaquePaintEvent, true);
        ui->sceneCanvasViewport->setAutoFillBackground(false);
        ui->sceneCanvasViewport->setMouseTracking(true);
        ui->sceneCanvasViewport->setFocusPolicy(Qt::StrongFocus);
        ui->sceneCanvasViewport->installEventFilter(this);
    }

    if (ui->ovPreviewCanvas) {
        ui->ovPreviewCanvas->setAttribute(Qt::WA_OpaquePaintEvent, true);
        ui->ovPreviewCanvas->setAutoFillBackground(false);
        ui->ovPreviewCanvas->setMouseTracking(true);
        ui->ovPreviewCanvas->installEventFilter(this);
    }

    connect(ui->listSections, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < ui->stackedSections->count()) {
            ui->stackedSections->setCurrentIndex(row);
            if ((row == SectionSceneLayers || row == SectionPosition) && isVisible()) {
                initSceneCanvasPreview();
            } else {
                detachSceneCanvasPreview();
            }
            requestSceneCanvasRepaint();
            if (ui->ovPreviewCanvas) {
                ui->ovPreviewCanvas->update();
            }
        }
    });

    connect(ui->btnCloseDialog, &QPushButton::clicked, this, &QDialog::accept);

    // General page
    connect(ui->btnApplyName, &QPushButton::clicked, this, &ChannelSettingsDialog::onApplyName);
    connect(ui->editChannelName, &QLineEdit::returnPressed, this, &ChannelSettingsDialog::onApplyName);
    connect(ui->btnChangeSource, &QPushButton::clicked, this, &ChannelSettingsDialog::onChangeSourceClicked);
    connect(ui->btnOpenAudioSettings, &QPushButton::clicked, this, &ChannelSettingsDialog::onOpenAudioSettingsClicked);

    connect(ui->comboVtpTier, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_loadingUi && m_strip)
            m_strip->setVtpStreamTier(idx == 1 ? QStringLiteral("proxy") : QStringLiteral("full"));
    });
    connect(ui->btnPickMatteColor, &QPushButton::clicked, this, [this]() {
        if (!m_strip)
            return;
        const QColor cur(m_strip->spec().solidColorHex);
        const QColor c = QColorDialog::getColor(cur.isValid() ? cur : QColor(Qt::black), this, tr("Select Matte Color"));
        if (c.isValid()) {
            m_strip->setSolidColor(c.name(QColor::HexRgb));
            updateMatteColorButton();
            ui->lblSourceSummary->setText(m_strip->sourceSummaryText());
            emit channelModified();
        }
    });
    connect(ui->chkAutoPlayOnPgm, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loadingUi && m_strip)
            m_strip->setAutoPlayOnProgram(on);
    });
    connect(ui->chkAutoRestartOnPgm, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loadingUi && m_strip)
            m_strip->setAutoRestartOnProgram(on);
    });
    connect(ui->chkAutoPauseOffPgm, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loadingUi && m_strip)
            m_strip->setAutoPauseOffProgram(on);
    });
    connect(ui->chkMirrorHoriz, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loadingUi && m_strip) {
            m_strip->setMirrored(on);
            emit channelModified();
        }
    });
    connect(ui->chkDeinterlace, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loadingUi && m_strip) {
            m_strip->setDeinterlace(on);
            emit channelModified();
        }
    });

    // GFX Editor page
    connect(ui->btnLoadGfxFile, &QPushButton::clicked, this, &ChannelSettingsDialog::onLoadGfxFileClicked);
    connect(ui->btnEditGfxInDesigner, &QPushButton::clicked, this, &ChannelSettingsDialog::onEditGfxInDesignerClicked);
    connect(ui->btnGfxPlayIn, &QPushButton::clicked, this, [this]() {
        if (m_strip)
            m_strip->playGfxIn();
    });
    connect(ui->btnGfxPlayOut, &QPushButton::clicked, this, [this]() {
        if (m_strip)
            m_strip->playGfxOut();
    });
    connect(ui->listGfxItems, &QListWidget::currentRowChanged, this, &ChannelSettingsDialog::onGfxItemSelected);
    connect(ui->btnBrowseGfxItemImage, &QPushButton::clicked, this, &ChannelSettingsDialog::onBrowseGfxItemImage);
    connect(ui->btnUpdateGfxText, &QPushButton::clicked, this, &ChannelSettingsDialog::onUpdateGfxTextClicked);
    connect(ui->btnUpdateGfxImage, &QPushButton::clicked, this, &ChannelSettingsDialog::onUpdateGfxImageClicked);

    // Scene layers
    connect(ui->btnAddSubLayer, &QPushButton::clicked, this, &ChannelSettingsDialog::onAddSubLayer);
    connect(ui->btnAddImageLayer, &QPushButton::clicked, this, &ChannelSettingsDialog::onAddImageSubLayer);
    connect(ui->comboLayerSource, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ChannelSettingsDialog::onLayerSourceComboChanged);
    connect(ui->btnAssignLayerImage, &QPushButton::clicked, this, &ChannelSettingsDialog::onAssignLayerImageClicked);
    connect(ui->btnLayerMoveUp, &QPushButton::clicked, this, &ChannelSettingsDialog::onMoveSubLayerUp);
    connect(ui->btnLayerMoveDown, &QPushButton::clicked, this, &ChannelSettingsDialog::onMoveSubLayerDown);
    connect(ui->btnRemoveSubLayer, &QPushButton::clicked, this, &ChannelSettingsDialog::onRemoveSubLayer);
    connect(ui->btnClearSubLayers, &QPushButton::clicked, this, &ChannelSettingsDialog::onClearSubLayers);
    connect(ui->listSubLayers, &QListWidget::currentRowChanged, this, &ChannelSettingsDialog::onSubLayerSelectionChanged);

    bindSliderSpinPair(ui->sliderLayerX, ui->spinLayerX, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderLayerY, ui->spinLayerY, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderLayerW, ui->spinLayerW, [this]() {
        if (!m_updatingLayerControls && !m_loadingUi && ui->chkLayerLockAspect->isChecked() && m_selectedLayerAspect > 0.05) {
            m_updatingLayerControls = true;
            const int newH = std::clamp(static_cast<int>(std::round(ui->spinLayerW->value() / m_selectedLayerAspect)), 32, 2160);
            setSliderSpinValue(ui->sliderLayerH, ui->spinLayerH, newH);
            m_updatingLayerControls = false;
        }
        onSubLayerEdited();
    });
    bindSliderSpinPair(ui->sliderLayerH, ui->spinLayerH, [this]() {
        if (!m_updatingLayerControls && !m_loadingUi && ui->chkLayerLockAspect->isChecked() && m_selectedLayerAspect > 0.05) {
            m_updatingLayerControls = true;
            const int newW = std::clamp(static_cast<int>(std::round(ui->spinLayerH->value() * m_selectedLayerAspect)), 32, 3840);
            setSliderSpinValue(ui->sliderLayerW, ui->spinLayerW, newW);
            m_updatingLayerControls = false;
        }
        onSubLayerEdited();
    });
    connect(ui->chkLayerLockAspect, &QCheckBox::toggled, this, [this](bool checked) {
        if (!checked)
            return;
        const int row = ui->listSubLayers->currentRow();
        if (row >= 0 && row < static_cast<int>(m_workingLayers.size())) {
            m_selectedLayerAspect = std::max(0.05, resolveNativeLayerAspect(m_workingLayers[static_cast<size_t>(row)]));
            if (!m_loadingUi && !m_updatingLayerControls) {
                m_updatingLayerControls = true;
                const int newH = std::clamp(static_cast<int>(std::round(ui->spinLayerW->value() / m_selectedLayerAspect)), 32, 2160);
                setSliderSpinValue(ui->sliderLayerH, ui->spinLayerH, newH);
                m_updatingLayerControls = false;
                onSubLayerEdited();
            }
        } else if (ui->spinLayerH->value() > 0) {
            m_selectedLayerAspect = static_cast<double>(ui->spinLayerW->value()) /
                                    static_cast<double>(ui->spinLayerH->value());
        }
    });

    bindSliderSpinPair(ui->sliderCropL, ui->spinCropL, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderCropR, ui->spinCropR, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderCropT, ui->spinCropT, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderCropB, ui->spinCropB, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderLayerAlpha, ui->spinLayerAlpha, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderLayerBorder, ui->spinLayerBorder, [this]() { onSubLayerEdited(); });
    bindSliderSpinPair(ui->sliderLayerRadius, ui->spinLayerRadius, [this]() { onSubLayerEdited(); });

    connect(ui->btnLayerBorderColor, &QPushButton::clicked, this, [this]() {
        const int row = ui->listSubLayers->currentRow();
        if (row < 0 || row >= static_cast<int>(m_workingLayers.size()))
            return;
        auto &sl = m_workingLayers[static_cast<size_t>(row)];
        const QColor c = QColorDialog::getColor(QColor(sl.borderColor), this, tr("Layer Border Color"));
        if (c.isValid()) {
            sl.borderColor = c.name(QColor::HexRgb);
            updateBorderColorButtons();
            applyWorkingLayers(0);
        }
    });
    connect(ui->btnPresetFull, &QPushButton::clicked, this, [this]() { applyQuickRect(0.0f, 0.0f, 1.0f, 1.0f); });
    connect(ui->btnPresetCenter, &QPushButton::clicked, this, [this]() {
        const int row = ui->listSubLayers->currentRow();
        if (row < 0 || row >= static_cast<int>(m_workingLayers.size()) || !m_engine)
            return;
        const int mw = std::max(320, m_engine->videoFormat().width);
        const int mh = std::max(180, m_engine->videoFormat().height);
        auto &sl = m_workingLayers[static_cast<size_t>(row)];
        sl.posX = std::round((mw - sl.width) * 0.5f);
        sl.posY = std::round((mh - sl.height) * 0.5f);
        syncControlsAndListForLayer(row);
        applyWorkingLayers(0);
    });
    connect(ui->btnPresetPipBR, &QPushButton::clicked, this, [this]() { applyQuickRect(0.64f, 0.62f, 0.33f, 0.33f); });
    connect(ui->btnPresetPipBL, &QPushButton::clicked, this, [this]() { applyQuickRect(0.03f, 0.62f, 0.33f, 0.33f); });
    connect(ui->btnPresetPipTR, &QPushButton::clicked, this, [this]() { applyQuickRect(0.64f, 0.05f, 0.33f, 0.33f); });
    connect(ui->btnPresetPipTL, &QPushButton::clicked, this, [this]() { applyQuickRect(0.03f, 0.05f, 0.33f, 0.33f); });
    connect(ui->btnPresetSplitLeft, &QPushButton::clicked, this, [this]() { applyQuickRect(0.02f, 0.15f, 0.47f, 0.70f); });
    connect(ui->btnPresetSplitRight, &QPushButton::clicked, this, [this]() { applyQuickRect(0.51f, 0.15f, 0.47f, 0.70f); });

    // Color & LUT
    connect(ui->chkColorEnabled, &QCheckBox::toggled, this, &ChannelSettingsDialog::onApplyColorSliders);
    auto applyColorWithoutAutoEnable = [this]() {
        if (m_loadingUi)
            return;
        onApplyColorSliders();
    };
    bindSliderSpinPair(ui->sliderBrightness, ui->spinBrightness, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderContrast, ui->spinContrast, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderSaturation, ui->spinSaturation, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderExposure, ui->spinExposure, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderTemp, ui->spinTemp, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderTint, ui->spinTint, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderHue, ui->spinHue, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderRed, ui->spinRed, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderGreen, ui->spinGreen, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderBlue, ui->spinBlue, applyColorWithoutAutoEnable);
    bindSliderSpinPair(ui->sliderLutMix, ui->spinLutMix, applyColorWithoutAutoEnable);

    connect(ui->comboColorPreset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_loadingUi || !m_strip)
            return;
        const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
        LColor *c = m_strip->ensureColorProcessor();
        if (!c)
            return;
        const bool keepChroma = c->isChromaKeyEnabled();
        LChromaKeyProps ckProps;
        c->getProps(ckProps);
        const bool keepLuma = c->isLumaKeyEnabled();
        LLumaKeyProps lkProps;
        c->getProps(lkProps);

        c->applyPreset(static_cast<LColor::Preset>(idx));

        c->setProps("chroma_key", keepChroma);
        c->updateProps(ckProps);
        c->setProps("luma_key", keepLuma);
        c->updateProps(lkProps);

        syncColorPipelineAndNotify(prevActive);
        loadFromStrip();
    });
    connect(ui->btnResetColor, &QPushButton::clicked, this, &ChannelSettingsDialog::onResetColor);
    connect(ui->btnBrowseLut, &QPushButton::clicked, this, &ChannelSettingsDialog::onLoadLut);
    connect(ui->btnClearLut, &QPushButton::clicked, this, &ChannelSettingsDialog::onClearLut);
    connect(ui->btnMatchOnce, &QPushButton::clicked, this, &ChannelSettingsDialog::onMatchColorOnce);
    connect(ui->chkContinuousMatch, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loadingUi || !m_strip || !m_engine)
            return;
        const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
        LColor *c = m_strip->ensureColorProcessor();
        if (!c)
            return;
        if (on)
            m_strip->setColorGradingEnabled(true);
        const QString refId = ui->comboMatchRefChannel->currentData().toString();
        ChannelStrip *ref = m_engine->findChannel(refId);
        m_strip->setColorMatchRefChannelId(on && ref ? ref->id() : QString());
        c->setReferenceSource(on && ref ? ref->outputObject() : nullptr, on);
        syncColorPipelineAndNotify(prevActive);
        loadFromStrip();
    });

    // Chroma & luma key
    connect(ui->groupChromaKey, &QGroupBox::toggled, this, &ChannelSettingsDialog::onApplyChromaKey);
    connect(ui->btnPickKeyColor, &QPushButton::clicked, this, [this]() {
        const QColor c = QColorDialog::getColor(m_chromaColor.toRgb(), this, tr("Select Key Color"));
        if (c.isValid()) {
            m_chromaColor = c.toRgb();
            updateKeyColorButton();
            onApplyChromaKey();
        }
    });
    connect(ui->btnGreenPreset, &QPushButton::clicked, this, [this]() {
        m_chromaColor = QColor(0, 255, 0);
        updateKeyColorButton();
        onApplyChromaKey();
    });
    connect(ui->btnBluePreset, &QPushButton::clicked, this, [this]() {
        m_chromaColor = QColor(0, 70, 255);
        updateKeyColorButton();
        onApplyChromaKey();
    });
    bindSliderSpinPair(ui->sliderChromaSimilarity, ui->spinChromaSimilarity, [this]() { onApplyChromaKey(); });
    bindSliderSpinPair(ui->sliderChromaSmoothness, ui->spinChromaSmoothness, [this]() { onApplyChromaKey(); });
    bindSliderSpinPair(ui->sliderChromaSpill, ui->spinChromaSpill, [this]() { onApplyChromaKey(); });

    connect(ui->groupLumaKey, &QGroupBox::toggled, this, &ChannelSettingsDialog::onApplyLumaKey);
    bindSliderSpinPair(ui->sliderLumaMin, ui->spinLumaMin, [this]() { onApplyLumaKey(); });
    bindSliderSpinPair(ui->sliderLumaMax, ui->spinLumaMax, [this]() { onApplyLumaKey(); });
    bindSliderSpinPair(ui->sliderLumaSoftness, ui->spinLumaSoftness, [this]() { onApplyLumaKey(); });
    connect(ui->chkLumaInvert, &QCheckBox::toggled, this, &ChannelSettingsDialog::onApplyLumaKey);

    // Video List / Live Playlist Editor page
    connect(ui->btnPlAdd, &QPushButton::clicked, this, [this]() {
        if (!m_strip || !m_strip->isPlaylist())
            return;
        const QStringList paths = QFileDialog::getOpenFileNames(
            this, tr("Add Videos to List"), QString(),
            tr("Video Files (*.mp4 *.mov *.mkv *.mxf *.webm *.avi *.ts *.mpg);;All Files (*.*)"),
            nullptr,
            QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
        if (!paths.isEmpty()) {
            m_strip->addPlaylistFiles(paths);
            ui->lblSourceSummary->setText(m_strip->sourceSummaryText());
            refreshPlaylistEditor();
            emit channelModified();
        }
    });
    connect(ui->btnPlPlaySelected, &QPushButton::clicked, this, [this]() {
        if (!m_strip || !m_strip->isPlaylist())
            return;
        const int row = ui->listEditPlaylist->currentRow();
        if (row >= 0) {
            m_strip->jumpToPlaylistItem(row);
            refreshPlaylistEditor();
        }
    });
    connect(ui->listEditPlaylist, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        if (!m_strip || !m_strip->isPlaylist())
            return;
        const int row = ui->listEditPlaylist->currentRow();
        if (row >= 0) {
            m_strip->jumpToPlaylistItem(row);
            refreshPlaylistEditor();
        }
    });
    connect(ui->btnPlPrev, &QPushButton::clicked, this, [this]() {
        if (m_strip && m_strip->isPlaylist()) {
            m_strip->prevPlaylistItem();
            refreshPlaylistEditor();
        }
    });
    connect(ui->btnPlNext, &QPushButton::clicked, this, [this]() {
        if (m_strip && m_strip->isPlaylist()) {
            m_strip->nextPlaylistItem();
            refreshPlaylistEditor();
        }
    });
    connect(ui->btnPlMoveUp, &QPushButton::clicked, this, [this]() {
        if (!m_strip || !m_strip->isPlaylist())
            return;
        const int row = ui->listEditPlaylist->currentRow();
        if (row > 0) {
            m_strip->movePlaylistItem(row, -1);
            refreshPlaylistEditor();
            ui->listEditPlaylist->setCurrentRow(row - 1);
            emit channelModified();
        }
    });
    connect(ui->btnPlMoveDown, &QPushButton::clicked, this, [this]() {
        if (!m_strip || !m_strip->isPlaylist())
            return;
        const int row = ui->listEditPlaylist->currentRow();
        if (row >= 0 && row + 1 < ui->listEditPlaylist->count()) {
            m_strip->movePlaylistItem(row, +1);
            refreshPlaylistEditor();
            ui->listEditPlaylist->setCurrentRow(row + 1);
            emit channelModified();
        }
    });
    connect(ui->btnPlRemove, &QPushButton::clicked, this, [this]() {
        if (!m_strip || !m_strip->isPlaylist())
            return;
        const int row = ui->listEditPlaylist->currentRow();
        if (row >= 0 && row < ui->listEditPlaylist->count()) {
            m_strip->removePlaylistItem(row);
            ui->lblSourceSummary->setText(m_strip->sourceSummaryText());
            refreshPlaylistEditor();
            if (ui->listEditPlaylist->count() > 0) {
                ui->listEditPlaylist->setCurrentRow(std::min(row, ui->listEditPlaylist->count() - 1));
            }
            emit channelModified();
        }
    });
    connect(ui->chkPlLoop, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loadingUi && m_strip && m_strip->isPlaylist()) {
            m_strip->setMediaLoop(on);
            emit channelModified();
        }
    });

    // Position / PiP
    connect(ui->btnOvPresetFull, &QPushButton::clicked, this, [this]() { applyOverlayPreset(0.0f, 0.0f, 1.0f, 1.0f); });
    connect(ui->btnOvPresetPipBR, &QPushButton::clicked, this, [this]() { applyOverlayPreset(0.64f, 0.62f, 0.32f, 0.32f); });
    connect(ui->btnOvPresetPipBL, &QPushButton::clicked, this, [this]() { applyOverlayPreset(0.04f, 0.62f, 0.32f, 0.32f); });
    connect(ui->btnOvPresetPipTR, &QPushButton::clicked, this, [this]() { applyOverlayPreset(0.64f, 0.06f, 0.32f, 0.32f); });
    connect(ui->btnOvPresetPipTL, &QPushButton::clicked, this, [this]() { applyOverlayPreset(0.04f, 0.06f, 0.32f, 0.32f); });
    connect(ui->btnOvPresetSplitL, &QPushButton::clicked, this, [this]() { applyOverlayPreset(0.0f, 0.25f, 0.50f, 0.50f); });
    connect(ui->btnOvPresetSplitR, &QPushButton::clicked, this, [this]() { applyOverlayPreset(0.50f, 0.25f, 0.50f, 0.50f); });
    auto connOvSpin = [this](QSpinBox *sp) {
        connect(sp, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { onOverlayTransformEdited(); });
    };
    connOvSpin(ui->spinOvPosX);
    connOvSpin(ui->spinOvPosY);
    connOvSpin(ui->spinOvWidth);
    connOvSpin(ui->spinOvHeight);
    connOvSpin(ui->spinOvCropL);
    connOvSpin(ui->spinOvCropT);
    connOvSpin(ui->spinOvCropR);
    connOvSpin(ui->spinOvCropB);
    connOvSpin(ui->spinOvRadius);
    connOvSpin(ui->spinOvBorderWidth);
    connect(ui->btnOvBorderColor, &QPushButton::clicked, this, &ChannelSettingsDialog::onPickOverlayBorderColor);

    updateSectionVisibility();
    loadFromStrip();
    ui->listSections->setCurrentRow(SectionGeneral);
}

ChannelSettingsDialog::~ChannelSettingsDialog() {
    detachSceneCanvasPreview();
    delete ui;
}

void ChannelSettingsDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    const int row = ui->listSections->currentRow();
    if (row == SectionSceneLayers || row == SectionPosition) {
        initSceneCanvasPreview();
    }
    requestSceneCanvasRepaint();
    if (ui->ovPreviewCanvas) {
        ui->ovPreviewCanvas->update();
    }
}

void ChannelSettingsDialog::changeEvent(QEvent *event) {
    QDialog::changeEvent(event);
    if (m_strip && m_strip->isScene())
        return;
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

void ChannelSettingsDialog::bindSliderSpinPair(QSlider *slider, QSpinBox *spin, const std::function<void()> &onChange) {
    connect(slider, &QSlider::valueChanged, this, [this, spin, onChange](int val) {
        if (spin->value() != val) {
            spin->blockSignals(true);
            spin->setValue(val);
            spin->blockSignals(false);
        }
        if (!m_loadingUi && onChange)
            onChange();
    });
    connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, slider, onChange](int val) {
        if (slider->value() != val) {
            slider->blockSignals(true);
            slider->setValue(val);
            slider->blockSignals(false);
        }
        if (!m_loadingUi && onChange)
            onChange();
    });
}

void ChannelSettingsDialog::setSliderSpinValue(QSlider *slider, QSpinBox *spin, int value) {
    slider->blockSignals(true);
    spin->blockSignals(true);
    slider->setValue(value);
    spin->setValue(value);
    slider->blockSignals(false);
    spin->blockSignals(false);
}

void ChannelSettingsDialog::syncColorPipelineAndNotify(bool prevActive) {
    if (!m_strip)
        return;
    m_strip->syncColorMasterEnable();
    const bool nowActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    if (prevActive != nowActive && m_strip->isImage() && m_engine) {
        m_engine->notifyChannelOutputChanged(m_strip);
    }
    emit channelModified();
}

void ChannelSettingsDialog::openSection(int sectionIndex) {
    if (sectionIndex >= 0 && sectionIndex < ui->listSections->count()) {
        if (QListWidgetItem *it = ui->listSections->item(sectionIndex)) {
            if (!it->isHidden()) {
                ui->listSections->setCurrentRow(sectionIndex);
                return;
            }
        }
    }
    ui->listSections->setCurrentRow(SectionGeneral);
}

void ChannelSettingsDialog::updateSectionVisibility() {
    if (!m_strip)
        return;

    const bool isGfx = m_strip->isGfx();
    const bool isScene = m_strip->isScene();
    const bool isAudioOnly = (m_strip->type() == InputType::AudioInput);
    const bool hasColorKey = m_strip->supportsColorAndKey();
    const bool isVtp = (m_strip->type() == InputType::NetworkCapture && m_strip->spec().networkSubMode == 0);
    const bool isMatte = m_strip->isColorMatte();
    const bool hasTransFlags = m_strip->isMediaControllable() || isGfx || m_strip->isCg();

    if (auto *itGfx = ui->listSections->item(SectionGfxEditor))
        itGfx->setHidden(!isGfx);
    if (auto *itScene = ui->listSections->item(SectionSceneLayers))
        itScene->setHidden(!isScene);
    if (auto *itCol = ui->listSections->item(SectionColor))
        itCol->setHidden(!hasColorKey);
    if (auto *itKey = ui->listSections->item(SectionKeying))
        itKey->setHidden(!hasColorKey);
    if (auto *itPl = ui->listSections->item(SectionPlaylistEditor))
        itPl->setHidden(!m_strip->isPlaylist());
    if (auto *itPos = ui->listSections->item(SectionPosition))
        itPos->setHidden(!m_strip->supportsOverlayTransform());

    ui->groupVtpTier->setVisible(isVtp);
    ui->groupMatteColor->setVisible(isMatte);
    ui->groupTransitionFlags->setVisible(hasTransFlags);
    const bool showMirror = m_strip->supportsMirror();
    const bool showDeint = m_strip->supportsDeinterlace();
    ui->chkMirrorHoriz->setVisible(showMirror);
    ui->chkDeinterlace->setVisible(showDeint);
    ui->groupGeneralVideo->setVisible((showMirror || showDeint) && !isAudioOnly && m_strip->type() != InputType::MatteBars);
    ui->groupGeneralAudio->setVisible(m_strip->hasAudio());
}

void ChannelSettingsDialog::loadFromStrip() {
    if (!m_strip)
        return;

    m_loadingUi = true;

    ui->editChannelName->setText(m_strip->name());
    ui->lblSourceSummary->setText(m_strip->sourceSummaryText());

    ui->comboVtpTier->setCurrentIndex(m_strip->spec().vtpTier == QLatin1String("proxy") ? 1 : 0);
    ui->chkAutoPlayOnPgm->setChecked(m_strip->autoPlayOnProgram());
    ui->chkAutoRestartOnPgm->setChecked(m_strip->autoRestartOnProgram());
    ui->chkAutoPauseOffPgm->setChecked(m_strip->autoPauseOffProgram());
    ui->chkMirrorHoriz->setChecked(m_strip->isMirrored());
    ui->chkDeinterlace->setChecked(m_strip->isDeinterlaced());

    updateMatteColorButton();

    if (LColor *col = m_strip->colorProcessor()) {
        ui->chkColorEnabled->setChecked(m_strip->isColorGradingEnabled());
        setSliderSpinValue(ui->sliderBrightness, ui->spinBrightness, static_cast<int>(std::round(col->getBrightness() * 100.0f)));
        setSliderSpinValue(ui->sliderContrast, ui->spinContrast, static_cast<int>(std::round(col->getContrast() * 100.0f)));
        setSliderSpinValue(ui->sliderSaturation, ui->spinSaturation, static_cast<int>(std::round(col->getSaturation() * 100.0f)));
        setSliderSpinValue(ui->sliderExposure, ui->spinExposure, static_cast<int>(std::round(col->getExposure() * 100.0f)));
        setSliderSpinValue(ui->sliderTemp, ui->spinTemp, static_cast<int>(std::round(col->getTemperature() * 100.0f)));
        setSliderSpinValue(ui->sliderTint, ui->spinTint, static_cast<int>(std::round(col->getTint() * 100.0f)));
        setSliderSpinValue(ui->sliderHue, ui->spinHue, static_cast<int>(std::round(col->getHue())));
        setSliderSpinValue(ui->sliderRed, ui->spinRed, static_cast<int>(std::round(col->getRed() * 100.0f)));
        setSliderSpinValue(ui->sliderGreen, ui->spinGreen, static_cast<int>(std::round(col->getGreen() * 100.0f)));
        setSliderSpinValue(ui->sliderBlue, ui->spinBlue, static_cast<int>(std::round(col->getBlue() * 100.0f)));
        setSliderSpinValue(ui->sliderLutMix, ui->spinLutMix, static_cast<int>(std::round(col->getLUTMix() * 100.0f)));
        ui->editLutPath->setText(QString::fromStdString(col->getProps("lut_path")));

        ui->groupChromaKey->setChecked(col->isChromaKeyEnabled());
        float cr = 0.0f, cg = 1.0f, cb = 0.0f;
        col->getChromaKeyColor(cr, cg, cb);
        m_chromaColor = QColor(std::clamp(static_cast<int>(std::lround(cr * 255.0f)), 0, 255),
                               std::clamp(static_cast<int>(std::lround(cg * 255.0f)), 0, 255),
                               std::clamp(static_cast<int>(std::lround(cb * 255.0f)), 0, 255));
        updateKeyColorButton();
        setSliderSpinValue(ui->sliderChromaSimilarity, ui->spinChromaSimilarity, static_cast<int>(std::round(col->getChromaKeySimilarity() * 100.0f)));
        setSliderSpinValue(ui->sliderChromaSmoothness, ui->spinChromaSmoothness, static_cast<int>(std::round(col->getChromaKeySmoothness() * 100.0f)));
        setSliderSpinValue(ui->sliderChromaSpill, ui->spinChromaSpill, static_cast<int>(std::round(col->getChromaKeySpill() * 100.0f)));

        ui->groupLumaKey->setChecked(col->isLumaKeyEnabled());
        float lmin = 0.0f, lmax = 0.1f;
        col->getLumaKeyRange(lmin, lmax);
        setSliderSpinValue(ui->sliderLumaMin, ui->spinLumaMin, static_cast<int>(std::round(lmin * 100.0f)));
        setSliderSpinValue(ui->sliderLumaMax, ui->spinLumaMax, static_cast<int>(std::round(lmax * 100.0f)));
        setSliderSpinValue(ui->sliderLumaSoftness, ui->spinLumaSoftness, static_cast<int>(std::round(col->getLumaKeySoftness() * 100.0f)));
        ui->chkLumaInvert->setChecked(col->isLumaKeyInvert());
    } else {
        // Defaults when color processor is not created yet
        ui->chkColorEnabled->setChecked(false);
        setSliderSpinValue(ui->sliderBrightness, ui->spinBrightness, 0);
        setSliderSpinValue(ui->sliderContrast, ui->spinContrast, 100);
        setSliderSpinValue(ui->sliderSaturation, ui->spinSaturation, 100);
        setSliderSpinValue(ui->sliderExposure, ui->spinExposure, 0);
        setSliderSpinValue(ui->sliderTemp, ui->spinTemp, 0);
        setSliderSpinValue(ui->sliderTint, ui->spinTint, 0);
        setSliderSpinValue(ui->sliderHue, ui->spinHue, 0);
        setSliderSpinValue(ui->sliderRed, ui->spinRed, 100);
        setSliderSpinValue(ui->sliderGreen, ui->spinGreen, 100);
        setSliderSpinValue(ui->sliderBlue, ui->spinBlue, 100);
        setSliderSpinValue(ui->sliderLutMix, ui->spinLutMix, 100);
        ui->editLutPath->clear();

        ui->groupChromaKey->setChecked(false);
        m_chromaColor = QColor(0, 255, 0);
        updateKeyColorButton();
        setSliderSpinValue(ui->sliderChromaSimilarity, ui->spinChromaSimilarity, 35);
        setSliderSpinValue(ui->sliderChromaSmoothness, ui->spinChromaSmoothness, 10);
        setSliderSpinValue(ui->sliderChromaSpill, ui->spinChromaSpill, 25);

        ui->groupLumaKey->setChecked(false);
        setSliderSpinValue(ui->sliderLumaMin, ui->spinLumaMin, 0);
        setSliderSpinValue(ui->sliderLumaMax, ui->spinLumaMax, 10);
        setSliderSpinValue(ui->sliderLumaSoftness, ui->spinLumaSoftness, 5);
        ui->chkLumaInvert->setChecked(false);
    }

    ui->comboMatchRefChannel->clear();
    if (m_engine) {
        for (const auto &ch : m_engine->channels()) {
            if (ch.get() != m_strip && ch->type() != InputType::AudioInput) {
                ui->comboMatchRefChannel->addItem(ch->name(), ch->id());
            }
        }
    }
    const QString refMatchId = m_strip->colorMatchRefChannelId();
    if (!refMatchId.isEmpty()) {
        const int rIdx = ui->comboMatchRefChannel->findData(refMatchId);
        if (rIdx >= 0) {
            ui->comboMatchRefChannel->setCurrentIndex(rIdx);
        }
    }
    ui->chkContinuousMatch->setChecked(!refMatchId.isEmpty());

    m_workingLayers = m_strip->subLayers();
    refreshSubLayerList();
    updateBorderColorButtons();
    refreshGfxPanel();
    refreshPlaylistEditor();

    if (m_strip->supportsOverlayTransform()) {
        const videoProps mvp = m_engine ? getVideoProps(m_engine->videoFormat().setVideoFormat) : videoProps{1920, 1080};
        const int mw = mvp.width > 0 ? mvp.width : 1920;
        const int mh = mvp.height > 0 ? mvp.height : 1080;
        const OverlayTransform &ot = m_strip->overlayTransform();
        ui->spinOvPosX->setValue(std::clamp(static_cast<int>(std::round(ot.posX * mw)), 0, mw));
        ui->spinOvPosY->setValue(std::clamp(static_cast<int>(std::round(ot.posY * mh)), 0, mh));
        ui->spinOvWidth->setValue(std::clamp(static_cast<int>(std::round(ot.width * mw)), 16, mw));
        ui->spinOvHeight->setValue(std::clamp(static_cast<int>(std::round(ot.height * mh)), 16, mh));
        ui->spinOvCropL->setValue(std::clamp(static_cast<int>(std::round(ot.cropLeft * 100.0f)), 0, 90));
        ui->spinOvCropT->setValue(std::clamp(static_cast<int>(std::round(ot.cropTop * 100.0f)), 0, 90));
        ui->spinOvCropR->setValue(std::clamp(static_cast<int>(std::round(ot.cropRight * 100.0f)), 0, 90));
        ui->spinOvCropB->setValue(std::clamp(static_cast<int>(std::round(ot.cropBottom * 100.0f)), 0, 90));
        ui->spinOvRadius->setValue(std::clamp(ot.borderRadius, 0, 50));
        ui->spinOvBorderWidth->setValue(std::clamp(ot.borderSize, 0, 30));
        m_overlayBorderColor = ot.borderColor;
        const QColor bc(m_overlayBorderColor);
        const QColor fg = (bc.lightness() > 140) ? Qt::black : Qt::white;
        ui->btnOvBorderColor->setText(m_overlayBorderColor.toUpper());
        ui->btnOvBorderColor->setStyleSheet(QString("background-color: %1; color: %2; font-weight: bold;").arg(m_overlayBorderColor, fg.name()));
    }

    m_loadingUi = false;
    if (ui->ovPreviewCanvas) {
        ui->ovPreviewCanvas->update();
    }
}

void ChannelSettingsDialog::refreshPlaylistEditor() {
    if (!m_strip || !m_strip->isPlaylist())
        return;

    ui->chkPlLoop->blockSignals(true);
    ui->chkPlLoop->setChecked(m_strip->isMediaLoop());
    ui->chkPlLoop->blockSignals(false);

    const int curPlaying = m_strip->currentPlaylistIndex();
    const int prevSel = ui->listEditPlaylist->currentRow();
    ui->listEditPlaylist->blockSignals(true);
    ui->listEditPlaylist->clear();
    const QStringList files = m_strip->playlistFiles();
    for (int i = 0; i < files.size(); ++i) {
        const QString prefix = (i == curPlaying) ? QStringLiteral("▶  ") : QStringLiteral("    ");
        auto *it = new QListWidgetItem(
            QString("%1#%2   %3").arg(prefix).arg(i + 1).arg(QFileInfo(files[i]).fileName()));
        it->setToolTip(files[i]);
        ui->listEditPlaylist->addItem(it);
    }
    if (prevSel >= 0 && prevSel < ui->listEditPlaylist->count()) {
        ui->listEditPlaylist->setCurrentRow(prevSel);
    } else if (curPlaying >= 0 && curPlaying < ui->listEditPlaylist->count()) {
        ui->listEditPlaylist->setCurrentRow(curPlaying);
    }
    ui->listEditPlaylist->blockSignals(false);
}

void ChannelSettingsDialog::refreshGfxPanel() {
    if (!m_strip || !m_strip->isGfx())
        return;

    const GfxSequenceData &gd = m_strip->gfxData();
    if (!gd.isLoaded()) {
        ui->lblCurrentGfxPath->setText(tr("Empty GFX (Click 'Load .gfxs...' to load a sequence)"));
        ui->lblGfxPreviewThumb->setPixmap(QPixmap());
        ui->lblGfxPreviewThumb->setText(tr("Empty GFX"));
        ui->listGfxItems->clear();
        ui->stackedGfxItemEditor->setCurrentIndex(0);
        return;
    }

    ui->lblCurrentGfxPath->setText(
        QString("%1  (%2 frames @ %3 fps)").arg(QFileInfo(gd.filePath()).fileName()).arg(gd.totalFrames()).arg(gd.fps(), 0, 'f', 0));
    ui->lblCurrentGfxPath->setToolTip(gd.filePath());

    if (!gd.previewPngPath().isEmpty() && QFileInfo::exists(gd.previewPngPath())) {
        QPixmap px(gd.previewPngPath());
        ui->lblGfxPreviewThumb->setText(QString());
        ui->lblGfxPreviewThumb->setPixmap(px.scaled(220, 122, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    } else {
        ui->lblGfxPreviewThumb->setPixmap(QPixmap());
        ui->lblGfxPreviewThumb->setText(gd.name());
    }

    ui->listGfxItems->clear();
    for (const auto &item : gd.editableItems()) {
        ui->listGfxItems->addItem(QString("[%1]  %2").arg(item.typeStr, item.name));
    }

    if (ui->listGfxItems->count() > 0) {
        ui->listGfxItems->setCurrentRow(0);
    } else {
        ui->stackedGfxItemEditor->setCurrentIndex(0);
    }
}

void ChannelSettingsDialog::onLoadGfxFileClicked() {
    if (!m_strip)
        return;

    QString startDir = QCoreApplication::applicationDirPath() + QStringLiteral("/templates/gfx");
    if (!QDir(startDir).exists()) {
        startDir = QDir::currentPath() + QStringLiteral("/templates/gfx");
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Load GFX Sequence"),
        startDir,
        tr("GFX Sequences (*.gfxs *.n2gfxs);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    if (m_strip->loadGfxFile(path)) {
        ui->lblSourceSummary->setText(m_strip->sourceSummaryText());
        refreshGfxPanel();
        emit channelModified();
    }
}

void ChannelSettingsDialog::onGfxItemSelected(int row) {
    if (!m_strip)
        return;
    const auto &items = m_strip->gfxData().editableItems();
    if (row < 0 || row >= static_cast<int>(items.size())) {
        ui->stackedGfxItemEditor->setCurrentIndex(0);
        return;
    }

    const GfxEditableItem &it = items[static_cast<size_t>(row)];
    if (it.isTextType()) {
        ui->lblGfxTextLayerTitle->setText(QString("%1  (%2)").arg(it.name, it.typeStr));
        ui->editGfxItemText->setPlainText(it.textContent);
        ui->stackedGfxItemEditor->setCurrentIndex(1);
    } else if (it.isImageType()) {
        ui->lblGfxImageLayerTitle->setText(QString("%1  (Image)").arg(it.name));
        ui->editGfxItemImagePath->setText(it.filePath);
        updateGfxImagePreview(it.filePath);
        ui->stackedGfxItemEditor->setCurrentIndex(2);
    } else {
        ui->stackedGfxItemEditor->setCurrentIndex(0);
    }
}

void ChannelSettingsDialog::onBrowseGfxItemImage() {
    const QString p = QFileDialog::getOpenFileName(
        this,
        tr("Select Replacement Image"),
        QString(),
        tr("Images (*.png *.jpg *.jpeg *.webp *.bmp *.svg *.tga);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (!p.isEmpty()) {
        ui->editGfxItemImagePath->setText(p);
        updateGfxImagePreview(p);
    }
}

void ChannelSettingsDialog::updateGfxImagePreview(const QString &imgPath) {
    if (imgPath.isEmpty() || !QFileInfo::exists(imgPath)) {
        ui->lblGfxItemImagePreview->setPixmap(QPixmap());
        ui->lblGfxItemImagePreview->setText(tr("No Image Preview"));
        return;
    }
    QPixmap px(imgPath);
    if (!px.isNull()) {
        ui->lblGfxItemImagePreview->setText(QString());
        ui->lblGfxItemImagePreview->setPixmap(px.scaled(236, 132, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
}

void ChannelSettingsDialog::onUpdateGfxTextClicked() {
    if (!m_strip)
        return;
    const int row = ui->listGfxItems->currentRow();
    const auto &items = m_strip->gfxData().editableItems();
    if (row < 0 || row >= static_cast<int>(items.size()))
        return;

    const QString id = items[static_cast<size_t>(row)].id;
    m_strip->updateGfxText(id, ui->editGfxItemText->toPlainText());
}

void ChannelSettingsDialog::onEditGfxInDesignerClicked() {
    if (!m_strip || !m_strip->isGfx())
        return;
    CgEditorDialog dlg(m_engine, m_strip, this);
    connect(&dlg, &CgEditorDialog::cgModified, this, [this]() {
        refreshGfxPanel();
        emit channelModified();
    });
    dlg.exec();
    refreshGfxPanel();
}

void ChannelSettingsDialog::onUpdateGfxImageClicked() {
    if (!m_strip)
        return;
    const int row = ui->listGfxItems->currentRow();
    const auto &items = m_strip->gfxData().editableItems();
    if (row < 0 || row >= static_cast<int>(items.size()))
        return;

    const QString id = items[static_cast<size_t>(row)].id;
    const QString newPath = ui->editGfxItemImagePath->text().trimmed();
    if (!newPath.isEmpty()) {
        m_strip->updateGfxImage(id, newPath);
        updateGfxImagePreview(newPath);
    }
}

void ChannelSettingsDialog::onApplyName() {
    if (!m_strip)
        return;
    const QString n = ui->editChannelName->text().trimmed();
    if (!n.isEmpty()) {
        m_strip->setName(n);
        if (m_engine)
            m_engine->rebuildMultiviewLayout();
        setWindowTitle(tr("Input Settings - %1").arg(n));
        emit channelModified();
    }
}

void ChannelSettingsDialog::onChangeSourceClicked() {
    if (!m_strip || !m_engine)
        return;

    bool accepted = false;
    InputCreationSpec newSpec;
    {
        AddInputDialog dlg(this);
        dlg.setWindowTitle(tr("Change Source - %1").arg(m_strip->name()));
        dlg.setInitialSpec(m_strip->spec());
        if (dlg.exec() == QDialog::Accepted) {
            accepted = true;
            newSpec = dlg.spec();
        }
    }
    if (accepted) {
        detachSceneCanvasPreview();
        if (newSpec.name.trimmed().isEmpty())
            newSpec.name = m_strip->name();
        m_engine->changeChannelSource(m_strip->id(), newSpec);
        updateSectionVisibility();
        loadFromStrip();
        if (m_strip->isScene() && ui->listSections->currentRow() == SectionSceneLayers) {
            initSceneCanvasPreview();
        }
        emit channelModified();
    }
}

void ChannelSettingsDialog::onOpenAudioSettingsClicked() {
    if (!m_strip || !m_engine)
        return;
    AudioSettingsDialog dlg(m_engine, m_strip, this);
    connect(&dlg, &AudioSettingsDialog::audioModified, this, &ChannelSettingsDialog::channelModified);
    dlg.exec();
}

void ChannelSettingsDialog::updateMatteColorButton() {
    if (!m_strip)
        return;
    const QString hex = m_strip->spec().solidColorHex.isEmpty() ? QStringLiteral("#000000") : m_strip->spec().solidColorHex;
    ui->btnPickMatteColor->setText(hex);
    const QColor c(hex);
    const QString fg = (c.lightness() > 140) ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
    ui->btnPickMatteColor->setStyleSheet(QString("background-color: %1; color: %2; font-weight: bold;").arg(hex, fg));
}

void ChannelSettingsDialog::updateBorderColorButtons() {
    const int row = ui->listSubLayers->currentRow();
    if (row >= 0 && row < static_cast<int>(m_workingLayers.size())) {
        const QString hex = m_workingLayers[static_cast<size_t>(row)].borderColor;
        const QColor c(hex);
        const QString fg = (c.lightness() > 140) ? QStringLiteral("#0f172a") : QStringLiteral("#ffffff");
        ui->btnLayerBorderColor->setText(hex.toUpper());
        ui->btnLayerBorderColor->setStyleSheet(
            QString("QPushButton { background-color: %1; color: %2; border: 1px solid #475569; border-radius: 4px; padding: 3px 10px; font-weight: bold; }").arg(hex, fg));
    } else {
        ui->btnLayerBorderColor->setText(tr("Border Color"));
        ui->btnLayerBorderColor->setStyleSheet(QString());
    }
}

void ChannelSettingsDialog::updateKeyColorButton() {
    const QColor rgb = m_chromaColor.toRgb();
    const QString hex = rgb.name(QColor::HexRgb).toUpper();
    const QString fg = (rgb.lightness() > 140) ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
    ui->btnPickKeyColor->setText(tr("Pick Key Color (%1)").arg(hex));
    ui->btnPickKeyColor->setStyleSheet(
        QString("background-color: %1; color: %2; font-weight: bold;").arg(hex, fg));
}

QString ChannelSettingsDialog::nextSubLayerId() const {
    int n = 1;
    while (true) {
        const QString cand = QString("sub_%1").arg(n);
        const bool used = std::any_of(m_workingLayers.begin(), m_workingLayers.end(),
                                      [&cand](const SceneSubLayer &sl) { return sl.layerId == cand; });
        if (!used)
            return cand;
        ++n;
    }
}

QString ChannelSettingsDialog::subLayerDisplayName(const SceneSubLayer &sl) const {
    if (!sl.imagePath.isEmpty()) {
        return QString("[IMG] %1").arg(QFileInfo(sl.imagePath).fileName());
    }
    if (sl.sourceChannelId.isEmpty()) {
        return tr("(No Input)");
    }
    ChannelStrip *src = m_engine ? m_engine->findChannel(sl.sourceChannelId) : nullptr;
    return src ? src->name() : tr("(Missing Input)");
}

void ChannelSettingsDialog::refreshSubLayerList() {
    ui->listSubLayers->blockSignals(true);
    ui->listSubLayers->clear();
    for (size_t i = 0; i < m_workingLayers.size(); ++i) {
        const auto &sl = m_workingLayers[i];
        auto *item = new QListWidgetItem(
            QString("Layer %1: %2  (%3x%4 @ %5,%6)")
                .arg(i + 1)
                .arg(subLayerDisplayName(sl))
                .arg(static_cast<int>(sl.width))
                .arg(static_cast<int>(sl.height))
                .arg(static_cast<int>(sl.posX))
                .arg(static_cast<int>(sl.posY)));
        if (!sl.imagePath.isEmpty()) {
            item->setToolTip(sl.imagePath);
        }
        ui->listSubLayers->addItem(item);
    }
    ui->listSubLayers->blockSignals(false);
    if (!m_workingLayers.empty()) {
        const int targetRow = static_cast<int>(m_workingLayers.size() - 1);
        ui->listSubLayers->setCurrentRow(targetRow);
        onSubLayerSelectionChanged(targetRow);
    } else {
        onSubLayerSelectionChanged(-1);
    }
    requestSceneCanvasRepaint();
}

static void computeInitialImageLayerRect(const QString &imgPath, int mw, int mh,
                                         bool fullCanvasBackground,
                                         float &outX, float &outY,
                                         float &outW, float &outH) {
    QImageReader reader(imgPath);
    reader.setAutoTransform(true);
    QSize sz = reader.size();
    if (sz.isEmpty()) {
        sz = QPixmap(imgPath).size();
    }

    if (sz.width() > 0 && sz.height() > 0) {
        if (fullCanvasBackground && sz.width() >= mw * 0.8 && sz.height() >= mh * 0.8) {
            const double scale = std::min(static_cast<double>(mw) / sz.width(),
                                          static_cast<double>(mh) / sz.height());
            outW = std::max(32.0f, static_cast<float>(std::round(sz.width() * scale)));
            outH = std::max(32.0f, static_cast<float>(std::round(sz.height() * scale)));
            outX = std::max(0.0f, std::round((mw - outW) * 0.5f));
            outY = std::max(0.0f, std::round((mh - outH) * 0.5f));
        } else {
            const double maxW = mw * 0.35;
            const double maxH = mh * 0.35;
            const double scale = std::min({1.0, maxW / sz.width(), maxH / sz.height()});
            outW = std::max(32.0f, static_cast<float>(std::round(sz.width() * scale)));
            outH = std::max(32.0f, static_cast<float>(std::round(sz.height() * scale)));
            outX = std::max(0.0f, std::round(mw - outW - mw * 0.03f));
            outY = std::max(0.0f, std::round(mh * 0.04f));
        }
    } else {
        outW = std::round(mw * 0.25f);
        outH = std::round(mh * 0.25f);
        outX = std::max(0.0f, std::round(mw - outW - mw * 0.03f));
        outY = std::max(0.0f, std::round(mh * 0.04f));
    }
}

static QString channelTypeSvgIconPath(InputType t) {
    switch (t) {
    case InputType::Video:
        return QStringLiteral(":/icons/video.svg");
    case InputType::List:
        return QStringLiteral(":/icons/play.svg");
    case InputType::Camera:
        return QStringLiteral(":/icons/camera.svg");
    case InputType::NetworkCapture:
        return QStringLiteral(":/icons/live.svg");
    case InputType::Stream:
        return QStringLiteral(":/icons/stream.svg");
    case InputType::Image:
        return QStringLiteral(":/icons/image.svg");
    case InputType::Gfx:
        return QStringLiteral(":/icons/gfx.svg");
    case InputType::Cg:
        return QStringLiteral(":/icons/edit.svg");
    case InputType::MixerScene:
        return QStringLiteral(":/icons/layers.svg");
    case InputType::MatteBars:
    default:
        return QStringLiteral(":/icons/settings.svg");
    }
}

void ChannelSettingsDialog::populateLayerSourceCombo(int row) {
    if (!ui->comboLayerSource)
        return;

    ui->comboLayerSource->blockSignals(true);
    ui->comboLayerSource->clear();
    ui->comboLayerSource->addItem(tr("(No Input Selected)"), QString());

    const bool valid = (row >= 0 && row < static_cast<int>(m_workingLayers.size()));
    int targetIdx = 0;

    if (m_engine) {
        for (const auto &ch : m_engine->channels()) {
            if (ch.get() != m_strip && ch->type() != InputType::AudioInput) {
                const int idx = ui->comboLayerSource->count();
                ui->comboLayerSource->addItem(
                    QIcon(channelTypeSvgIconPath(ch->type())),
                    QString("%1   [%2]").arg(ch->name(), ch->typeBadgeText()),
                    ch->id());
                if (valid && m_workingLayers[static_cast<size_t>(row)].imagePath.isEmpty() &&
                    m_workingLayers[static_cast<size_t>(row)].sourceChannelId == ch->id()) {
                    targetIdx = idx;
                }
            }
        }
    }

    if (valid && !m_workingLayers[static_cast<size_t>(row)].imagePath.isEmpty()) {
        const QString imgPath = m_workingLayers[static_cast<size_t>(row)].imagePath;
        targetIdx = ui->comboLayerSource->count();
        ui->comboLayerSource->addItem(
            QIcon(QStringLiteral(":/icons/image.svg")),
            QString("[IMG] %1").arg(QFileInfo(imgPath).fileName()),
            QStringLiteral("__IMG__:") + imgPath);
    }

    ui->comboLayerSource->setCurrentIndex(targetIdx);
    ui->comboLayerSource->blockSignals(false);
}

void ChannelSettingsDialog::onAddSubLayer() {
    if (!m_strip || !m_strip->isScene() || !m_engine || m_workingLayers.size() >= 10)
        return;

    const int mw = std::max(320, m_engine->videoFormat().width);
    const int mh = std::max(180, m_engine->videoFormat().height);
    const bool firstIsBackground = m_workingLayers.empty();

    SceneSubLayer sl;
    sl.layerId = nextSubLayerId();
    if (firstIsBackground) {
        sl.posX = 0.0f;
        sl.posY = 0.0f;
        sl.width = static_cast<float>(mw);
        sl.height = static_cast<float>(mh);
        sl.borderSize = 0;
    } else {
        const float offset = static_cast<float>(((m_workingLayers.size() - 1) % 4) * 24);
        sl.width = std::round(mw * 0.33f);
        sl.height = std::round(mh * 0.33f);
        sl.posX = std::clamp(std::round(mw * 0.64f) - offset, 0.0f, std::max(0.0f, mw - sl.width));
        sl.posY = std::clamp(std::round(mh * 0.62f) - offset, 0.0f, std::max(0.0f, mh - sl.height));
        sl.borderSize = 3;
    }
    sl.zIndex = static_cast<int>(m_workingLayers.size() + 1);
    m_workingLayers.push_back(sl);
    refreshSubLayerList();
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::onLayerSourceComboChanged(int index) {
    if (m_updatingLayerControls || m_loadingUi || index < 0)
        return;
    const int row = ui->listSubLayers->currentRow();
    if (row < 0 || row >= static_cast<int>(m_workingLayers.size()))
        return;

    auto &sl = m_workingLayers[static_cast<size_t>(row)];
    const QString data = ui->comboLayerSource->itemData(index).toString();
    if (data.isEmpty()) {
        sl.sourceChannelId.clear();
        sl.imagePath.clear();
    } else if (data.startsWith(QLatin1String("__IMG__:"))) {
        sl.imagePath = data.mid(8);
        sl.sourceChannelId.clear();
    } else {
        sl.sourceChannelId = data;
        sl.imagePath.clear();
    }

    // Update native aspect reference for future resize drags WITHOUT altering current layer scale/position
    if (ui->chkLayerLockAspect->isChecked()) {
        m_selectedLayerAspect = std::max(0.05, resolveNativeLayerAspect(sl));
    }
    syncControlsAndListForLayer(row);
    if (QListWidgetItem *item = ui->listSubLayers->item(row)) {
        item->setToolTip(sl.imagePath);
    }
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::onAssignLayerImageClicked() {
    const int row = ui->listSubLayers->currentRow();
    if (row < 0 || row >= static_cast<int>(m_workingLayers.size()))
        return;

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Select Image for Layer %1").arg(row + 1),
        QString(),
        tr("Images (*.png *.webp *.jpg *.jpeg *.bmp *.tga *.gif);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    auto &sl = m_workingLayers[static_cast<size_t>(row)];
    sl.imagePath = path;
    sl.sourceChannelId.clear();

    if (ui->chkLayerLockAspect->isChecked()) {
        m_selectedLayerAspect = std::max(0.05, resolveNativeLayerAspect(sl));
    }
    populateLayerSourceCombo(row);
    syncControlsAndListForLayer(row);
    if (QListWidgetItem *item = ui->listSubLayers->item(row)) {
        item->setToolTip(sl.imagePath);
    }
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::onAddImageSubLayer() {
    if (!m_strip || !m_strip->isScene() || !m_engine || m_workingLayers.size() >= 10)
        return;

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Add Image Layer"),
        QString(),
        tr("Images (*.png *.webp *.jpg *.jpeg *.bmp *.tga *.gif);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    const int mw = std::max(320, m_engine->videoFormat().width);
    const int mh = std::max(180, m_engine->videoFormat().height);

    SceneSubLayer sl;
    sl.layerId = nextSubLayerId();
    sl.imagePath = path;
    sl.borderSize = 0;
    computeInitialImageLayerRect(path, mw, mh, m_workingLayers.empty(),
                                 sl.posX, sl.posY, sl.width, sl.height);
    sl.zIndex = static_cast<int>(m_workingLayers.size() + 1);
    m_workingLayers.push_back(sl);
    refreshSubLayerList();
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::onMoveSubLayerUp() {
    const int row = ui->listSubLayers->currentRow();
    if (row > 0 && row < static_cast<int>(m_workingLayers.size())) {
        std::swap(m_workingLayers[static_cast<size_t>(row)], m_workingLayers[static_cast<size_t>(row - 1)]);
        refreshSubLayerList();
        ui->listSubLayers->setCurrentRow(row - 1);
        applyWorkingLayers(0);
    }
}

void ChannelSettingsDialog::onMoveSubLayerDown() {
    const int row = ui->listSubLayers->currentRow();
    if (row >= 0 && row + 1 < static_cast<int>(m_workingLayers.size())) {
        std::swap(m_workingLayers[static_cast<size_t>(row)], m_workingLayers[static_cast<size_t>(row + 1)]);
        refreshSubLayerList();
        ui->listSubLayers->setCurrentRow(row + 1);
        applyWorkingLayers(0);
    }
}

void ChannelSettingsDialog::onRemoveSubLayer() {
    const int row = ui->listSubLayers->currentRow();
    if (row >= 0 && row < static_cast<int>(m_workingLayers.size())) {
        const QString layerLabel = QString("Layer %1 (%2)")
                                       .arg(row + 1)
                                       .arg(subLayerDisplayName(m_workingLayers[static_cast<size_t>(row)]));
        const auto ans = QMessageBox::question(
            this,
            tr("Remove Scene Layer"),
            tr("Remove %1 from this scene?").arg(layerLabel),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans != QMessageBox::Yes)
            return;

        m_workingLayers.erase(m_workingLayers.begin() + row);
        refreshSubLayerList();
        applyWorkingLayers(0);
        if (m_workingLayers.empty()) {
            m_sceneFrameImage = QImage();
            m_scenePixelBuffer.clear();
            requestSceneCanvasRepaint();
        }
    }
}

void ChannelSettingsDialog::onClearSubLayers() {
    if (m_workingLayers.empty())
        return;

    const auto ans = QMessageBox::question(
        this,
        tr("Clear All Scene Layers"),
        tr("Remove all %1 layer(s) from this scene?").arg(m_workingLayers.size()),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (ans != QMessageBox::Yes)
        return;

    m_workingLayers.clear();
    refreshSubLayerList();
    applyWorkingLayers(0);
    m_sceneFrameImage = QImage();
    m_scenePixelBuffer.clear();
    requestSceneCanvasRepaint();
}

double ChannelSettingsDialog::resolveNativeLayerAspect(const SceneSubLayer &sl) const {
    auto probePathAspect = [](const QString &path) -> double {
        if (path.isEmpty())
            return 0.0;
        QImageReader reader(path);
        reader.setAutoTransform(true);
        QSize sz = reader.size();
        if (sz.isEmpty()) {
            sz = QPixmap(path).size();
        }
        if (sz.width() > 0 && sz.height() > 0) {
            return static_cast<double>(sz.width()) / static_cast<double>(sz.height());
        }
        return 0.0;
    };

    if (!sl.imagePath.isEmpty()) {
        const double ar = probePathAspect(sl.imagePath);
        if (ar > 0.0)
            return ar;
    }

    if (m_engine && !sl.sourceChannelId.isEmpty()) {
        if (ChannelStrip *src = m_engine->findChannel(sl.sourceChannelId)) {
            if (src->isImage() && !src->spec().filePath.isEmpty()) {
                const double ar = probePathAspect(src->spec().filePath);
                if (ar > 0.0)
                    return ar;
            }
            if (LObject *obj = src->outputObject()) {
                if (obj->getWidth() > 0 && obj->getHeight() > 0) {
                    return static_cast<double>(obj->getWidth()) / static_cast<double>(obj->getHeight());
                }
            }
        }
    }

    if (m_engine && m_engine->videoFormat().width > 0 && m_engine->videoFormat().height > 0) {
        return static_cast<double>(m_engine->videoFormat().width) /
               static_cast<double>(m_engine->videoFormat().height);
    }
    return 16.0 / 9.0;
}

void ChannelSettingsDialog::onSubLayerSelectionChanged(int row) {
    const bool valid = (row >= 0 && row < static_cast<int>(m_workingLayers.size()));
    ui->comboLayerSource->setEnabled(valid);
    ui->btnAssignLayerImage->setEnabled(valid);
    ui->groupLayerGeometry->setEnabled(valid);
    ui->groupLayerCrop->setEnabled(valid);
    ui->groupLayerBorder->setEnabled(valid);
    populateLayerSourceCombo(row);
    if (!valid) {
        updateBorderColorButtons();
        requestSceneCanvasRepaint();
        return;
    }

    m_updatingLayerControls = true;
    const auto &sl = m_workingLayers[static_cast<size_t>(row)];
    setSliderSpinValue(ui->sliderLayerX, ui->spinLayerX, static_cast<int>(std::round(sl.posX)));
    setSliderSpinValue(ui->sliderLayerY, ui->spinLayerY, static_cast<int>(std::round(sl.posY)));
    setSliderSpinValue(ui->sliderLayerW, ui->spinLayerW, std::max(32, static_cast<int>(std::round(sl.width))));
    setSliderSpinValue(ui->sliderLayerH, ui->spinLayerH, std::max(32, static_cast<int>(std::round(sl.height))));
    if (ui->chkLayerLockAspect->isChecked()) {
        m_selectedLayerAspect = std::max(0.05, resolveNativeLayerAspect(sl));
    } else {
        m_selectedLayerAspect = (sl.height > 1.0f) ? (static_cast<double>(sl.width) / static_cast<double>(sl.height))
                                                   : resolveNativeLayerAspect(sl);
    }

    setSliderSpinValue(ui->sliderLayerAlpha, ui->spinLayerAlpha, sl.alpha);
    setSliderSpinValue(ui->sliderLayerBorder, ui->spinLayerBorder, sl.borderSize);
    setSliderSpinValue(ui->sliderLayerRadius, ui->spinLayerRadius, sl.borderRadius);
    setSliderSpinValue(ui->sliderCropL, ui->spinCropL, static_cast<int>(std::round(sl.cropLeft * 100.0f)));
    setSliderSpinValue(ui->sliderCropR, ui->spinCropR, static_cast<int>(std::round(sl.cropRight * 100.0f)));
    setSliderSpinValue(ui->sliderCropT, ui->spinCropT, static_cast<int>(std::round(sl.cropTop * 100.0f)));
    setSliderSpinValue(ui->sliderCropB, ui->spinCropB, static_cast<int>(std::round(sl.cropBottom * 100.0f)));
    m_updatingLayerControls = false;
    updateBorderColorButtons();
    requestSceneCanvasRepaint();
}

void ChannelSettingsDialog::onSubLayerEdited() {
    if (m_updatingLayerControls || m_loadingUi)
        return;
    const int row = ui->listSubLayers->currentRow();
    if (row < 0 || row >= static_cast<int>(m_workingLayers.size()))
        return;
    auto &sl = m_workingLayers[static_cast<size_t>(row)];
    sl.posX = static_cast<float>(ui->spinLayerX->value());
    sl.posY = static_cast<float>(ui->spinLayerY->value());
    sl.width = static_cast<float>(ui->spinLayerW->value());
    sl.height = static_cast<float>(ui->spinLayerH->value());
    sl.alpha = ui->spinLayerAlpha->value();
    sl.borderSize = ui->spinLayerBorder->value();
    sl.borderRadius = ui->spinLayerRadius->value();
    sl.cropLeft = static_cast<float>(ui->spinCropL->value()) / 100.0f;
    sl.cropRight = static_cast<float>(ui->spinCropR->value()) / 100.0f;
    sl.cropTop = static_cast<float>(ui->spinCropT->value()) / 100.0f;
    sl.cropBottom = static_cast<float>(ui->spinCropB->value()) / 100.0f;

    if (QListWidgetItem *item = ui->listSubLayers->item(row)) {
        item->setText(
            QString("Layer %1: %2  (%3x%4 @ %5,%6)")
                .arg(row + 1)
                .arg(subLayerDisplayName(sl))
                .arg(static_cast<int>(sl.width))
                .arg(static_cast<int>(sl.height))
                .arg(static_cast<int>(sl.posX))
                .arg(static_cast<int>(sl.posY)));
    }
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::applyQuickRect(float nx, float ny, float nw, float nh) {
    const int row = ui->listSubLayers->currentRow();
    if (row < 0 || row >= static_cast<int>(m_workingLayers.size()) || !m_engine)
        return;
    const int mw = std::max(320, m_engine->videoFormat().width);
    const int mh = std::max(180, m_engine->videoFormat().height);
    auto &sl = m_workingLayers[static_cast<size_t>(row)];
    const float boxX = mw * nx;
    const float boxY = mh * ny;
    const float boxW = mw * nw;
    const float boxH = mh * nh;

    if (ui->chkLayerLockAspect->isChecked()) {
        const double aspect = std::max(0.05, resolveNativeLayerAspect(sl));
        if ((boxW / std::max(1.0f, boxH)) > aspect) {
            sl.height = std::max(32.0f, std::round(boxH));
            sl.width = std::max(32.0f, static_cast<float>(std::round(sl.height * aspect)));
        } else {
            sl.width = std::max(32.0f, std::round(boxW));
            sl.height = std::max(32.0f, static_cast<float>(std::round(sl.width / aspect)));
        }

        float px = boxX + (boxW - sl.width) * 0.5f;
        if (nx < 0.15f && nw < 0.9f)
            px = boxX;
        else if (nx + nw > 0.85f && nw < 0.9f)
            px = boxX + (boxW - sl.width);

        float py = boxY + (boxH - sl.height) * 0.5f;
        if (ny < 0.15f && nh < 0.9f)
            py = boxY;
        else if (ny + nh > 0.85f && nh < 0.9f)
            py = boxY + (boxH - sl.height);

        sl.posX = std::round(px);
        sl.posY = std::round(py);
    } else {
        sl.posX = std::round(boxX);
        sl.posY = std::round(boxY);
        sl.width = std::round(boxW);
        sl.height = std::round(boxH);
    }
    onSubLayerSelectionChanged(row);
    syncControlsAndListForLayer(row);
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::applyWorkingLayers(int animateDurationMs) {
    if (!m_strip || !m_engine)
        return;
    bool hasAnyAssignedSource = false;
    for (size_t i = 0; i < m_workingLayers.size(); ++i) {
        if (m_workingLayers[i].layerId.isEmpty())
            m_workingLayers[i].layerId = QString("sub_%1").arg(i + 1);
        m_workingLayers[i].zIndex = static_cast<int>(i + 1);
        if (!m_workingLayers[i].imagePath.isEmpty() ||
            (!m_workingLayers[i].sourceChannelId.isEmpty() &&
             m_engine->findChannel(m_workingLayers[i].sourceChannelId) != nullptr)) {
            hasAnyAssignedSource = true;
        }
    }
    m_engine->applyChannelSubLayers(m_strip, m_workingLayers, animateDurationMs);
    if (!hasAnyAssignedSource) {
        m_sceneFrameImage = QImage();
        m_scenePixelBuffer.clear();
    }
    requestSceneCanvasRepaint();
    emit channelModified();
}

void ChannelSettingsDialog::onApplyColorSliders() {
    if (m_loadingUi || !m_strip || !m_strip->supportsColorAndKey())
        return;
    const bool enable = ui->chkColorEnabled->isChecked();
    if (!enable && !m_strip->colorProcessor())
        return;

    const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    LColor *c = m_strip->ensureColorProcessor();
    if (!c)
        return;
    m_strip->setColorGradingEnabled(enable);
    c->setBrightness(static_cast<float>(ui->spinBrightness->value()) / 100.0f);
    c->setContrast(static_cast<float>(ui->spinContrast->value()) / 100.0f);
    c->setSaturation(static_cast<float>(ui->spinSaturation->value()) / 100.0f);
    c->setExposure(static_cast<float>(ui->spinExposure->value()) / 100.0f);
    c->setTemperature(static_cast<float>(ui->spinTemp->value()) / 100.0f);
    c->setTint(static_cast<float>(ui->spinTint->value()) / 100.0f);
    c->setHue(static_cast<float>(ui->spinHue->value()));
    c->setRed(static_cast<float>(ui->spinRed->value()) / 100.0f);
    c->setGreen(static_cast<float>(ui->spinGreen->value()) / 100.0f);
    c->setBlue(static_cast<float>(ui->spinBlue->value()) / 100.0f);
    c->setLUTMix(static_cast<float>(ui->spinLutMix->value()) / 100.0f);
    syncColorPipelineAndNotify(prevActive);
}

void ChannelSettingsDialog::onResetColor() {
    if (!m_strip)
        return;
    const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    if (LColor *c = m_strip->colorProcessor()) {
        c->applyPreset(LColor::Preset_Neutral);
        c->clearLUT();
        c->setLUTMix(1.0f);
    }
    syncColorPipelineAndNotify(prevActive);
    loadFromStrip();
}

void ChannelSettingsDialog::onLoadLut() {
    if (!m_strip || !m_strip->supportsColorAndKey())
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Load 3D LUT"), QString(), tr("Cube 3D LUT (*.cube);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty())
        return;

    const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    LColor *c = m_strip->ensureColorProcessor();
    if (c && c->loadLUT(path.toStdString())) {
        ui->editLutPath->setText(path);
        syncColorPipelineAndNotify(prevActive);
    }
}

void ChannelSettingsDialog::onClearLut() {
    if (!m_strip || !m_strip->colorProcessor())
        return;
    const bool prevActive = m_strip->colorProcessor()->isEnabled();
    m_strip->colorProcessor()->clearLUT();
    ui->editLutPath->clear();
    syncColorPipelineAndNotify(prevActive);
}

void ChannelSettingsDialog::onMatchColorOnce() {
    if (!m_strip || !m_engine || !m_strip->supportsColorAndKey())
        return;
    const QString refId = ui->comboMatchRefChannel->currentData().toString();
    ChannelStrip *ref = m_engine->findChannel(refId);
    if (!ref || !ref->outputObject())
        return;

    const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    LColor *c = m_strip->ensureColorProcessor();
    if (!c)
        return;
    m_strip->setColorGradingEnabled(true);
    c->matchColor(ref->outputObject());
    syncColorPipelineAndNotify(prevActive);
    loadFromStrip();
}

void ChannelSettingsDialog::onApplyChromaKey() {
    if (m_loadingUi || !m_strip || !m_strip->supportsColorAndKey())
        return;
    const bool enable = ui->groupChromaKey->isChecked();
    if (!enable && !m_strip->colorProcessor())
        return;

    const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    LColor *c = m_strip->ensureColorProcessor();
    if (!c)
        return;
    const QColor rgb = m_chromaColor.toRgb();
    LChromaKeyProps ck;
    ck.r = static_cast<float>(rgb.red()) / 255.0f;
    ck.g = static_cast<float>(rgb.green()) / 255.0f;
    ck.b = static_cast<float>(rgb.blue()) / 255.0f;
    ck.similarity = static_cast<float>(ui->spinChromaSimilarity->value()) / 100.0f;
    ck.smoothness = static_cast<float>(ui->spinChromaSmoothness->value()) / 100.0f;
    ck.spill = static_cast<float>(ui->spinChromaSpill->value()) / 100.0f;
    c->updateProps(ck);
    c->setProps("chroma_key", enable);
    syncColorPipelineAndNotify(prevActive);
}

void ChannelSettingsDialog::onApplyLumaKey() {
    if (m_loadingUi || !m_strip || !m_strip->supportsColorAndKey())
        return;
    const bool enable = ui->groupLumaKey->isChecked();
    if (!enable && !m_strip->colorProcessor())
        return;

    const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    LColor *c = m_strip->ensureColorProcessor();
    if (!c)
        return;
    const float lmin = static_cast<float>(ui->spinLumaMin->value()) / 100.0f;
    const float lmax = std::max(lmin + 0.01f, static_cast<float>(ui->spinLumaMax->value()) / 100.0f);
    LLumaKeyProps lk;
    lk.minLuma = lmin;
    lk.maxLuma = lmax;
    lk.softness = static_cast<float>(ui->spinLumaSoftness->value()) / 100.0f;
    lk.invert = ui->chkLumaInvert->isChecked();
    c->updateProps(lk);
    c->setProps("luma_key", enable);
    syncColorPipelineAndNotify(prevActive);
}

// ============================================================================
// Interactive Scene Layer Canvas Editor
// ============================================================================

namespace {
enum SceneHandleIndex {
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

static Qt::CursorShape cursorForHandle(int handleIdx) {
    switch (handleIdx) {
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
} // namespace

void ChannelSettingsDialog::initSceneCanvasPreview() {
    const int row = ui->stackedSections ? ui->stackedSections->currentIndex() : -1;
    const bool wantScene = (row == SectionSceneLayers && m_strip && m_strip->isScene() && ui->sceneCanvasViewport);
    const bool wantOv = (row == SectionPosition && m_strip && m_strip->supportsOverlayTransform() && ui->ovPreviewCanvas);
    if (!wantScene && !wantOv) {
        detachSceneCanvasPreview();
        return;
    }

    if (!m_sceneFrameReader) {
        m_sceneFrameReader = std::make_unique<LFrame>();
    }

    LObject *src = m_strip->outputObject();
    if (src != m_boundSceneObject) {
        m_sceneFrameReader->readerObject(src);
        m_boundSceneObject = src;
    }

    if (m_sceneFrameTimer && !m_sceneFrameTimer->isActive()) {
        m_sceneFrameTimer->start();
    }
    pollSceneCanvasFrame();
    if (wantScene) {
        requestSceneCanvasRepaint();
    } else if (ui->ovPreviewCanvas) {
        ui->ovPreviewCanvas->update();
    }
}

void ChannelSettingsDialog::detachSceneCanvasPreview() {
    if (m_sceneFrameTimer) {
        m_sceneFrameTimer->stop();
    }
    if (m_sceneFrameReader && m_boundSceneObject != nullptr) {
        m_sceneFrameReader->readerObject(nullptr);
    }
    m_boundSceneObject = nullptr;
}

void ChannelSettingsDialog::pollSceneCanvasFrame() {
    if (!isVisible() || !m_strip || !m_sceneFrameReader)
        return;

    const int row = ui->stackedSections->currentIndex();
    const bool wantScene = (row == SectionSceneLayers && ui->sceneCanvasViewport && m_strip->isScene());
    const bool wantOv = (row == SectionPosition && ui->ovPreviewCanvas && m_strip->supportsOverlayTransform());
    if (!wantScene && !wantOv)
        return;

    LObject *src = m_strip->outputObject();
    if (src != m_boundSceneObject) {
        m_sceneFrameReader->readerObject(src);
        m_boundSceneObject = src;
    }

    if (wantScene && m_workingLayers.empty()) {
        if (!m_sceneFrameImage.isNull()) {
            m_sceneFrameImage = QImage();
            m_scenePixelBuffer.clear();
            requestSceneCanvasRepaint();
        }
        return;
    }

    LFrame::Video v = m_sceneFrameReader->getVideo();
    if (!v.isValid() || v.linesize < v.width * 4)
        return;

    const size_t minBytes = static_cast<size_t>(v.linesize) * static_cast<size_t>(v.height);
    if (v.data.size() < minBytes)
        return;

    if (wantScene) {
        m_scenePixelBuffer = std::move(v.data);
        m_sceneFrameImage = QImage(m_scenePixelBuffer.data(),
                                   v.width,
                                   v.height,
                                   v.linesize,
                                   QImage::Format_RGBA8888);
        requestSceneCanvasRepaint();
    } else {
        m_ovPixelBuffer = std::move(v.data);
        m_ovFrameImage = QImage(m_ovPixelBuffer.data(),
                                v.width,
                                v.height,
                                v.linesize,
                                QImage::Format_RGBA8888);
        m_ovFrameFlipped = m_strip->isScene();
        ui->ovPreviewCanvas->update();
    }
}

void ChannelSettingsDialog::requestSceneCanvasRepaint() {
    if (ui->sceneCanvasViewport) {
        ui->sceneCanvasViewport->update();
    }
}

QRectF ChannelSettingsDialog::sceneStageRect() const {
    if (!ui->sceneCanvasViewport)
        return QRectF(0.0, 0.0, 320.0, 180.0);

    const int mw = (m_engine && m_engine->videoFormat().width > 0) ? m_engine->videoFormat().width : 1920;
    const int mh = (m_engine && m_engine->videoFormat().height > 0) ? m_engine->videoFormat().height : 1080;
    const double canvasAspect = static_cast<double>(mw) / static_cast<double>(mh);
    const double viewW = std::max(1, ui->sceneCanvasViewport->width());
    const double viewH = std::max(1, ui->sceneCanvasViewport->height());

    double stageW = viewW;
    double stageH = viewH;
    if ((viewW / viewH) > canvasAspect) {
        stageW = viewH * canvasAspect;
    } else {
        stageH = viewW / canvasAspect;
    }
    return QRectF((viewW - stageW) * 0.5, (viewH - stageH) * 0.5, stageW, stageH);
}

QRectF ChannelSettingsDialog::layerToWidgetRect(const SceneSubLayer &sl,
                                                const QRectF &stageRect,
                                                int mw,
                                                int mh) const {
    const double sx = stageRect.width() / std::max(1, mw);
    const double sy = stageRect.height() / std::max(1, mh);
    return QRectF(stageRect.left() + sl.posX * sx,
                  stageRect.top() + sl.posY * sy,
                  sl.width * sx,
                  sl.height * sy);
}

int ChannelSettingsDialog::hitTestSceneHandle(const QRectF &layerRect, const QPointF &pt) const {
    const auto handles = computeHandlePoints(layerRect);
    constexpr double kHitRadius = 8.0;
    int bestIdx = -1;
    double bestDistSq = kHitRadius * kHitRadius;
    for (int i = 0; i < 8; ++i) {
        const double dx = pt.x() - handles[static_cast<size_t>(i)].x();
        const double dy = pt.y() - handles[static_cast<size_t>(i)].y();
        const double d2 = dx * dx + dy * dy;
        if (d2 <= bestDistSq) {
            bestDistSq = d2;
            bestIdx = i;
        }
    }
    return bestIdx;
}

int ChannelSettingsDialog::hitTestSceneLayer(const QPointF &pt,
                                             const QRectF &stageRect,
                                             int mw,
                                             int mh) const {
    int topmostHit = -1;
    for (int i = static_cast<int>(m_workingLayers.size()) - 1; i >= 0; --i) {
        const QRectF lr = layerToWidgetRect(m_workingLayers[static_cast<size_t>(i)], stageRect, mw, mh);
        if (lr.adjusted(-3.0, -3.0, 3.0, 3.0).contains(pt)) {
            topmostHit = i;
            break;
        }
    }

    // If the topmost hit is a full-canvas overlay (e.g. full-screen GFX) and the
    // user currently selected a smaller sub-layer underneath in the layer list,
    // allow dragging that selected sub-layer directly when clicking inside it.
    const int selRow = ui->listSubLayers ? ui->listSubLayers->currentRow() : -1;
    if (topmostHit >= 0 && selRow >= 0 && selRow != topmostHit &&
        selRow < static_cast<int>(m_workingLayers.size())) {
        const auto &topLayer = m_workingLayers[static_cast<size_t>(topmostHit)];
        const bool topIsFullCanvas =
            (std::abs(topLayer.posX) <= 2.0f && std::abs(topLayer.posY) <= 2.0f &&
             topLayer.width >= mw * 0.98f && topLayer.height >= mh * 0.98f);
        if (topIsFullCanvas) {
            const QRectF selRect = layerToWidgetRect(m_workingLayers[static_cast<size_t>(selRow)], stageRect, mw, mh);
            if (selRect.adjusted(-3.0, -3.0, 3.0, 3.0).contains(pt)) {
                return selRow;
            }
        }
    }
    return topmostHit;
}

void ChannelSettingsDialog::syncControlsAndListForLayer(int row) {
    if (row < 0 || row >= static_cast<int>(m_workingLayers.size()))
        return;

    const auto &sl = m_workingLayers[static_cast<size_t>(row)];
    m_updatingLayerControls = true;
    setSliderSpinValue(ui->sliderLayerX, ui->spinLayerX, static_cast<int>(std::round(sl.posX)));
    setSliderSpinValue(ui->sliderLayerY, ui->spinLayerY, static_cast<int>(std::round(sl.posY)));
    setSliderSpinValue(ui->sliderLayerW, ui->spinLayerW, std::max(32, static_cast<int>(std::round(sl.width))));
    setSliderSpinValue(ui->sliderLayerH, ui->spinLayerH, std::max(32, static_cast<int>(std::round(sl.height))));
    m_updatingLayerControls = false;

    if (QListWidgetItem *item = ui->listSubLayers->item(row)) {
        item->setText(
            QString("Layer %1: %2  (%3x%4 @ %5,%6)")
                .arg(row + 1)
                .arg(subLayerDisplayName(sl))
                .arg(static_cast<int>(std::round(sl.width)))
                .arg(static_cast<int>(std::round(sl.height)))
                .arg(static_cast<int>(std::round(sl.posX)))
                .arg(static_cast<int>(std::round(sl.posY))));
    }
}

void ChannelSettingsDialog::setSceneViewportCursor(Qt::CursorShape shape) {
    if (ui->sceneCanvasViewport) {
        ui->sceneCanvasViewport->setCursor(shape);
    }
}

void ChannelSettingsDialog::updateSceneOverlayCursor(const QPointF &pt) {
    if (!ui->sceneCanvasViewport)
        return;

    const int mw = (m_engine && m_engine->videoFormat().width > 0) ? m_engine->videoFormat().width : 1920;
    const int mh = (m_engine && m_engine->videoFormat().height > 0) ? m_engine->videoFormat().height : 1080;
    const QRectF stageRect = sceneStageRect();
    const int selRow = ui->listSubLayers->currentRow();

    int newHoverHandle = -1;
    int newHoverLayer = -1;

    if (selRow >= 0 && selRow < static_cast<int>(m_workingLayers.size())) {
        const QRectF selRect = layerToWidgetRect(m_workingLayers[static_cast<size_t>(selRow)], stageRect, mw, mh);
        newHoverHandle = hitTestSceneHandle(selRect, pt);
    }

    if (newHoverHandle >= 0) {
        setSceneViewportCursor(cursorForHandle(newHoverHandle));
    } else {
        newHoverLayer = hitTestSceneLayer(pt, stageRect, mw, mh);
        if (newHoverLayer >= 0) {
            setSceneViewportCursor(newHoverLayer == selRow ? Qt::SizeAllCursor : Qt::PointingHandCursor);
        } else {
            setSceneViewportCursor(Qt::ArrowCursor);
        }
    }

    if (newHoverHandle != m_canvasHoverHandle || newHoverLayer != m_canvasHoverLayer) {
        m_canvasHoverHandle = newHoverHandle;
        m_canvasHoverLayer = newHoverLayer;
        requestSceneCanvasRepaint();
    }
}

void ChannelSettingsDialog::paintSceneCanvas(QWidget *viewport) {
    if (!viewport)
        return;

    QPainter p(viewport);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const int mw = (m_engine && m_engine->videoFormat().width > 0) ? m_engine->videoFormat().width : 1920;
    const int mh = (m_engine && m_engine->videoFormat().height > 0) ? m_engine->videoFormat().height : 1080;
    const QRect fullRect = viewport->rect();
    const QRectF stageRect = sceneStageRect();
    const QRect stageI = stageRect.toAlignedRect();

    // Outer letterbox / pillarbox backdrop
    p.fillRect(fullRect, QColor(7, 10, 18));

    // Stage: alpha checkerboard + composited LMixer RGBA frame (now2gfx single-QWidget approach)
    p.save();
    p.setClipRect(stageRect);
    constexpr int kCell = 16;
    const QColor cellDark(14, 20, 32);
    const QColor cellLight(24, 33, 50);
    for (int y = stageI.top(); y < stageI.bottom(); y += kCell) {
        const int cy = (y - stageI.top()) / kCell;
        for (int x = stageI.left(); x < stageI.right(); x += kCell) {
            const int cx = (x - stageI.left()) / kCell;
            p.fillRect(QRect(x, y, kCell, kCell), ((cx + cy) % 2 == 0) ? cellLight : cellDark);
        }
    }

    if (!m_workingLayers.empty() && !m_sceneFrameImage.isNull()) {
        // LMixer's OpenGL FBO readback is bottom-up (isGpuFlipped() == true); flip Y during blit
        p.save();
        p.translate(stageRect.left(), stageRect.bottom());
        p.scale(1.0, -1.0);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(QRectF(0.0, 0.0, stageRect.width(), stageRect.height()),
                    m_sceneFrameImage,
                    QRectF(0.0, 0.0, m_sceneFrameImage.width(), m_sceneFrameImage.height()));
        p.restore();
    } else if (m_workingLayers.empty()) {
        p.setPen(QColor(148, 163, 184, 210));
        QFont hintFont = p.font();
        hintFont.setPointSize(9);
        hintFont.setBold(true);
        p.setFont(hintFont);
        p.drawText(stageRect, Qt::AlignCenter,
                   tr("Click '+ Add Layer' to create a layer, then choose its source in 'Layer Input'\n"
                      "Drag on canvas to move • Drag handles or scroll wheel to resize"));
    }

    // Placeholder backdrop for unassigned layers so empty slots are clearly visible on canvas
    for (int i = 0; i < static_cast<int>(m_workingLayers.size()); ++i) {
        const auto &sl = m_workingLayers[static_cast<size_t>(i)];
        if (sl.imagePath.isEmpty() && sl.sourceChannelId.isEmpty()) {
            const QRectF lr = layerToWidgetRect(sl, stageRect, mw, mh);
            p.fillRect(lr, QColor(30, 58, 138, 64));
            if (lr.width() > 90.0 && lr.height() > 36.0) {
                p.setPen(QColor(191, 219, 254, 220));
                QFont phf = p.font();
                phf.setPointSize(9);
                phf.setBold(true);
                p.setFont(phf);
                p.drawText(lr.adjusted(8.0, 4.0, -8.0, -4.0), Qt::AlignCenter,
                           tr("Layer %1\nSelect Source in 'Layer Input'").arg(i + 1));
            }
        }
    }

    // Subtle broadcast center ticks on stage edges
    p.setPen(QPen(QColor(255, 255, 255, 55), 1.0));
    const double midStageX = stageRect.center().x();
    const double midStageY = stageRect.center().y();
    p.drawLine(QPointF(midStageX, stageRect.top()), QPointF(midStageX, stageRect.top() + 10.0));
    p.drawLine(QPointF(midStageX, stageRect.bottom() - 10.0), QPointF(midStageX, stageRect.bottom()));
    p.drawLine(QPointF(stageRect.left(), midStageY), QPointF(stageRect.left() + 10.0, midStageY));
    p.drawLine(QPointF(stageRect.right() - 10.0, midStageY), QPointF(stageRect.right(), midStageY));
    p.restore();

    // Stage frame
    p.setPen(QPen(QColor(71, 85, 105, 210), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(stageRect.adjusted(0.5, 0.5, -0.5, -0.5));

    const int selRow = ui->listSubLayers->currentRow();
    QFont badgeFont = p.font();
    badgeFont.setPointSize(8);
    badgeFont.setBold(true);
    p.setFont(badgeFont);
    const QFontMetrics fm(badgeFont);

    // Non-selected layer guides & pills
    for (int i = 0; i < static_cast<int>(m_workingLayers.size()); ++i) {
        if (i == selRow)
            continue;
        const auto &sl = m_workingLayers[static_cast<size_t>(i)];
        const QRectF lr = layerToWidgetRect(sl, stageRect, mw, mh);
        const bool hovered = (i == m_canvasHoverLayer && m_canvasDragMode == 0);

        p.setPen(QPen(hovered ? QColor(56, 189, 248, 235) : QColor(148, 163, 184, 135),
                      hovered ? 1.5 : 1.0,
                      hovered ? Qt::SolidLine : Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(lr);

        const QString tag = QString("#%1 %2").arg(i + 1).arg(subLayerDisplayName(sl));
        const double tw = std::min(lr.width() - 6.0, static_cast<double>(fm.horizontalAdvance(tag) + 12));
        if (tw > 24.0 && lr.height() > 18.0) {
            const QRectF pill(lr.left() + 3.0, lr.top() + 3.0, tw, 16.0);
            p.setPen(QPen(hovered ? QColor(56, 189, 248, 200) : QColor(71, 85, 105, 180), 1.0));
            p.setBrush(QColor(15, 23, 42, 195));
            p.drawRoundedRect(pill, 3.0, 3.0);
            p.setPen(hovered ? QColor(224, 242, 254) : QColor(203, 213, 225));
            p.drawText(pill.adjusted(5.0, 0.0, -5.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft,
                       fm.elidedText(tag, Qt::ElideRight, std::max(8, static_cast<int>(pill.width()) - 10)));
        }
    }

    // Magnetic snap alignment lines while dragging
    if (m_canvasDragMode != 0) {
        p.setPen(QPen(QColor(251, 146, 60, 225), 1.2, Qt::DashLine));
        if (m_snapActiveX) {
            const double sx = stageRect.left() + (m_snapCanvasX / std::max(1, mw)) * stageRect.width();
            p.drawLine(QPointF(sx, stageRect.top()), QPointF(sx, stageRect.bottom()));
        }
        if (m_snapActiveY) {
            const double sy = stageRect.top() + (m_snapCanvasY / std::max(1, mh)) * stageRect.height();
            p.drawLine(QPointF(stageRect.left(), sy), QPointF(stageRect.right(), sy));
        }
    }

    // Selected layer box, 8 handles, and HUD pill (now2gfx style)
    if (selRow >= 0 && selRow < static_cast<int>(m_workingLayers.size())) {
        const auto &sl = m_workingLayers[static_cast<size_t>(selRow)];
        const QRectF lr = layerToWidgetRect(sl, stageRect, mw, mh);

        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 162, 232), 1.6, Qt::SolidLine));
        p.drawRect(lr);

        const auto handles = computeHandlePoints(lr);
        for (int h = 0; h < 8; ++h) {
            const bool activeH = (m_canvasDragMode == h + 2) || (m_canvasDragMode == 0 && m_canvasHoverHandle == h);
            const double hs = activeH ? 9.0 : 8.0;
            const QPointF hp = handles[static_cast<size_t>(h)];
            p.setPen(QPen(QColor(15, 23, 42), 1.0));
            p.setBrush(activeH ? QColor(251, 146, 60) : QColor(255, 255, 255));
            const bool isEdgeMid = (h == HandleT || h == HandleR || h == HandleB || h == HandleL);
            if (isEdgeMid) {
                const QPointF diamond[4] = {
                    QPointF(hp.x(), hp.y() - hs * 0.5),
                    QPointF(hp.x() + hs * 0.5, hp.y()),
                    QPointF(hp.x(), hp.y() + hs * 0.5),
                    QPointF(hp.x() - hs * 0.5, hp.y())
                };
                p.drawPolygon(diamond, 4);
            } else {
                p.drawRect(QRectF(hp.x() - hs * 0.5, hp.y() - hs * 0.5, hs, hs));
            }
        }

        const QString hudText = QString("L%1: %2   •   %3,%4   %5×%6")
                                    .arg(selRow + 1)
                                    .arg(subLayerDisplayName(sl))
                                    .arg(static_cast<int>(std::round(sl.posX)))
                                    .arg(static_cast<int>(std::round(sl.posY)))
                                    .arg(static_cast<int>(std::round(sl.width)))
                                    .arg(static_cast<int>(std::round(sl.height)));
        const double pillW = std::min(stageRect.width() - 12.0, static_cast<double>(fm.horizontalAdvance(hudText) + 16));
        double pillX = std::clamp(lr.left(), stageRect.left() + 4.0, std::max(stageRect.left() + 4.0, stageRect.right() - pillW - 4.0));
        double pillY = (lr.top() >= stageRect.top() + 24.0) ? (lr.top() - 22.0) : (lr.top() + 4.0);
        pillY = std::clamp(pillY, stageRect.top() + 4.0, std::max(stageRect.top() + 4.0, stageRect.bottom() - 22.0));

        const QRectF hudRect(pillX, pillY, pillW, 19.0);
        p.setPen(QPen(QColor(0, 162, 232, 210), 1.0));
        p.setBrush(QColor(15, 23, 42, 215));
        p.drawRoundedRect(hudRect, 3.5, 3.5);
        p.setPen(QColor(241, 245, 249));
        p.drawText(hudRect.adjusted(6.0, 0.0, -6.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft,
                   fm.elidedText(hudText, Qt::ElideMiddle, std::max(8, static_cast<int>(hudRect.width()) - 12)));
    }

    // Format badge in top-right corner of stage
    const QString resTag = QString("%1×%2").arg(mw).arg(mh);
    const QRectF resRect(stageRect.right() - fm.horizontalAdvance(resTag) - 16.0,
                         stageRect.top() + 5.0,
                         fm.horizontalAdvance(resTag) + 11.0,
                         16.0);
    if (resRect.left() > stageRect.left() + 40.0) {
        p.setPen(QPen(QColor(71, 85, 105, 180), 1.0));
        p.setBrush(QColor(15, 23, 42, 185));
        p.drawRoundedRect(resRect, 3.0, 3.0);
        p.setPen(QColor(148, 163, 184));
        p.drawText(resRect, Qt::AlignCenter, resTag);
    }
}

bool ChannelSettingsDialog::eventFilter(QObject *watched, QEvent *event) {
    if (watched == ui->sceneCanvasViewport && ui->sceneCanvasViewport != nullptr) {
        if (event->type() == QEvent::Paint) {
            paintSceneCanvas(ui->sceneCanvasViewport);
            return true;
        }

        switch (event->type()) {
        case QEvent::Leave: {
            if (m_canvasDragMode == 0 &&
                (m_canvasHoverHandle != -1 || m_canvasHoverLayer != -1)) {
                m_canvasHoverHandle = -1;
                m_canvasHoverLayer = -1;
                requestSceneCanvasRepaint();
            }
            return false;
        }
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() != Qt::LeftButton || !m_engine)
                return false;

            ui->sceneCanvasViewport->setFocus();
            const QPointF pt = me->position();
            const int mw = std::max(320, m_engine->videoFormat().width);
            const int mh = std::max(180, m_engine->videoFormat().height);
            const QRectF stageRect = sceneStageRect();

            int selRow = ui->listSubLayers->currentRow();
            if (selRow >= 0 && selRow < static_cast<int>(m_workingLayers.size())) {
                const QRectF selRect = layerToWidgetRect(m_workingLayers[static_cast<size_t>(selRow)], stageRect, mw, mh);
                const int handleHit = hitTestSceneHandle(selRect, pt);
                if (handleHit >= 0) {
                    m_canvasDragMode = handleHit + 2;
                    m_canvasDragStartMouse = pt;
                    m_canvasDragStartLayer = m_workingLayers[static_cast<size_t>(selRow)];
                    m_canvasDragAspect = (m_canvasDragStartLayer.height > 1.0f)
                                             ? (static_cast<double>(m_canvasDragStartLayer.width) /
                                                static_cast<double>(m_canvasDragStartLayer.height))
                                             : std::max(0.05, m_selectedLayerAspect);
                    if (ui->chkLayerLockAspect->isChecked()) {
                        m_canvasDragAspect = std::max(0.05, resolveNativeLayerAspect(m_canvasDragStartLayer));
                    }
                    m_snapActiveX = false;
                    m_snapActiveY = false;
                    setSceneViewportCursor(cursorForHandle(handleHit));
                    requestSceneCanvasRepaint();
                    return true;
                }
            }

            const int hitLayer = hitTestSceneLayer(pt, stageRect, mw, mh);
            if (hitLayer >= 0) {
                if (hitLayer != selRow) {
                    ui->listSubLayers->setCurrentRow(hitLayer);
                    selRow = hitLayer;
                }
                m_canvasDragMode = 1; // Move
                m_canvasDragStartMouse = pt;
                m_canvasDragStartLayer = m_workingLayers[static_cast<size_t>(selRow)];
                m_snapActiveX = false;
                m_snapActiveY = false;
                setSceneViewportCursor(Qt::SizeAllCursor);
                requestSceneCanvasRepaint();
                return true;
            }
            return true;
        }
        case QEvent::MouseMove: {
            auto *me = static_cast<QMouseEvent *>(event);
            const QPointF pt = me->position();
            if (m_canvasDragMode == 0) {
                updateSceneOverlayCursor(pt);
                return true;
            }

            const int selRow = ui->listSubLayers->currentRow();
            if (!m_engine || selRow < 0 || selRow >= static_cast<int>(m_workingLayers.size())) {
                m_canvasDragMode = 0;
                return true;
            }

            const int mw = std::max(320, m_engine->videoFormat().width);
            const int mh = std::max(180, m_engine->videoFormat().height);
            const QRectF stageRect = sceneStageRect();
            const double scaleX = static_cast<double>(mw) / std::max(1.0, stageRect.width());
            const double scaleY = static_cast<double>(mh) / std::max(1.0, stageRect.height());
            const float dx = static_cast<float>((pt.x() - m_canvasDragStartMouse.x()) * scaleX);
            const float dy = static_cast<float>((pt.y() - m_canvasDragStartMouse.y()) * scaleY);
            const bool allowSnap = !(me->modifiers() & Qt::AltModifier);
            const float snapTolX = static_cast<float>(7.0 * scaleX);
            const float snapTolY = static_cast<float>(7.0 * scaleY);

            m_snapActiveX = false;
            m_snapActiveY = false;
            auto &sl = m_workingLayers[static_cast<size_t>(selRow)];

            if (m_canvasDragMode == 1) {
                float nx = m_canvasDragStartLayer.posX + dx;
                float ny = m_canvasDragStartLayer.posY + dy;
                const float w = m_canvasDragStartLayer.width;
                const float h = m_canvasDragStartLayer.height;

                if (allowSnap) {
                    const std::array<std::pair<float, float>, 3> xTargets = {{
                        {0.0f, 0.0f},
                        {mw * 0.5f - w * 0.5f, mw * 0.5f},
                        {static_cast<float>(mw) - w, static_cast<float>(mw)}
                    }};
                    float bestDx = snapTolX + 1.0f;
                    for (const auto &t : xTargets) {
                        const float d = std::abs(nx - t.first);
                        if (d < bestDx && d <= snapTolX) {
                            bestDx = d;
                            nx = t.first;
                            m_snapActiveX = true;
                            m_snapCanvasX = t.second;
                        }
                    }

                    const std::array<std::pair<float, float>, 3> yTargets = {{
                        {0.0f, 0.0f},
                        {mh * 0.5f - h * 0.5f, mh * 0.5f},
                        {static_cast<float>(mh) - h, static_cast<float>(mh)}
                    }};
                    float bestDy = snapTolY + 1.0f;
                    for (const auto &t : yTargets) {
                        const float d = std::abs(ny - t.first);
                        if (d < bestDy && d <= snapTolY) {
                            bestDy = d;
                            ny = t.first;
                            m_snapActiveY = true;
                            m_snapCanvasY = t.second;
                        }
                    }
                }

                sl.posX = std::clamp(std::round(nx), -static_cast<float>(mw), static_cast<float>(mw * 2));
                sl.posY = std::clamp(std::round(ny), -static_cast<float>(mh), static_cast<float>(mh * 2));
            } else {
                const int handle = m_canvasDragMode - 2;
                const float startL = m_canvasDragStartLayer.posX;
                const float startT = m_canvasDragStartLayer.posY;
                const float startR = startL + m_canvasDragStartLayer.width;
                const float startB = startT + m_canvasDragStartLayer.height;
                const float startCx = startL + m_canvasDragStartLayer.width * 0.5f;
                const float startCy = startT + m_canvasDragStartLayer.height * 0.5f;

                float newL = startL;
                float newR = startR;
                float newT = startT;
                float newB = startB;

                const bool moveLeft = (handle == HandleTL || handle == HandleL || handle == HandleBL);
                const bool moveRight = (handle == HandleTR || handle == HandleR || handle == HandleBR);
                const bool moveTop = (handle == HandleTL || handle == HandleT || handle == HandleTR);
                const bool moveBottom = (handle == HandleBL || handle == HandleB || handle == HandleBR);

                if (moveLeft) {
                    newL = std::min(startR - 32.0f, startL + dx);
                    if (allowSnap && std::abs(newL) <= snapTolX) {
                        newL = 0.0f;
                        m_snapActiveX = true;
                        m_snapCanvasX = 0.0f;
                    }
                }
                if (moveRight) {
                    newR = std::max(startL + 32.0f, startR + dx);
                    if (allowSnap && std::abs(newR - mw) <= snapTolX) {
                        newR = static_cast<float>(mw);
                        m_snapActiveX = true;
                        m_snapCanvasX = static_cast<float>(mw);
                    }
                }
                if (moveTop) {
                    newT = std::min(startB - 32.0f, startT + dy);
                    if (allowSnap && std::abs(newT) <= snapTolY) {
                        newT = 0.0f;
                        m_snapActiveY = true;
                        m_snapCanvasY = 0.0f;
                    }
                }
                if (moveBottom) {
                    newB = std::max(startT + 32.0f, startB + dy);
                    if (allowSnap && std::abs(newB - mh) <= snapTolY) {
                        newB = static_cast<float>(mh);
                        m_snapActiveY = true;
                        m_snapCanvasY = static_cast<float>(mh);
                    }
                }

                const bool lockAr = (ui->chkLayerLockAspect->isChecked()) ^
                                    static_cast<bool>(me->modifiers() & Qt::ShiftModifier);
                const double ar = std::max(0.05, m_canvasDragAspect);

                float finalW = std::clamp(newR - newL, 32.0f, 3840.0f);
                float finalH = std::clamp(newB - newT, 32.0f, 2160.0f);
                float finalX = newL;
                float finalY = newT;

                if (lockAr) {
                    if (handle == HandleL || handle == HandleR) {
                        finalH = std::clamp(static_cast<float>(finalW / ar), 32.0f, 2160.0f);
                        finalW = std::clamp(static_cast<float>(finalH * ar), 32.0f, 3840.0f);
                        finalX = (handle == HandleL) ? (startR - finalW) : startL;
                        finalY = startCy - finalH * 0.5f;
                    } else if (handle == HandleT || handle == HandleB) {
                        finalW = std::clamp(static_cast<float>(finalH * ar), 32.0f, 3840.0f);
                        finalH = std::clamp(static_cast<float>(finalW / ar), 32.0f, 2160.0f);
                        finalX = startCx - finalW * 0.5f;
                        finalY = (handle == HandleT) ? (startB - finalH) : startT;
                    } else {
                        const double wFromH = finalH * ar;
                        if (std::abs(dx) >= std::abs(dy * ar)) {
                            finalH = std::clamp(static_cast<float>(finalW / ar), 32.0f, 2160.0f);
                            finalW = std::clamp(static_cast<float>(finalH * ar), 32.0f, 3840.0f);
                        } else {
                            finalW = std::clamp(static_cast<float>(wFromH), 32.0f, 3840.0f);
                            finalH = std::clamp(static_cast<float>(finalW / ar), 32.0f, 2160.0f);
                        }
                        finalX = moveLeft ? (startR - finalW) : startL;
                        finalY = moveTop ? (startB - finalH) : startT;
                    }
                }

                sl.posX = std::clamp(std::round(finalX), -1920.0f, 3840.0f);
                sl.posY = std::clamp(std::round(finalY), -1080.0f, 2160.0f);
                sl.width = std::clamp(std::round(finalW), 32.0f, 3840.0f);
                sl.height = std::clamp(std::round(finalH), 32.0f, 2160.0f);
            }

            syncControlsAndListForLayer(selRow);
            applyWorkingLayers(0);
            return true;
        }
        case QEvent::MouseButtonRelease: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() == Qt::LeftButton && m_canvasDragMode != 0) {
                m_canvasDragMode = 0;
                m_snapActiveX = false;
                m_snapActiveY = false;
                updateSceneOverlayCursor(me->position());
                requestSceneCanvasRepaint();
                return true;
            }
            return false;
        }
        case QEvent::Wheel: {
            auto *we = static_cast<QWheelEvent *>(event);
            const int selRow = ui->listSubLayers->currentRow();
            if (!m_engine || selRow < 0 || selRow >= static_cast<int>(m_workingLayers.size()))
                return false;

            const int deltaY = we->angleDelta().y();
            if (deltaY == 0)
                return false;

            auto &sl = m_workingLayers[static_cast<size_t>(selRow)];
            const bool fine = (we->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier));
            const float step = fine ? 0.015f : 0.05f;
            const float factor = (deltaY > 0) ? (1.0f + step) : (1.0f - step);

            const float cx = sl.posX + sl.width * 0.5f;
            const float cy = sl.posY + sl.height * 0.5f;
            const double ar = (sl.height > 1.0f) ? (static_cast<double>(sl.width) / static_cast<double>(sl.height)) : 16.0 / 9.0;

            float newW = std::clamp(std::round(sl.width * factor), 32.0f, 3840.0f);
            float newH = ui->chkLayerLockAspect->isChecked()
                             ? std::clamp(static_cast<float>(std::round(newW / std::max(0.05, ar))), 32.0f, 2160.0f)
                             : std::clamp(std::round(sl.height * factor), 32.0f, 2160.0f);
            if (ui->chkLayerLockAspect->isChecked()) {
                newW = std::clamp(static_cast<float>(std::round(newH * std::max(0.05, ar))), 32.0f, 3840.0f);
            }

            sl.width = newW;
            sl.height = newH;
            sl.posX = std::clamp(std::round(cx - newW * 0.5f), -1920.0f, 3840.0f);
            sl.posY = std::clamp(std::round(cy - newH * 0.5f), -1080.0f, 2160.0f);

            syncControlsAndListForLayer(selRow);
            applyWorkingLayers(0);
            we->accept();
            return true;
        }
        case QEvent::KeyPress: {
            auto *ke = static_cast<QKeyEvent *>(event);
            const int selRow = ui->listSubLayers->currentRow();
            if (selRow < 0 || selRow >= static_cast<int>(m_workingLayers.size()))
                return false;

            const float step = (ke->modifiers() & Qt::ShiftModifier) ? 10.0f : 1.0f;
            auto &sl = m_workingLayers[static_cast<size_t>(selRow)];
            switch (ke->key()) {
            case Qt::Key_Left:
                sl.posX = std::clamp(sl.posX - step, -1920.0f, 3840.0f);
                break;
            case Qt::Key_Right:
                sl.posX = std::clamp(sl.posX + step, -1920.0f, 3840.0f);
                break;
            case Qt::Key_Up:
                sl.posY = std::clamp(sl.posY - step, -1080.0f, 2160.0f);
                break;
            case Qt::Key_Down:
                sl.posY = std::clamp(sl.posY + step, -1080.0f, 2160.0f);
                break;
            case Qt::Key_Delete:
            case Qt::Key_Backspace:
                onRemoveSubLayer();
                return true;
            default:
                return false;
            }
            syncControlsAndListForLayer(selRow);
            applyWorkingLayers(0);
            return true;
        }
        default:
            break;
        }
    }

    if (watched == ui->ovPreviewCanvas && ui->ovPreviewCanvas != nullptr) {
        if (event->type() == QEvent::Paint) {
            paintOverlayPreviewCanvas(ui->ovPreviewCanvas);
            return true;
        }
        if (!m_strip || !m_strip->supportsOverlayTransform())
            return false;

        const QRectF stageRect = ovStageRect();
        const videoProps mvp = m_engine ? getVideoProps(m_engine->videoFormat().setVideoFormat) : videoProps{1920, 1080};
        const float mw = mvp.width > 0 ? static_cast<float>(mvp.width) : 1920.0f;
        const float mh = mvp.height > 0 ? static_cast<float>(mvp.height) : 1080.0f;

        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() != Qt::LeftButton)
                return false;
            const QPointF pt = me->position();
            const OverlayTransform &ot = m_strip->overlayTransform();
            const QRectF r = ovTransformToWidgetRect(ot, stageRect);
            const int corner = hitTestOvCorner(r, pt);
            if (corner >= 0) {
                m_ovDragMode = corner + 2;
            } else if (r.contains(pt)) {
                m_ovDragMode = 1;
            } else {
                m_ovDragMode = 0;
                return false;
            }
            m_ovDragStartMouse = pt;
            m_ovDragStartTransform = ot;
            ui->ovPreviewCanvas->setCursor(m_ovDragMode == 1 ? Qt::ClosedHandCursor
                                                             : ((m_ovDragMode == 2 || m_ovDragMode == 4) ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor));
            return true;
        }
        case QEvent::MouseMove: {
            auto *me = static_cast<QMouseEvent *>(event);
            const QPointF pt = me->position();
            if (m_ovDragMode == 0) {
                const QRectF r = ovTransformToWidgetRect(m_strip->overlayTransform(), stageRect);
                const int corner = hitTestOvCorner(r, pt);
                if (corner == 0 || corner == 2) {
                    ui->ovPreviewCanvas->setCursor(Qt::SizeFDiagCursor);
                } else if (corner == 1 || corner == 3) {
                    ui->ovPreviewCanvas->setCursor(Qt::SizeBDiagCursor);
                } else if (r.contains(pt)) {
                    ui->ovPreviewCanvas->setCursor(Qt::OpenHandCursor);
                } else {
                    ui->ovPreviewCanvas->setCursor(Qt::ArrowCursor);
                }
                return false;
            }

            const double sw = std::max(1.0, stageRect.width());
            const double sh = std::max(1.0, stageRect.height());
            const float dx = static_cast<float>((pt.x() - m_ovDragStartMouse.x()) / sw);
            const float dy = static_cast<float>((pt.y() - m_ovDragStartMouse.y()) / sh);
            const float minW = 32.0f / mw;
            const float minH = 32.0f / mh;

            OverlayTransform ot = m_ovDragStartTransform;
            if (m_ovDragMode == 1) {
                ot.posX = std::clamp(m_ovDragStartTransform.posX + dx, 0.0f, std::max(0.0f, 1.0f - ot.width));
                ot.posY = std::clamp(m_ovDragStartTransform.posY + dy, 0.0f, std::max(0.0f, 1.0f - ot.height));
            } else {
                float x1 = m_ovDragStartTransform.posX;
                float y1 = m_ovDragStartTransform.posY;
                float x2 = x1 + m_ovDragStartTransform.width;
                float y2 = y1 + m_ovDragStartTransform.height;
                if (m_ovDragMode == 2 || m_ovDragMode == 5) {
                    x1 = std::clamp(x1 + dx, 0.0f, x2 - minW);
                } else {
                    x2 = std::clamp(x2 + dx, x1 + minW, 1.0f);
                }
                if (m_ovDragMode == 2 || m_ovDragMode == 3) {
                    y1 = std::clamp(y1 + dy, 0.0f, y2 - minH);
                } else {
                    y2 = std::clamp(y2 + dy, y1 + minH, 1.0f);
                }
                ot.posX = x1;
                ot.posY = y1;
                ot.width = x2 - x1;
                ot.height = y2 - y1;
            }

            m_loadingUi = true;
            ui->spinOvPosX->setValue(std::clamp(static_cast<int>(std::round(ot.posX * mw)), 0, static_cast<int>(mw)));
            ui->spinOvPosY->setValue(std::clamp(static_cast<int>(std::round(ot.posY * mh)), 0, static_cast<int>(mh)));
            ui->spinOvWidth->setValue(std::clamp(static_cast<int>(std::round(ot.width * mw)), 16, static_cast<int>(mw)));
            ui->spinOvHeight->setValue(std::clamp(static_cast<int>(std::round(ot.height * mh)), 16, static_cast<int>(mh)));
            m_loadingUi = false;

            onOverlayTransformEdited();
            return true;
        }
        case QEvent::MouseButtonRelease: {
            if (m_ovDragMode != 0) {
                m_ovDragMode = 0;
                ui->ovPreviewCanvas->setCursor(Qt::OpenHandCursor);
                return true;
            }
            return false;
        }
        case QEvent::Leave: {
            if (m_ovDragMode == 0) {
                ui->ovPreviewCanvas->setCursor(Qt::ArrowCursor);
            }
            return false;
        }
        default:
            break;
        }
    }

    return QDialog::eventFilter(watched, event);
}

void ChannelSettingsDialog::onOverlayTransformEdited() {
    if (m_loadingUi || !m_strip || !m_strip->supportsOverlayTransform())
        return;

    const videoProps mvp = m_engine ? getVideoProps(m_engine->videoFormat().setVideoFormat) : videoProps{1920, 1080};
    const float mw = mvp.width > 0 ? static_cast<float>(mvp.width) : 1920.0f;
    const float mh = mvp.height > 0 ? static_cast<float>(mvp.height) : 1080.0f;

    OverlayTransform ot;
    ot.posX = std::clamp(static_cast<float>(ui->spinOvPosX->value()) / mw, 0.0f, 1.0f);
    ot.posY = std::clamp(static_cast<float>(ui->spinOvPosY->value()) / mh, 0.0f, 1.0f);
    ot.width = std::clamp(static_cast<float>(ui->spinOvWidth->value()) / mw, 0.02f, 1.0f);
    ot.height = std::clamp(static_cast<float>(ui->spinOvHeight->value()) / mh, 0.02f, 1.0f);
    ot.cropLeft = std::clamp(static_cast<float>(ui->spinOvCropL->value()) / 100.0f, 0.0f, 0.9f);
    ot.cropTop = std::clamp(static_cast<float>(ui->spinOvCropT->value()) / 100.0f, 0.0f, 0.9f);
    ot.cropRight = std::clamp(static_cast<float>(ui->spinOvCropR->value()) / 100.0f, 0.0f, 0.9f);
    ot.cropBottom = std::clamp(static_cast<float>(ui->spinOvCropB->value()) / 100.0f, 0.0f, 0.9f);
    ot.borderRadius = std::clamp(ui->spinOvRadius->value(), 0, 50);
    ot.borderSize = std::clamp(ui->spinOvBorderWidth->value(), 0, 30);
    ot.borderColor = m_overlayBorderColor;

    m_strip->setOverlayTransform(ot);
    if (m_engine) {
        m_engine->syncAllOutputs(false);
    }
    if (ui->ovPreviewCanvas) {
        ui->ovPreviewCanvas->update();
    }
    emit channelModified();
}

void ChannelSettingsDialog::applyOverlayPreset(float nx, float ny, float nw, float nh) {
    if (!m_strip || !m_strip->supportsOverlayTransform())
        return;

    const videoProps mvp = m_engine ? getVideoProps(m_engine->videoFormat().setVideoFormat) : videoProps{1920, 1080};
    const int mw = mvp.width > 0 ? mvp.width : 1920;
    const int mh = mvp.height > 0 ? mvp.height : 1080;

    m_loadingUi = true;
    ui->spinOvPosX->setValue(static_cast<int>(std::round(nx * mw)));
    ui->spinOvPosY->setValue(static_cast<int>(std::round(ny * mh)));
    ui->spinOvWidth->setValue(static_cast<int>(std::round(nw * mw)));
    ui->spinOvHeight->setValue(static_cast<int>(std::round(nh * mh)));
    m_loadingUi = false;

    onOverlayTransformEdited();
}

void ChannelSettingsDialog::onPickOverlayBorderColor() {
    if (!m_strip || !m_strip->supportsOverlayTransform())
        return;
    const QColor picked = QColorDialog::getColor(QColor(m_overlayBorderColor), this, tr("Select Overlay Border Color"));
    if (!picked.isValid())
        return;
    m_overlayBorderColor = picked.name(QColor::HexRgb);
    const QColor fg = (picked.lightness() > 140) ? Qt::black : Qt::white;
    ui->btnOvBorderColor->setText(m_overlayBorderColor.toUpper());
    ui->btnOvBorderColor->setStyleSheet(QString("background-color: %1; color: %2; font-weight: bold;").arg(m_overlayBorderColor, fg.name()));
    onOverlayTransformEdited();
}

QRectF ChannelSettingsDialog::ovStageRect() const {
    if (!ui->ovPreviewCanvas)
        return QRectF(0.0, 0.0, 320.0, 180.0);

    const videoProps mvp = m_engine ? getVideoProps(m_engine->videoFormat().setVideoFormat) : videoProps{1920, 1080};
    const double canvasAspect = (mvp.width > 0 && mvp.height > 0)
                                    ? (static_cast<double>(mvp.width) / static_cast<double>(mvp.height))
                                    : (16.0 / 9.0);
    const double viewW = std::max(1, ui->ovPreviewCanvas->width());
    const double viewH = std::max(1, ui->ovPreviewCanvas->height());

    double stageW = viewW;
    double stageH = viewH;
    if ((viewW / viewH) > canvasAspect) {
        stageW = viewH * canvasAspect;
    } else {
        stageH = viewW / canvasAspect;
    }
    return QRectF((viewW - stageW) * 0.5, (viewH - stageH) * 0.5, stageW, stageH);
}

QRectF ChannelSettingsDialog::ovTransformToWidgetRect(const OverlayTransform &ot, const QRectF &stageRect) const {
    return QRectF(stageRect.left() + static_cast<double>(ot.posX) * stageRect.width(),
                  stageRect.top() + static_cast<double>(ot.posY) * stageRect.height(),
                  static_cast<double>(ot.width) * stageRect.width(),
                  static_cast<double>(ot.height) * stageRect.height());
}

int ChannelSettingsDialog::hitTestOvCorner(const QRectF &r, const QPointF &pt) const {
    const std::array<QPointF, 4> corners = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    constexpr double kHitRadiusSq = 100.0;
    int best = -1;
    double bestSq = kHitRadiusSq;
    for (int i = 0; i < 4; ++i) {
        const double dx = pt.x() - corners[static_cast<size_t>(i)].x();
        const double dy = pt.y() - corners[static_cast<size_t>(i)].y();
        const double d2 = dx * dx + dy * dy;
        if (d2 <= bestSq) {
            bestSq = d2;
            best = i;
        }
    }
    return best;
}

void ChannelSettingsDialog::paintOverlayPreviewCanvas(QWidget *viewport) {
    QPainter p(viewport);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRect fullRect = viewport->rect();
    const QRectF stageRect = ovStageRect();
    const QRect stageI = stageRect.toAlignedRect();

    p.fillRect(fullRect, QColor(7, 10, 18));

    p.save();
    p.setClipRect(stageRect);
    constexpr int kCell = 14;
    const QColor cellDark(14, 20, 32);
    const QColor cellLight(24, 33, 50);
    for (int y = stageI.top(); y < stageI.bottom(); y += kCell) {
        const int cy = (y - stageI.top()) / kCell;
        for (int x = stageI.left(); x < stageI.right(); x += kCell) {
            const int cx = (x - stageI.left()) / kCell;
            p.fillRect(QRect(x, y, kCell, kCell), ((cx + cy) % 2 == 0) ? cellLight : cellDark);
        }
    }

    const QRectF actionSafe(stageRect.left() + stageRect.width() * 0.05,
                            stageRect.top() + stageRect.height() * 0.05,
                            stageRect.width() * 0.90,
                            stageRect.height() * 0.90);
    p.setPen(QPen(QColor(148, 163, 184, 55), 1.0, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(actionSafe);

    p.setPen(QPen(QColor(255, 255, 255, 55), 1.0));
    const double midX = stageRect.center().x();
    const double midY = stageRect.center().y();
    p.drawLine(QPointF(midX, stageRect.top()), QPointF(midX, stageRect.top() + 8.0));
    p.drawLine(QPointF(midX, stageRect.bottom() - 8.0), QPointF(midX, stageRect.bottom()));
    p.drawLine(QPointF(stageRect.left(), midY), QPointF(stageRect.left() + 8.0, midY));
    p.drawLine(QPointF(stageRect.right() - 8.0, midY), QPointF(stageRect.right(), midY));

    if (m_strip && m_strip->supportsOverlayTransform()) {
        const OverlayTransform &ot = m_strip->overlayTransform();
        const QRectF r = ovTransformToWidgetRect(ot, stageRect);
        const double radiusPx = std::min(r.width(), r.height()) * 0.5 *
                                (static_cast<double>(std::clamp(ot.borderRadius, 0, 50)) / 50.0);

        QPainterPath clipPath;
        clipPath.addRoundedRect(r, radiusPx, radiusPx);

        p.save();
        p.setClipPath(clipPath);
        if (!m_ovFrameImage.isNull()) {
            const double fw = m_ovFrameImage.width();
            const double fh = m_ovFrameImage.height();
            const double cl = std::clamp(static_cast<double>(ot.cropLeft), 0.0, 0.9) * fw;
            const double cr = std::clamp(static_cast<double>(ot.cropRight), 0.0, 0.9) * fw;
            const double ct = std::clamp(static_cast<double>(ot.cropTop), 0.0, 0.9) * fh;
            const double cb = std::clamp(static_cast<double>(ot.cropBottom), 0.0, 0.9) * fh;
            const double sw = std::max(1.0, fw - cl - cr);
            const double sh = std::max(1.0, fh - ct - cb);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            if (m_ovFrameFlipped) {
                const QRectF srcRect(cl, cb, sw, sh);
                p.save();
                p.translate(r.left(), r.bottom());
                p.scale(1.0, -1.0);
                p.drawImage(QRectF(0.0, 0.0, r.width(), r.height()), m_ovFrameImage, srcRect);
                p.restore();
            } else {
                const QRectF srcRect(cl, ct, sw, sh);
                p.drawImage(r, m_ovFrameImage, srcRect);
            }
        } else {
            p.fillRect(r, QColor(30, 58, 138, 175));
            p.setPen(QColor(226, 232, 240));
            p.drawText(r.adjusted(6.0, 4.0, -6.0, -4.0), Qt::AlignCenter, m_strip->name());
        }
        p.restore();

        if (ot.borderSize > 0) {
            const videoProps mvp = m_engine ? getVideoProps(m_engine->videoFormat().setVideoFormat) : videoProps{1920, 1080};
            const double mw = mvp.width > 0 ? static_cast<double>(mvp.width) : 1920.0;
            const double bw = std::max(1.0, static_cast<double>(ot.borderSize) * (stageRect.width() / mw));
            QColor bc(ot.borderColor);
            if (!bc.isValid())
                bc = Qt::white;
            p.setPen(QPen(bc, bw));
            p.setBrush(Qt::NoBrush);
            p.drawPath(clipPath);
        }

        p.setPen(QPen(QColor(56, 189, 248, 220), 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);

        const std::array<QPointF, 4> corners = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
        p.setPen(QPen(QColor(15, 23, 42), 1.0));
        p.setBrush(QColor(56, 189, 248));
        for (const QPointF &c : corners) {
            p.drawRect(QRectF(c.x() - 4.0, c.y() - 4.0, 8.0, 8.0));
        }

        const videoProps mvp = m_engine ? getVideoProps(m_engine->videoFormat().setVideoFormat) : videoProps{1920, 1080};
        const int mw = mvp.width > 0 ? mvp.width : 1920;
        const int mh = mvp.height > 0 ? mvp.height : 1080;
        const QString badge = QString("%1x%2 @ %3,%4")
                                  .arg(static_cast<int>(std::round(ot.width * mw)))
                                  .arg(static_cast<int>(std::round(ot.height * mh)))
                                  .arg(static_cast<int>(std::round(ot.posX * mw)))
                                  .arg(static_cast<int>(std::round(ot.posY * mh)));
        QFont f = p.font();
        f.setPointSize(8);
        f.setBold(true);
        p.setFont(f);
        const QFontMetrics fm(f);
        const QRectF pill(stageRect.left() + 8.0, stageRect.top() + 8.0, fm.horizontalAdvance(badge) + 14.0, 18.0);
        p.setPen(QPen(QColor(56, 189, 248, 160), 1.0));
        p.setBrush(QColor(15, 23, 42, 210));
        p.drawRoundedRect(pill, 4.0, 4.0);
        p.setPen(QColor(224, 242, 254));
        p.drawText(pill, Qt::AlignCenter, badge);
    }

    p.restore();

    p.setPen(QPen(QColor(71, 85, 105, 210), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(stageRect.adjusted(0.5, 0.5, -0.5, -0.5));
}
