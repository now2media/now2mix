#include "ChannelSettingsDialog.h"
#include "AddInputDialog.h"
#include "AudioSettingsDialog.h"
#include "BroadcastEngine.h"
#include "LColor.h"
#include "ui_ChannelSettingsDialog.h"

#include <QColorDialog>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QMenu>
#include <QPixmap>
#include <QSlider>
#include <QSpinBox>
#include <QWidgetAction>
#include <algorithm>
#include <cmath>
#include <functional>

ChannelSettingsDialog::ChannelSettingsDialog(BroadcastEngine *engine, ChannelStrip *strip, QWidget *parent)
    : QDialog(parent),
      ui(new Ui::ChannelSettingsDialog),
      m_engine(engine),
      m_strip(strip) {
    ui->setupUi(this);

    if (m_strip) {
        setWindowTitle(tr("Input Settings - %1").arg(m_strip->name()));
    }

    connect(ui->listSections, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < ui->stackedSections->count()) {
            ui->stackedSections->setCurrentIndex(row);
        }
    });

    connect(ui->buttonBox, &QDialogButtonBox::rejected, this, &QDialog::accept);
    connect(ui->buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);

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

    // GFX Editor page
    connect(ui->btnLoadGfxFile, &QPushButton::clicked, this, &ChannelSettingsDialog::onLoadGfxFileClicked);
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
    connect(ui->btnPresetPipBR, &QPushButton::clicked, this, [this]() { applyQuickRect(0.64f, 0.62f, 0.33f, 0.33f); });
    connect(ui->btnPresetPipBL, &QPushButton::clicked, this, [this]() { applyQuickRect(0.03f, 0.62f, 0.33f, 0.33f); });
    connect(ui->btnPresetPipTR, &QPushButton::clicked, this, [this]() { applyQuickRect(0.64f, 0.05f, 0.33f, 0.33f); });
    connect(ui->btnPresetPipTL, &QPushButton::clicked, this, [this]() { applyQuickRect(0.03f, 0.05f, 0.33f, 0.33f); });
    connect(ui->btnPresetSplitLeft, &QPushButton::clicked, this, [this]() { applyQuickRect(0.02f, 0.15f, 0.47f, 0.70f); });
    connect(ui->btnPresetSplitRight, &QPushButton::clicked, this, [this]() { applyQuickRect(0.51f, 0.15f, 0.47f, 0.70f); });

    // Color & LUT
    connect(ui->chkColorEnabled, &QCheckBox::toggled, this, &ChannelSettingsDialog::onApplyColorSliders);
    auto autoEnableAndApplyColor = [this]() {
        if (m_loadingUi)
            return;
        if (!ui->chkColorEnabled->isChecked()) {
            ui->chkColorEnabled->blockSignals(true);
            ui->chkColorEnabled->setChecked(true);
            ui->chkColorEnabled->blockSignals(false);
        }
        onApplyColorSliders();
    };
    bindSliderSpinPair(ui->sliderBrightness, ui->spinBrightness, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderContrast, ui->spinContrast, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderSaturation, ui->spinSaturation, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderExposure, ui->spinExposure, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderTemp, ui->spinTemp, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderTint, ui->spinTint, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderHue, ui->spinHue, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderRed, ui->spinRed, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderGreen, ui->spinGreen, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderBlue, ui->spinBlue, autoEnableAndApplyColor);
    bindSliderSpinPair(ui->sliderLutMix, ui->spinLutMix, [this]() { onApplyColorSliders(); });

    connect(ui->comboColorPreset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_loadingUi || !m_strip)
            return;
        const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
        LColor *c = m_strip->ensureColorProcessor();
        if (!c)
            return;
        m_strip->setColorGradingEnabled(idx != 0 || ui->chkColorEnabled->isChecked());
        if (idx != 0)
            m_strip->setColorGradingEnabled(true);
        c->applyPreset(static_cast<LColor::Preset>(idx));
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
        c->setReferenceSource(on && ref ? ref->outputObject() : nullptr, on);
        syncColorPipelineAndNotify(prevActive);
        loadFromStrip();
    });

    // Chroma & luma key
    connect(ui->groupChromaKey, &QGroupBox::toggled, this, &ChannelSettingsDialog::onApplyChromaKey);
    connect(ui->btnPickKeyColor, &QPushButton::clicked, this, [this]() {
        const QColor c = QColorDialog::getColor(m_chromaColor, this, tr("Select Key Color"));
        if (c.isValid()) {
            m_chromaColor = c;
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
            tr("Video Files (*.mp4 *.mov *.mkv *.mxf *.webm *.avi *.ts *.mpg);;All Files (*.*)"));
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

    updateSectionVisibility();
    loadFromStrip();
    ui->listSections->setCurrentRow(SectionGeneral);
}

ChannelSettingsDialog::~ChannelSettingsDialog() {
    delete ui;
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
    if (prevActive != nowActive) {
        if (m_engine) {
            m_engine->notifyChannelOutputChanged(m_strip);
        }
        emit channelModified();
    }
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
    const bool hasTransFlags = m_strip->isMediaControllable() || isGfx;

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

    ui->groupVtpTier->setVisible(isVtp);
    ui->groupMatteColor->setVisible(isMatte);
    ui->groupTransitionFlags->setVisible(hasTransFlags);
    ui->groupGeneralVideo->setVisible(m_strip->supportsMirror() && !isAudioOnly && m_strip->type() != InputType::MatteBars);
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
        m_chromaColor = QColor::fromRgbF(std::clamp(cr, 0.0f, 1.0f),
                                         std::clamp(cg, 0.0f, 1.0f),
                                         std::clamp(cb, 0.0f, 1.0f));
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

    m_workingLayers = m_strip->subLayers();
    refreshSubLayerList();
    updateBorderColorButtons();
    refreshGfxPanel();
    refreshPlaylistEditor();

    m_loadingUi = false;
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
        tr("GFX Sequences (*.gfxs *.n2gfxs);;All Files (*.*)"));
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
        tr("Images (*.png *.jpg *.jpeg *.webp *.bmp *.svg *.tga);;All Files (*.*)"));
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
        if (newSpec.name.trimmed().isEmpty())
            newSpec.name = m_strip->name();
        m_engine->changeChannelSource(m_strip->id(), newSpec);
        updateSectionVisibility();
        loadFromStrip();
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
        const QString fg = (c.lightness() > 140) ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
        ui->btnLayerBorderColor->setStyleSheet(
            QString("background-color: %1; color: %2; font-weight: bold;").arg(hex, fg));
    } else {
        ui->btnLayerBorderColor->setStyleSheet(QString());
    }
}

void ChannelSettingsDialog::updateKeyColorButton() {
    const QString fg = (m_chromaColor.lightness() > 140) ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
    ui->btnPickKeyColor->setStyleSheet(
        QString("background-color: %1; color: %2; font-weight: bold;").arg(m_chromaColor.name(), fg));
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
    ChannelStrip *src = m_engine ? m_engine->findChannel(sl.sourceChannelId) : nullptr;
    return src ? src->name() : sl.sourceChannelId;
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
        updateBorderColorButtons();
    }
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
    case InputType::MixerScene:
        return QStringLiteral(":/icons/layers.svg");
    case InputType::MatteBars:
    default:
        return QStringLiteral(":/icons/settings.svg");
    }
}

void ChannelSettingsDialog::onAddSubLayer() {
    if (!m_strip || !m_strip->isScene() || !m_engine || m_workingLayers.size() >= 10)
        return;

    QMenu menu(this);
    menu.setMinimumWidth(std::max(ui->btnAddSubLayer->width() + 90, 270));
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background-color: #0f172a; border: 2px solid #3b82f6; border-radius: 6px; padding: 6px; color: #f1f5f9; }"
        "QMenu::item { padding: 7px 14px 7px 10px; border-radius: 4px; font-weight: bold; }"
        "QMenu::item:selected { background-color: #2563eb; color: #ffffff; }"
        "QMenu::item:disabled { color: #64748b; background: transparent; }"
        "QMenu::separator { height: 1px; background: #1e3a8a; margin: 4px 2px; }"));

    auto *hdrAct = new QWidgetAction(&menu);
    auto *hdrLbl = new QLabel(tr("SELECT INPUT TO ADD AS LAYER"), &menu);
    hdrLbl->setStyleSheet(QStringLiteral(
        "background-color: #1e293b; color: #93c5fd; font-size: 10px; font-weight: bold;"
        " padding: 5px 10px; border-radius: 3px; margin-bottom: 3px;"));
    hdrAct->setDefaultWidget(hdrLbl);
    menu.addAction(hdrAct);

    int addedCount = 0;
    for (const auto &ch : m_engine->channels()) {
        if (ch.get() != m_strip && ch->type() != InputType::AudioInput) {
            QAction *act = menu.addAction(
                QIcon(channelTypeSvgIconPath(ch->type())),
                QString("+  %1   [%2]").arg(ch->name(), ch->typeBadgeText()));
            act->setData(ch->id());
            ++addedCount;
        }
    }
    if (addedCount == 0) {
        QAction *emptyAct = menu.addAction(tr("No available video inputs"));
        emptyAct->setEnabled(false);
        menu.exec(ui->btnAddSubLayer->mapToGlobal(QPoint(0, ui->btnAddSubLayer->height() + 4)));
        return;
    }

    QAction *chosen = menu.exec(ui->btnAddSubLayer->mapToGlobal(QPoint(0, ui->btnAddSubLayer->height() + 4)));
    if (!chosen)
        return;
    const QString srcId = chosen->data().toString();
    if (srcId.isEmpty())
        return;

    const int mw = std::max(320, m_engine->videoFormat().width);
    const int mh = std::max(180, m_engine->videoFormat().height);
    ChannelStrip *srcStrip = m_engine->findChannel(srcId);
    const bool firstIsBackground = m_workingLayers.empty();

    SceneSubLayer sl;
    sl.layerId = nextSubLayerId();
    sl.sourceChannelId = srcId;
    if (srcStrip && srcStrip->isImage() && !srcStrip->spec().filePath.isEmpty()) {
        sl.borderSize = 0;
        computeInitialImageLayerRect(srcStrip->spec().filePath, mw, mh, firstIsBackground,
                                     sl.posX, sl.posY, sl.width, sl.height);
    } else if (firstIsBackground || (srcStrip && srcStrip->isGfx())) {
        sl.posX = 0.0f;
        sl.posY = 0.0f;
        sl.width = static_cast<float>(mw);
        sl.height = static_cast<float>(mh);
        sl.borderSize = 0;
    } else {
        sl.posX = std::round(mw * 0.64f);
        sl.posY = std::round(mh * 0.62f);
        sl.width = std::round(mw * 0.33f);
        sl.height = std::round(mh * 0.33f);
        sl.borderSize = 3;
    }
    sl.zIndex = static_cast<int>(m_workingLayers.size() + 1);
    m_workingLayers.push_back(sl);
    refreshSubLayerList();
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::onAddImageSubLayer() {
    if (!m_strip || !m_strip->isScene() || !m_engine || m_workingLayers.size() >= 10)
        return;

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Add Image Layer"),
        QString(),
        tr("Images (*.png *.webp *.jpg *.jpeg *.bmp *.tga *.gif);;All Files (*.*)"));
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
        m_workingLayers.erase(m_workingLayers.begin() + row);
        refreshSubLayerList();
        applyWorkingLayers(0);
    }
}

void ChannelSettingsDialog::onClearSubLayers() {
    m_workingLayers.clear();
    refreshSubLayerList();
    applyWorkingLayers(0);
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
    ui->groupLayerGeometry->setEnabled(valid);
    ui->groupLayerCrop->setEnabled(valid);
    ui->groupLayerBorder->setEnabled(valid);
    if (!valid) {
        updateBorderColorButtons();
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
    applyWorkingLayers(0);
}

void ChannelSettingsDialog::applyWorkingLayers(int animateDurationMs) {
    if (!m_strip || !m_engine)
        return;
    for (size_t i = 0; i < m_workingLayers.size(); ++i) {
        if (m_workingLayers[i].layerId.isEmpty())
            m_workingLayers[i].layerId = QString("sub_%1").arg(i + 1);
        m_workingLayers[i].zIndex = static_cast<int>(i + 1);
    }
    m_engine->applyChannelSubLayers(m_strip, m_workingLayers, animateDurationMs);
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
        c->reset();
    }
    m_strip->setColorGradingEnabled(false);
    syncColorPipelineAndNotify(prevActive);
    loadFromStrip();
}

void ChannelSettingsDialog::onLoadLut() {
    if (!m_strip || !m_strip->supportsColorAndKey())
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Load 3D LUT"), QString(), tr("Cube 3D LUT (*.cube);;All Files (*.*)"));
    if (path.isEmpty())
        return;

    const bool prevActive = (m_strip->colorProcessor() && m_strip->colorProcessor()->isEnabled());
    LColor *c = m_strip->ensureColorProcessor();
    if (c && c->loadLUT(path.toStdString())) {
        ui->editLutPath->setText(path);
        m_strip->setColorGradingEnabled(true);
        ui->chkColorEnabled->blockSignals(true);
        ui->chkColorEnabled->setChecked(true);
        ui->chkColorEnabled->blockSignals(false);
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
    c->setChromaKeyEnabled(enable);
    c->setChromaKeyColor(static_cast<float>(m_chromaColor.redF()),
                         static_cast<float>(m_chromaColor.greenF()),
                         static_cast<float>(m_chromaColor.blueF()));
    c->setChromaKeySimilarity(static_cast<float>(ui->spinChromaSimilarity->value()) / 100.0f);
    c->setChromaKeySmoothness(static_cast<float>(ui->spinChromaSmoothness->value()) / 100.0f);
    c->setChromaKeySpill(static_cast<float>(ui->spinChromaSpill->value()) / 100.0f);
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
    c->setLumaKeyEnabled(enable);
    const float lmin = static_cast<float>(ui->spinLumaMin->value()) / 100.0f;
    const float lmax = std::max(lmin + 0.01f, static_cast<float>(ui->spinLumaMax->value()) / 100.0f);
    c->setLumaKeyRange(lmin, lmax);
    c->setLumaKeySoftness(static_cast<float>(ui->spinLumaSoftness->value()) / 100.0f);
    c->setLumaKeyInvert(ui->chkLumaInvert->isChecked());
    syncColorPipelineAndNotify(prevActive);
}
