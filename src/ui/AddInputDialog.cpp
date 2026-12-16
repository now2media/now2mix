#include "AddInputDialog.h"
#include "LAudioSource.h"
#include "LLive.h"
#include "LReader.h"
#include "ui_AddInputDialog.h"

#include <QColorDialog>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QRandomGenerator>
#include <algorithm>
#include <thread>

namespace {

QIcon buildGfxCardIcon(const QString &previewPngPath) {
    constexpr int kThumbW = 168;
    constexpr int kThumbH = 95;
    QPixmap canvas(kThumbW, kThumbH);
    canvas.fill(QColor(9, 9, 11));

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    bool drewThumb = false;
    if (!previewPngPath.isEmpty() && QFileInfo::exists(previewPngPath)) {
        QPixmap src(previewPngPath);
        if (!src.isNull()) {
            const QPixmap scaled = src.scaled(kThumbW - 4, kThumbH - 4, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            const int x = (kThumbW - scaled.width()) / 2;
            const int y = (kThumbH - scaled.height()) / 2;
            painter.drawPixmap(x, y, scaled);
            drewThumb = true;
        }
    }

    if (!drewThumb) {
        const QPixmap fallback = QIcon(QStringLiteral(":/icons/gfx.svg")).pixmap(36, 36);
        painter.drawPixmap((kThumbW - fallback.width()) / 2, (kThumbH - fallback.height()) / 2, fallback);
    }

    painter.setPen(QColor(63, 63, 70));
    painter.drawRect(0, 0, kThumbW - 1, kThumbH - 1);
    painter.end();
    return QIcon(canvas);
}

QIcon buildCgCardIcon(const QImage &previewImg) {
    constexpr int kThumbW = 168;
    constexpr int kThumbH = 95;
    QPixmap canvas(kThumbW, kThumbH);
    canvas.fill(QColor(9, 13, 22));

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    if (!previewImg.isNull()) {
        const QImage scaled = previewImg.scaled(kThumbW - 4, kThumbH - 4, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        const int x = (kThumbW - scaled.width()) / 2;
        const int y = (kThumbH - scaled.height()) / 2;
        painter.drawImage(x, y, scaled);
    } else {
        const QPixmap fallback = QIcon(QStringLiteral(":/icons/edit.svg")).pixmap(34, 34);
        painter.drawPixmap((kThumbW - fallback.width()) / 2, (kThumbH - fallback.height()) / 2, fallback);
    }

    painter.setPen(QColor(56, 189, 248, 120));
    painter.drawRect(0, 0, kThumbW - 1, kThumbH - 1);
    painter.end();
    return QIcon(canvas);
}

int normalizeProbedChannels(int rawCh) {
    if (rawCh <= 0)
        return 0;
    if (rawCh <= 2)
        return 2;
    if (rawCh <= 4)
        return 4;
    if (rawCh <= 6)
        return 6;
    if (rawCh <= 8)
        return 8;
    return 16;
}

int probeMediaFileAudioChannels(const QString &filePath) {
    if (filePath.isEmpty())
        return -1;
    LReader reader;
    if (!reader.open(filePath.toStdString()))
        return -1;
    const int totalCh = reader.getAudioChannels();
    reader.close();
    return normalizeProbedChannels(totalCh);
}

int detectStreamProtoComboIndex(const QString &url, const QString &protoHint) {
    const QString u = url.trimmed();
    if (u.startsWith(QStringLiteral("srt://"), Qt::CaseInsensitive))
        return 0;
    if (u.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive) ||
        u.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive) ||
        u.startsWith(QStringLiteral("rtmpt://"), Qt::CaseInsensitive) ||
        u.startsWith(QStringLiteral("rtmpe://"), Qt::CaseInsensitive)) {
        return 1;
    }
    if (u.startsWith(QStringLiteral("rtsp://"), Qt::CaseInsensitive) ||
        u.startsWith(QStringLiteral("rtsps://"), Qt::CaseInsensitive)) {
        return 2;
    }
    if (u.startsWith(QStringLiteral("udp://"), Qt::CaseInsensitive) ||
        u.startsWith(QStringLiteral("rtp://"), Qt::CaseInsensitive)) {
        return 3;
    }
    if (u.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
        u.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive) ||
        u.endsWith(QStringLiteral(".m3u8"), Qt::CaseInsensitive)) {
        return 4;
    }

    const QString h = protoHint.trimmed().toLower();
    if (h == QLatin1String("rtmp") || h == QLatin1String("rtmps"))
        return 1;
    if (h == QLatin1String("rtsp"))
        return 2;
    if (h == QLatin1String("udp"))
        return 3;
    if (h == QLatin1String("http") || h == QLatin1String("https") || h == QLatin1String("hls"))
        return 4;
    return 0;
}

QString sanitizeStreamInputUrl(const QString &rawUrl) {
    QString u = rawUrl.trimmed();
    if (u.startsWith(QStringLiteral("rtmp://http://"), Qt::CaseInsensitive) ||
        u.startsWith(QStringLiteral("rtmp://https://"), Qt::CaseInsensitive)) {
        u.remove(0, 7);
    }
    return u;
}

} // namespace

AddInputDialog::AddInputDialog(QWidget *parent)
    : QDialog(parent),
      ui(new Ui::AddInputDialog) {
    ui->setupUi(this);

    ui->listCategories->setCurrentRow(0);
    connect(ui->listCategories, &QListWidget::currentRowChanged,
            this, &AddInputDialog::onCategoryChanged);

    // Video
    connect(ui->btnBrowseVideo, &QPushButton::clicked, this, &AddInputDialog::onBrowseVideo);

    // List
    connect(ui->btnAddListFiles, &QPushButton::clicked, this, &AddInputDialog::onAddListFiles);
    connect(ui->btnRemoveListFile, &QPushButton::clicked, this, &AddInputDialog::onRemoveListFile);
    connect(ui->btnMoveUpList, &QPushButton::clicked, this, &AddInputDialog::onMoveUpList);
    connect(ui->btnMoveDownList, &QPushButton::clicked, this, &AddInputDialog::onMoveDownList);
    connect(ui->btnShuffleList, &QPushButton::clicked, this, &AddInputDialog::onShuffleList);
    connect(ui->btnClearList, &QPushButton::clicked, ui->listPlaylistFiles, &QListWidget::clear);

    // Camera
    connect(ui->btnRefreshCam, &QPushButton::clicked, this, &AddInputDialog::populateCameraDevices);
    connect(ui->comboCamDevice, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AddInputDialog::onCamDeviceChanged);
    connect(ui->comboCamChannel, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AddInputDialog::onCamChannelChanged);

    // Network / VTP / NDI / Desktop
    connect(ui->comboNetMode, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AddInputDialog::onNetModeChanged);
    connect(ui->btnRefreshNet, &QPushButton::clicked, this, &AddInputDialog::populateNetworkSources);

    // Stream / SRT
    connect(ui->comboStreamProto, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AddInputDialog::onStreamProtoChanged);
    connect(ui->editStreamUrl, &QLineEdit::textChanged, this, [this](const QString &text) {
        const QString u = text.trimmed();
        const bool hasScheme = u.startsWith(QStringLiteral("srt://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("rtmpt://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("rtmpe://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("rtsp://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("rtsps://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("udp://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("rtp://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
                               u.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
        if (!hasScheme)
            return;
        const int idx = detectStreamProtoComboIndex(u, QString());
        if (ui->comboStreamProto->currentIndex() != idx) {
            ui->comboStreamProto->blockSignals(true);
            ui->comboStreamProto->setCurrentIndex(idx);
            ui->comboStreamProto->blockSignals(false);
        }
        const int stackIdx = (idx == 0) ? 0 : (idx == 2 ? 1 : 2);
        ui->stackedStreamProtoOptions->setCurrentIndex(stackIdx);
        ui->chkStreamLowLatency->setVisible(idx != 1);
        if (idx == 1 || idx == 4) {
            ui->chkStreamLowLatency->setChecked(false);
        }
    });
    onStreamProtoChanged(ui->comboStreamProto->currentIndex());

    // Image
    connect(ui->btnBrowseImage, &QPushButton::clicked, this, &AddInputDialog::onBrowseImage);

    // Audio Input
    connect(ui->comboAudioInputMode, QOverload<int>::of(&QComboBox::currentIndexChanged),
            ui->stackedAudioSource, &QStackedWidget::setCurrentIndex);
    connect(ui->comboAudioDevice, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AddInputDialog::onAudDevChanged);
    connect(ui->btnBrowseAudioFile, &QPushButton::clicked, this, &AddInputDialog::onBrowseAudioFile);

    // GFX
    connect(ui->chkEmptyGfx, &QCheckBox::toggled, ui->groupGfxTemplates, &QWidget::setDisabled);
    connect(ui->btnRefreshGfx, &QPushButton::clicked, this, &AddInputDialog::populateGfxTemplates);
    connect(ui->btnBrowseGfxFile, &QPushButton::clicked, this, &AddInputDialog::onBrowseGfxFile);
    connect(ui->listGfxTemplates, &QListWidget::currentRowChanged,
            this, &AddInputDialog::onGfxTemplateSelected);
    connect(ui->listGfxTemplates, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        onAcceptClicked();
    });

    // Matte / Color Bars
    connect(ui->comboMatteBarsMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        ui->btnPickSolidColor->setEnabled(idx == 0);
    });
    connect(ui->btnPickSolidColor, &QPushButton::clicked, this, &AddInputDialog::onPickSolidColor);

    // CG / KJ (.n2mcg)
    ui->comboCgPreset->setCurrentIndex(1);
    ui->groupCgPackages->setEnabled(false);
    connect(ui->comboCgStartMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        ui->comboCgPreset->setEnabled(idx == 0);
        ui->groupCgPackages->setEnabled(idx == 1);
    });
    connect(ui->btnRefreshCgPackages, &QPushButton::clicked, this, &AddInputDialog::populateCgPackages);
    connect(ui->btnBrowseCgPackage, &QPushButton::clicked, this, &AddInputDialog::onBrowseCgPackage);
    connect(ui->listCgPackages, &QListWidget::currentRowChanged, this, &AddInputDialog::onCgPackageSelected);
    connect(ui->listCgPackages, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        ui->comboCgStartMode->setCurrentIndex(1);
        onAcceptClicked();
    });

    connect(ui->buttonBox, &QDialogButtonBox::accepted, this, &AddInputDialog::onAcceptClicked);
    connect(ui->buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

AddInputDialog::~AddInputDialog() {
    if (m_alive)
        *m_alive = false;
    delete ui;
}

void AddInputDialog::selectCategory(InputType type) {
    const int catRow = std::clamp(static_cast<int>(type), 0, ui->listCategories->count() - 1);
    ui->listCategories->setCurrentRow(catRow);
    onCategoryChanged(catRow);
}

void AddInputDialog::setInitialSpec(const InputCreationSpec &s) {
    setWindowTitle(tr("Change Input Source"));
    m_pendingInitialSpec = s;
    m_hasPendingInitialSpec = true;
    ui->editInputName->setText(s.name);
    const int catRow = static_cast<int>(s.type);
    ui->listCategories->setCurrentRow(catRow);
    onCategoryChanged(catRow);

    if (s.type == InputType::Video) {
        ui->editVideoFile->setText(s.filePath);
        ui->chkVideoLoop->setChecked(s.loop);
        ui->chkVideoDeinterlace->setChecked(s.deinterlace);
        ui->spinVideoAudioTrack->setValue(s.audioTrackIndex);
        ui->comboVideoAudioChannels->setCurrentIndex(
            channelCountToComboIndex(s.audioChannels, true, ui->comboVideoAudioChannels->count()));
    } else if (s.type == InputType::List) {
        ui->listPlaylistFiles->clear();
        ui->listPlaylistFiles->addItems(s.playlistFiles);
        ui->chkListLoop->setChecked(s.loop);
        ui->comboListAudioChannels->setCurrentIndex(
            channelCountToComboIndex(s.audioChannels, false, ui->comboListAudioChannels->count()));
    } else if (s.type == InputType::Camera) {
        if (!s.deviceName.isEmpty()) {
            const int devComboIdx = ui->comboCamDevice->findText(s.deviceName);
            if (devComboIdx >= 0)
                ui->comboCamDevice->setCurrentIndex(devComboIdx);
        }
        if (!s.channelName.isEmpty()) {
            const int chComboIdx = ui->comboCamChannel->findText(s.channelName);
            if (chComboIdx >= 0)
                ui->comboCamChannel->setCurrentIndex(chComboIdx);
        } else if (s.channelIndex >= 0 && s.channelIndex < ui->comboCamChannel->count()) {
            ui->comboCamChannel->setCurrentIndex(s.channelIndex);
        }
        if (s.formatIndex >= 0 && s.formatIndex < ui->comboCamFormat->count()) {
            ui->comboCamFormat->setCurrentIndex(s.formatIndex);
        }
        ui->chkCamDeinterlace->setChecked(s.deinterlace);
        ui->comboCamAudioChannels->setCurrentIndex(
            channelCountToComboIndex(s.audioChannels, true, ui->comboCamAudioChannels->count()));
    } else if (s.type == InputType::NetworkCapture) {
        ui->comboNetMode->setCurrentIndex(std::clamp(s.networkSubMode, 0, 2));
        if (!s.channelName.isEmpty()) {
            const int srcIdx = ui->comboNetSource->findText(s.channelName);
            if (srcIdx >= 0)
                ui->comboNetSource->setCurrentIndex(srcIdx);
        }
        if (s.networkSubMode == 2 && s.formatIndex >= 0 && s.formatIndex < ui->comboDesktopFormat->count()) {
            ui->comboDesktopFormat->setCurrentIndex(s.formatIndex);
        }
        ui->comboNetAudioChannels->setCurrentIndex(
            channelCountToComboIndex(s.audioChannels, true, ui->comboNetAudioChannels->count()));
        ui->comboVtpTier->setCurrentIndex(s.vtpTier == QStringLiteral("proxy") ? 1 : 0);
        ui->comboVtpTransport->setCurrentIndex(s.vtpTransport == QStringLiteral("udp") ? 1 : 0);
        ui->chkVtpReconnect->setChecked(s.vtpAutoReconnect);
        ui->chkNdiLowBw->setChecked(s.ndiLowBandwidth);
    } else if (s.type == InputType::Stream) {
        const int protoIdx = detectStreamProtoComboIndex(s.streamUrl, s.streamProtocol);
        ui->comboStreamProto->setCurrentIndex(protoIdx);
        ui->editStreamUrl->setText(s.streamUrl);
        ui->spinStreamBufferMb->setValue(s.bufferMb);
        ui->spinSrtLatency->setValue(s.srtLatencyMs);
        ui->editSrtPassphrase->setText(s.srtPassphrase);
        ui->editSrtStreamId->setText(s.srtStreamId);
        ui->chkStreamLowLatency->setVisible(protoIdx != 1);
        ui->chkStreamLowLatency->setChecked(protoIdx == 1 ? false : s.lowLatency);
        ui->comboRtspTransport->setCurrentIndex(s.rtspTransport == QStringLiteral("udp") ? 1 : 0);
        ui->comboStreamAudioChannels->setCurrentIndex(
            channelCountToComboIndex(s.audioChannels, false, ui->comboStreamAudioChannels->count()));
    } else if (s.type == InputType::Image) {
        ui->editImageFile->setText(s.filePath);
        ui->comboImageScale->setCurrentIndex(std::clamp(s.imageScaleMode, 0, 3));
        updateImagePreview(s.filePath);
    } else if (s.type == InputType::AudioInput) {
        const int uiMode = (s.audioInputSubMode == 1) ? 1 : 0;
        ui->comboAudioInputMode->setCurrentIndex(uiMode);
        ui->stackedAudioSource->setCurrentIndex(uiMode);
        ui->comboAudioInputChannels->setCurrentIndex(
            channelCountToComboIndex(s.audioChannels, false, ui->comboAudioInputChannels->count()));
        if (s.audioInputSubMode == 1) {
            ui->editAudioFile->setText(s.filePath);
            ui->chkAudioFileLoop->setChecked(s.loop);
        } else {
            if (!s.deviceName.isEmpty()) {
                const int devIdx = ui->comboAudioDevice->findText(s.deviceName);
                if (devIdx >= 0)
                    ui->comboAudioDevice->setCurrentIndex(devIdx);
            }
            if (!s.channelName.isEmpty()) {
                const int chIdx = ui->comboAudioDeviceChannel->findText(s.channelName);
                if (chIdx >= 0)
                    ui->comboAudioDeviceChannel->setCurrentIndex(chIdx);
            } else if (s.channelIndex >= 0 && s.channelIndex < ui->comboAudioDeviceChannel->count()) {
                ui->comboAudioDeviceChannel->setCurrentIndex(s.channelIndex);
            }
        }
    } else if (s.type == InputType::Gfx) {
        ui->chkEmptyGfx->setChecked(s.emptyGfx);
        m_selectedGfxPath = s.filePath;
    } else if (s.type == InputType::MatteBars) {
        ui->comboMatteBarsMode->setCurrentIndex(std::clamp(s.matteBarsMode, 0, 1));
        ui->btnPickSolidColor->setEnabled(s.matteBarsMode == 0);
        m_solidColorHex = s.solidColorHex.isEmpty() ? QStringLiteral("#000000") : s.solidColorHex;
        const QColor c(m_solidColorHex);
        const QString fg = (c.lightness() > 140) ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
        ui->btnPickSolidColor->setStyleSheet(
            QString("background-color: %1; color: %2; font-weight: bold;").arg(m_solidColorHex, fg));
    } else if (s.type == InputType::Cg) {
        const bool fromPkg = !s.filePath.isEmpty();
        ui->comboCgStartMode->setCurrentIndex(fromPkg ? 1 : 0);
        ui->comboCgPreset->setCurrentIndex(std::clamp(s.cgPresetIndex, 0, 4));
        m_selectedCgPath = s.filePath;
    }
}

void AddInputDialog::onCategoryChanged(int row) {
    if (row >= 0 && row < ui->stackedPages->count()) {
        ui->stackedPages->setCurrentIndex(row);
    }
    if (row == 2 && !m_camPopulated) {
        m_camPopulated = true;
        populateCameraDevices();
    } else if (row == 3 && !m_netPopulated) {
        m_netPopulated = true;
        populateNetworkSources();
    } else if (row == 6 && !m_audPopulated) {
        m_audPopulated = true;
        populateAudioDevices();
    } else if (row == 7 && !m_gfxPopulated) {
        m_gfxPopulated = true;
        populateGfxTemplates();
    } else if (row == 10 && !m_cgPopulated) {
        m_cgPopulated = true;
        populateCgPackages();
    }
}

void AddInputDialog::onBrowseVideo() {
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Select Video File"), QString(),
        tr("Video Files (*.mp4 *.mov *.mkv *.mxf *.webm *.avi *.ts *.mpg);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (!p.isEmpty()) {
        ui->editVideoFile->setText(p);
        if (ui->editInputName->text().trimmed().isEmpty())
            ui->editInputName->setText(QFileInfo(p).completeBaseName());

        const uint64_t token = ++m_mediaProbeToken;
        const auto alive = m_alive;
        QPointer<AddInputDialog> self(this);
        std::thread([self, alive, p, token]() {
            const int probedCh = probeMediaFileAudioChannels(p);
            if (!alive->load() || !qApp)
                return;
            QMetaObject::invokeMethod(qApp, [self, alive, probedCh, token]() {
                if (!alive->load() || !self || self->m_mediaProbeToken != token || probedCh < 0)
                    return;
                self->ui->comboVideoAudioChannels->setCurrentIndex(
                    channelCountToComboIndex(probedCh, true, self->ui->comboVideoAudioChannels->count()));
            }, Qt::QueuedConnection);
        }).detach();
    }
}

void AddInputDialog::onAddListFiles() {
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("Add Videos to List"), QString(),
        tr("Video Files (*.mp4 *.mov *.mkv *.mxf *.webm *.avi *.ts *.mpg);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    QStringList validPaths;
    for (const QString &p : paths) {
        if (!p.isEmpty()) {
            ui->listPlaylistFiles->addItem(p);
            validPaths.append(p);
        }
    }
    if (!validPaths.isEmpty()) {
        const int curMax = comboIndexToChannelCount(ui->comboListAudioChannels->currentIndex(), false);
        const uint64_t token = ++m_mediaProbeToken;
        const auto alive = m_alive;
        QPointer<AddInputDialog> self(this);
        std::thread([self, alive, validPaths, curMax, token]() {
            int maxCh = curMax;
            for (const QString &p : validPaths) {
                if (!alive->load())
                    return;
                maxCh = std::max(maxCh, probeMediaFileAudioChannels(p));
            }
            if (!alive->load() || !qApp)
                return;
            QMetaObject::invokeMethod(qApp, [self, alive, maxCh, token]() {
                if (!alive->load() || !self || self->m_mediaProbeToken != token || maxCh <= 0)
                    return;
                self->ui->comboListAudioChannels->setCurrentIndex(
                    channelCountToComboIndex(maxCh, false, self->ui->comboListAudioChannels->count()));
            }, Qt::QueuedConnection);
        }).detach();
    }
}

void AddInputDialog::onRemoveListFile() {
    delete ui->listPlaylistFiles->takeItem(ui->listPlaylistFiles->currentRow());
}

void AddInputDialog::onMoveUpList() {
    const int row = ui->listPlaylistFiles->currentRow();
    if (row > 0) {
        QListWidgetItem *it = ui->listPlaylistFiles->takeItem(row);
        ui->listPlaylistFiles->insertItem(row - 1, it);
        ui->listPlaylistFiles->setCurrentRow(row - 1);
    }
}

void AddInputDialog::onMoveDownList() {
    const int row = ui->listPlaylistFiles->currentRow();
    if (row >= 0 && row + 1 < ui->listPlaylistFiles->count()) {
        QListWidgetItem *it = ui->listPlaylistFiles->takeItem(row);
        ui->listPlaylistFiles->insertItem(row + 1, it);
        ui->listPlaylistFiles->setCurrentRow(row + 1);
    }
}

void AddInputDialog::onShuffleList() {
    QStringList items;
    while (ui->listPlaylistFiles->count() > 0) {
        QListWidgetItem *it = ui->listPlaylistFiles->takeItem(0);
        items.append(it->text());
        delete it;
    }
    std::shuffle(items.begin(), items.end(), *QRandomGenerator::global());
    ui->listPlaylistFiles->addItems(items);
}

void AddInputDialog::populateCameraDevices() {
    m_camPopulated = true;
    const uint64_t token = ++m_camScanToken;
    ui->btnRefreshCam->setEnabled(false);
    ui->comboCamDevice->blockSignals(true);
    ui->comboCamDevice->clear();
    ui->comboCamDevice->addItem(tr("Scanning devices..."), -1);
    ui->comboCamDevice->blockSignals(false);
    ui->comboCamChannel->clear();
    ui->comboCamFormat->clear();

    const auto alive = m_alive;
    QPointer<AddInputDialog> self(this);
    std::thread([self, alive, token]() {
        std::vector<ProbedDeviceInfo> found;
        {
            LLive probe;
            probe.setProps("decklink", "true");
            probe.setProps("usb", "true");
            probe.setProps("ndi", "false");
            probe.setProps("vtp", "false");
            probe.setProps("desktop", "false");
            probe.setProps("test", "false");

            int devCount = 0;
            probe.DeviceGetCount(devCount);
            auto collectDevice = [&](int i) {
                std::string name, desc;
                probe.DeviceGetByIndex(i, name, desc);
                ProbedDeviceInfo dev;
                dev.realDevIdx = i;
                dev.name = QString::fromStdString(name);
                int chCount = 0;
                probe.DeviceChannelGetCount(i, chCount);
                for (int c = 0; c < chCount; ++c) {
                    std::string cn, cd;
                    probe.DeviceChannelGetByIndex(i, c, cn, cd);
                    ProbedChannelInfo chInfo;
                    chInfo.name = QString::fromStdString(cn);
                    int fmtCount = 0;
                    probe.DeviceFormatVideoGetCount(i, c, fmtCount);
                    for (int f = 0; f < fmtCount; ++f) {
                        std::string fn;
                        videoFormatProps vf;
                        probe.DeviceFormatVideoGetByIndex(i, c, f, fn, vf);
                        chInfo.formats.append(QString::fromStdString(fn));
                    }
                    // Restore m_videoLines inside probe if needed for next channel iteration
                    int dummyCh = 0;
                    probe.DeviceChannelGetCount(i, dummyCh);
                    dev.channels.push_back(std::move(chInfo));
                }
                found.push_back(std::move(dev));
            };

            for (int i = 0; i < devCount; ++i) {
                std::string name, desc;
                probe.DeviceGetByIndex(i, name, desc);
                const QString qName = QString::fromStdString(name);
                if (qName.contains(QStringLiteral("NDI"), Qt::CaseInsensitive) ||
                    qName.contains(QStringLiteral("VTP"), Qt::CaseInsensitive) ||
                    qName.contains(QStringLiteral("Test"), Qt::CaseInsensitive)) {
                    continue;
                }
                collectDevice(i);
            }
            if (found.empty() && devCount > 0) {
                for (int i = 0; i < devCount; ++i)
                    collectDevice(i);
            }
        }
        if (!alive->load() || !qApp)
            return;
        QMetaObject::invokeMethod(qApp, [self, alive, token, found = std::move(found)]() mutable {
            if (!alive->load() || !self || self->m_camScanToken != token)
                return;
            self->ui->btnRefreshCam->setEnabled(true);
            self->m_camDevices = std::move(found);
            self->ui->comboCamDevice->blockSignals(true);
            self->ui->comboCamDevice->clear();
            for (const auto &d : self->m_camDevices) {
                self->ui->comboCamDevice->addItem(d.name, d.realDevIdx);
            }
            if (self->m_hasPendingInitialSpec && self->m_pendingInitialSpec.type == InputType::Camera) {
                const auto &s = self->m_pendingInitialSpec;
                if (!s.deviceName.isEmpty()) {
                    const int devComboIdx = self->ui->comboCamDevice->findText(s.deviceName);
                    if (devComboIdx >= 0)
                        self->ui->comboCamDevice->setCurrentIndex(devComboIdx);
                }
            }
            self->ui->comboCamDevice->blockSignals(false);
            self->onCamDeviceChanged(self->ui->comboCamDevice->currentIndex());

            if (self->m_hasPendingInitialSpec && self->m_pendingInitialSpec.type == InputType::Camera) {
                const auto &s = self->m_pendingInitialSpec;
                if (!s.channelName.isEmpty()) {
                    const int chComboIdx = self->ui->comboCamChannel->findText(s.channelName);
                    if (chComboIdx >= 0)
                        self->ui->comboCamChannel->setCurrentIndex(chComboIdx);
                } else if (s.channelIndex >= 0 && s.channelIndex < self->ui->comboCamChannel->count()) {
                    self->ui->comboCamChannel->setCurrentIndex(s.channelIndex);
                }
                if (s.formatIndex >= 0 && s.formatIndex < self->ui->comboCamFormat->count()) {
                    self->ui->comboCamFormat->setCurrentIndex(s.formatIndex);
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void AddInputDialog::onCamDeviceChanged(int comboIdx) {
    ui->comboCamChannel->blockSignals(true);
    ui->comboCamChannel->clear();
    if (comboIdx < 0 || comboIdx >= static_cast<int>(m_camDevices.size())) {
        ui->comboCamChannel->blockSignals(false);
        ui->comboCamFormat->clear();
        return;
    }
    const auto &dev = m_camDevices[static_cast<size_t>(comboIdx)];
    for (const auto &ch : dev.channels) {
        ui->comboCamChannel->addItem(ch.name);
    }
    ui->comboCamChannel->blockSignals(false);
    onCamChannelChanged(ui->comboCamChannel->currentIndex());
}

void AddInputDialog::onCamChannelChanged(int chIdx) {
    ui->comboCamFormat->clear();
    const int comboIdx = ui->comboCamDevice->currentIndex();
    if (comboIdx < 0 || comboIdx >= static_cast<int>(m_camDevices.size()))
        return;
    const auto &dev = m_camDevices[static_cast<size_t>(comboIdx)];
    if (chIdx < 0 || chIdx >= static_cast<int>(dev.channels.size()))
        return;
    ui->comboCamFormat->addItems(dev.channels[static_cast<size_t>(chIdx)].formats);
}

void AddInputDialog::onNetModeChanged(int modeIdx) {
    ui->stackedNetOptions->setCurrentIndex(std::clamp(modeIdx, 0, 2));
    populateNetworkSources();
}

void AddInputDialog::populateNetworkSources() {
    m_netPopulated = true;
    const int mode = ui->comboNetMode->currentIndex();
    const uint64_t token = ++m_netScanToken;
    ui->btnRefreshNet->setEnabled(false);
    ui->comboNetSource->clear();
    ui->comboNetSource->addItem(tr("Scanning sources..."));
    ui->comboDesktopFormat->clear();

    struct NetSourceEntry {
        QString channelLabel;
        QJsonObject ref;
    };

    const auto alive = m_alive;
    QPointer<AddInputDialog> self(this);
    std::thread([self, alive, mode, token]() {
        std::vector<NetSourceEntry> entries;
        QStringList desktopFormats;
        {
            LLive probe;
            probe.setProps("decklink", "false");
            probe.setProps("usb", "false");
            probe.setProps("vtp", mode == 0 ? "true" : "false");
            probe.setProps("ndi", mode == 1 ? "true" : "false");
            probe.setProps("desktop_capture", mode == 2 ? "true" : "false");
            probe.setProps("test", "false");

            int devCount = 0;
            probe.DeviceGetCount(devCount);
            const QString keyword = (mode == 0) ? QStringLiteral("VTP")
                                    : (mode == 1) ? QStringLiteral("NDI")
                                                  : QStringLiteral("Desktop");

            for (int i = 0; i < devCount; ++i) {
                std::string name, desc;
                probe.DeviceGetByIndex(i, name, desc);
                const QString qName = QString::fromStdString(name);
                if (!qName.contains(keyword, Qt::CaseInsensitive))
                    continue;

                int chCount = 0;
                probe.DeviceChannelGetCount(i, chCount);
                for (int c = 0; c < chCount; ++c) {
                    std::string cn, cd;
                    probe.DeviceChannelGetByIndex(i, c, cn, cd);
                    QJsonObject ref;
                    ref["dev"] = i;
                    ref["ch"] = c;
                    ref["dev_name"] = qName;
                    entries.push_back({QString::fromStdString(cn), ref});
                }
                if (mode == 2 && chCount > 0) {
                    int fc = 0;
                    probe.DeviceFormatVideoGetCount(i, 0, fc);
                    for (int f = 0; f < fc; ++f) {
                        std::string fn;
                        videoFormatProps vf;
                        probe.DeviceFormatVideoGetByIndex(i, 0, f, fn, vf);
                        desktopFormats.append(QString::fromStdString(fn));
                    }
                }
            }
        }
        if (!alive->load() || !qApp)
            return;
        QMetaObject::invokeMethod(qApp, [self, alive, token, mode, entries = std::move(entries), desktopFormats]() {
            if (!alive->load() || !self || self->m_netScanToken != token)
                return;
            self->ui->btnRefreshNet->setEnabled(true);
            self->ui->comboNetSource->clear();
            for (const auto &e : entries) {
                self->ui->comboNetSource->addItem(e.channelLabel, e.ref);
            }
            self->ui->comboDesktopFormat->clear();
            if (!desktopFormats.isEmpty()) {
                self->ui->comboDesktopFormat->addItems(desktopFormats);
            }
            if (self->m_hasPendingInitialSpec && self->m_pendingInitialSpec.type == InputType::NetworkCapture &&
                self->m_pendingInitialSpec.networkSubMode == mode) {
                const auto &s = self->m_pendingInitialSpec;
                if (!s.channelName.isEmpty()) {
                    const int srcIdx = self->ui->comboNetSource->findText(s.channelName);
                    if (srcIdx >= 0)
                        self->ui->comboNetSource->setCurrentIndex(srcIdx);
                }
                if (mode == 2 && s.formatIndex >= 0 && s.formatIndex < self->ui->comboDesktopFormat->count()) {
                    self->ui->comboDesktopFormat->setCurrentIndex(s.formatIndex);
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void AddInputDialog::onStreamProtoChanged(int protoIdx) {
    ui->chkStreamLowLatency->setVisible(protoIdx != 1);
    if (protoIdx == 0) {
        ui->stackedStreamProtoOptions->setCurrentIndex(0);
        ui->editStreamUrl->setPlaceholderText(QStringLiteral("srt://192.168.1.50:9000   or   srt://0.0.0.0:9000?mode=listener"));
    } else if (protoIdx == 1) {
        ui->stackedStreamProtoOptions->setCurrentIndex(2);
        ui->editStreamUrl->setPlaceholderText(QStringLiteral("rtmp://server/live/streamkey"));
        ui->chkStreamLowLatency->setChecked(false);
    } else if (protoIdx == 2) {
        ui->stackedStreamProtoOptions->setCurrentIndex(1);
        ui->editStreamUrl->setPlaceholderText(QStringLiteral("rtsp://192.168.1.100:554/stream1"));
    } else if (protoIdx == 3) {
        ui->stackedStreamProtoOptions->setCurrentIndex(2);
        ui->editStreamUrl->setPlaceholderText(QStringLiteral("udp://@:5000"));
    } else {
        ui->stackedStreamProtoOptions->setCurrentIndex(2);
        ui->editStreamUrl->setPlaceholderText(QStringLiteral("https://example.com/live/index.m3u8   or   http://server:8080/live.ts"));
        ui->chkStreamLowLatency->setChecked(false);
    }
}

void AddInputDialog::onBrowseImage() {
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Select Image File"), QString(),
        tr("Image Files (*.png *.webp *.svg *.jpg *.jpeg *.bmp *.tga);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (!p.isEmpty()) {
        ui->editImageFile->setText(p);
        updateImagePreview(p);
        if (ui->editInputName->text().trimmed().isEmpty())
            ui->editInputName->setText(QFileInfo(p).completeBaseName());
    }
}

void AddInputDialog::updateImagePreview(const QString &path) {
    if (path.isEmpty()) {
        ui->lblImagePreview->setPixmap(QPixmap());
        ui->lblImagePreview->setText(tr("No Image Preview"));
        return;
    }
    const QSize targetSz = (ui->lblImagePreview->size() - QSize(8, 8)).expandedTo(QSize(160, 90));
    const uint64_t token = ++m_imgPreviewToken;
    const auto alive = m_alive;
    QPointer<AddInputDialog> self(this);
    std::thread([self, alive, path, targetSz, token]() {
        QImage img(path);
        if (!img.isNull()) {
            img = img.scaled(targetSz, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        if (!alive->load() || !qApp)
            return;
        QMetaObject::invokeMethod(qApp, [self, alive, img, token]() {
            if (!alive->load() || !self || self->m_imgPreviewToken != token)
                return;
            if (!img.isNull()) {
                self->ui->lblImagePreview->setText(QString());
                self->ui->lblImagePreview->setPixmap(QPixmap::fromImage(img));
            } else {
                self->ui->lblImagePreview->setPixmap(QPixmap());
                self->ui->lblImagePreview->setText(tr("No Image Preview"));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void AddInputDialog::populateAudioDevices() {
    m_audPopulated = true;
    const uint64_t token = ++m_audScanToken;
    ui->comboAudioDevice->blockSignals(true);
    ui->comboAudioDevice->clear();
    ui->comboAudioDevice->addItem(tr("Scanning audio devices..."), -1);
    ui->comboAudioDevice->blockSignals(false);
    ui->comboAudioDeviceChannel->clear();

    const auto alive = m_alive;
    QPointer<AddInputDialog> self(this);
    std::thread([self, alive, token]() {
        std::vector<ProbedDeviceInfo> found;
        {
            LAudioSource audProbe;
            int sysCount = 0;
            audProbe.DeviceGetCount(sysCount);
            for (int i = 0; i < sysCount; ++i) {
                std::string n, d;
                audProbe.DeviceGetByIndex(i, n, d);
                ProbedDeviceInfo dev;
                dev.realDevIdx = i;
                dev.isSystemAudio = true;
                dev.name = QString::fromStdString(n);
                const QString qd = QString::fromStdString(d);
                dev.channels.push_back(
                    {qd.isEmpty() ? QStringLiteral("System Audio Capture") : qd, {}});
                found.push_back(std::move(dev));
            }
        }
        {
            LLive probe;
            probe.setProps("decklink", "true");
            probe.setProps("usb", "true");
            probe.setProps("ndi", "true");
            probe.setProps("vtp", "true");
            probe.setProps("desktop", "false");
            probe.setProps("test", "false");
            int devCount = 0;
            probe.DeviceGetCount(devCount);
            for (int i = 0; i < devCount; ++i) {
                std::string n, d;
                probe.DeviceGetByIndex(i, n, d);
                ProbedDeviceInfo dev;
                dev.realDevIdx = i;
                dev.isSystemAudio = false;
                dev.name = QString::fromStdString(n);
                int chCount = 0;
                probe.DeviceChannelGetCount(i, chCount);
                for (int c = 0; c < chCount; ++c) {
                    std::string cn, cd;
                    probe.DeviceChannelGetByIndex(i, c, cn, cd);
                    dev.channels.push_back({QString::fromStdString(cn), {}});
                }
                found.push_back(std::move(dev));
            }
        }
        if (!alive->load() || !qApp)
            return;
        QMetaObject::invokeMethod(qApp, [self, alive, token, found = std::move(found)]() mutable {
            if (!alive->load() || !self || self->m_audScanToken != token)
                return;
            self->m_audDevices = std::move(found);
            self->ui->comboAudioDevice->blockSignals(true);
            self->ui->comboAudioDevice->clear();
            for (const auto &d : self->m_audDevices) {
                self->ui->comboAudioDevice->addItem(d.name, d.realDevIdx);
            }
            if (self->m_hasPendingInitialSpec && self->m_pendingInitialSpec.type == InputType::AudioInput &&
                (self->m_pendingInitialSpec.audioInputSubMode == 0 ||
                 self->m_pendingInitialSpec.audioInputSubMode == 2)) {
                const auto &s = self->m_pendingInitialSpec;
                if (!s.deviceName.isEmpty()) {
                    const bool wantSys = (s.audioInputSubMode == 2);
                    int devIdx = -1;
                    for (int i = 0; i < static_cast<int>(self->m_audDevices.size()); ++i) {
                        const auto &d = self->m_audDevices[static_cast<size_t>(i)];
                        if (d.isSystemAudio == wantSys && d.name == s.deviceName) {
                            devIdx = i;
                            break;
                        }
                    }
                    if (devIdx < 0)
                        devIdx = self->ui->comboAudioDevice->findText(s.deviceName);
                    if (devIdx >= 0)
                        self->ui->comboAudioDevice->setCurrentIndex(devIdx);
                }
            }
            self->ui->comboAudioDevice->blockSignals(false);
            self->onAudDevChanged(self->ui->comboAudioDevice->currentIndex());

            if (self->m_hasPendingInitialSpec && self->m_pendingInitialSpec.type == InputType::AudioInput &&
                (self->m_pendingInitialSpec.audioInputSubMode == 0 ||
                 self->m_pendingInitialSpec.audioInputSubMode == 2)) {
                const auto &s = self->m_pendingInitialSpec;
                if (!s.channelName.isEmpty()) {
                    const int chIdx = self->ui->comboAudioDeviceChannel->findText(s.channelName);
                    if (chIdx >= 0)
                        self->ui->comboAudioDeviceChannel->setCurrentIndex(chIdx);
                } else if (s.channelIndex >= 0 && s.channelIndex < self->ui->comboAudioDeviceChannel->count()) {
                    self->ui->comboAudioDeviceChannel->setCurrentIndex(s.channelIndex);
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void AddInputDialog::onAudDevChanged(int comboIdx) {
    ui->comboAudioDeviceChannel->clear();
    if (comboIdx < 0 || comboIdx >= static_cast<int>(m_audDevices.size()))
        return;
    for (const auto &ch : m_audDevices[static_cast<size_t>(comboIdx)].channels) {
        ui->comboAudioDeviceChannel->addItem(ch.name);
    }
}

void AddInputDialog::onBrowseAudioFile() {
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Select Audio File"), QString(),
        tr("Audio Files (*.wav *.mp3 *.flac *.aac *.ogg *.m4a);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (!p.isEmpty()) {
        ui->editAudioFile->setText(p);
        if (ui->editInputName->text().trimmed().isEmpty())
            ui->editInputName->setText(QFileInfo(p).completeBaseName());

        const uint64_t token = ++m_mediaProbeToken;
        const auto alive = m_alive;
        QPointer<AddInputDialog> self(this);
        std::thread([self, alive, p, token]() {
            const int probedCh = probeMediaFileAudioChannels(p);
            if (!alive->load() || !qApp)
                return;
            QMetaObject::invokeMethod(qApp, [self, alive, probedCh, token]() {
                if (!alive->load() || !self || self->m_mediaProbeToken != token || probedCh <= 0)
                    return;
                self->ui->comboAudioInputChannels->setCurrentIndex(
                    channelCountToComboIndex(probedCh, false, self->ui->comboAudioInputChannels->count()));
            }, Qt::QueuedConnection);
        }).detach();
    }
}

void AddInputDialog::populateGfxTemplates() {
    m_gfxPopulated = true;
    const uint64_t token = ++m_gfxScanToken;
    ui->btnRefreshGfx->setEnabled(false);
    ui->lblGfxInfo->setText(tr("Scanning GFX templates..."));

    const auto alive = m_alive;
    QPointer<AddInputDialog> self(this);
    std::thread([self, alive, token]() {
        auto entries = GfxSequenceData::scanTemplates();
        if (!alive->load() || !qApp)
            return;
        QMetaObject::invokeMethod(qApp, [self, alive, token, entries = std::move(entries)]() mutable {
            if (!alive->load() || !self || self->m_gfxScanToken != token)
                return;
            self->ui->btnRefreshGfx->setEnabled(true);
            self->m_gfxEntries = std::move(entries);
            self->ui->listGfxTemplates->blockSignals(true);
            self->ui->listGfxTemplates->clear();
            for (const auto &entry : self->m_gfxEntries) {
                auto *item = new QListWidgetItem(buildGfxCardIcon(entry.previewPngPath), entry.name);
                item->setTextAlignment(Qt::AlignHCenter | Qt::AlignBottom);
                item->setSizeHint(QSize(180, 124));
                item->setToolTip(entry.gfxsPath);
                self->ui->listGfxTemplates->addItem(item);
            }
            self->ui->listGfxTemplates->blockSignals(false);

            if (!self->m_gfxEntries.empty()) {
                int targetRow = 0;
                if (!self->m_selectedGfxPath.isEmpty()) {
                    for (size_t i = 0; i < self->m_gfxEntries.size(); ++i) {
                        if (self->m_gfxEntries[i].gfxsPath == self->m_selectedGfxPath) {
                            targetRow = static_cast<int>(i);
                            break;
                        }
                    }
                }
                self->ui->listGfxTemplates->setCurrentRow(targetRow);
                self->onGfxTemplateSelected(targetRow);
            } else {
                self->m_selectedGfxPath.clear();
                self->ui->lblGfxInfo->setText(
                    tr("No templates found in templates/gfx - use 'Load .gfxs File...' or Empty GFX."));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void AddInputDialog::onGfxTemplateSelected(int row) {
    if (row < 0 || row >= static_cast<int>(m_gfxEntries.size()))
        return;

    const auto &entry = m_gfxEntries[static_cast<size_t>(row)];
    m_selectedGfxPath = entry.gfxsPath;

    GfxSequenceData probe;
    if (probe.loadFromFile(entry.gfxsPath)) {
        ui->lblGfxInfo->setText(
            QString("%1  •  %2 frames @ %3 fps  •  Editable: %4")
                .arg(QFileInfo(entry.gfxsPath).fileName())
                .arg(probe.totalFrames())
                .arg(probe.fps(), 0, 'f', 0)
                .arg(probe.editableItems().size()));
    } else {
        ui->lblGfxInfo->setText(QFileInfo(entry.gfxsPath).fileName());
    }
}

void AddInputDialog::onBrowseGfxFile() {
    QString startDir = QCoreApplication::applicationDirPath() + QStringLiteral("/templates/gfx");
    if (!QDir(startDir).exists()) {
        startDir = QDir::currentPath() + QStringLiteral("/templates/gfx");
    }
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Load GFX Sequence"), startDir,
        tr("Now2GFX Sequences (*.gfxs *.n2gfxs);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (p.isEmpty())
        return;

    GfxTemplateEntry custom;
    custom.name = QFileInfo(p).completeBaseName();
    custom.gfxsPath = p;
    custom.previewPngPath = GfxSequenceData::findMatchingPreviewPng(p);
    m_gfxEntries.push_back(custom);

    auto *item = new QListWidgetItem(buildGfxCardIcon(custom.previewPngPath), custom.name);
    item->setTextAlignment(Qt::AlignHCenter | Qt::AlignBottom);
    item->setSizeHint(QSize(180, 124));
    item->setToolTip(custom.gfxsPath);
    ui->listGfxTemplates->addItem(item);
    ui->listGfxTemplates->setCurrentRow(ui->listGfxTemplates->count() - 1);
}

void AddInputDialog::populateCgPackages() {
    m_cgPopulated = true;
    const uint64_t token = ++m_cgScanToken;
    ui->btnRefreshCgPackages->setEnabled(false);

    const auto alive = m_alive;
    QPointer<AddInputDialog> self(this);
    std::thread([self, alive, token]() {
        auto entries = CgProjectData::scanPackages();
        if (!alive->load() || !qApp)
            return;
        QMetaObject::invokeMethod(qApp, [self, alive, token, entries = std::move(entries)]() mutable {
            if (!alive->load() || !self || self->m_cgScanToken != token)
                return;
            self->ui->btnRefreshCgPackages->setEnabled(true);
            self->m_cgEntries = std::move(entries);
            self->ui->listCgPackages->blockSignals(true);
            self->ui->listCgPackages->clear();
            for (const auto &entry : self->m_cgEntries) {
                auto *item = new QListWidgetItem(buildCgCardIcon(entry.previewImage), entry.name);
                item->setTextAlignment(Qt::AlignHCenter | Qt::AlignBottom);
                item->setSizeHint(QSize(180, 124));
                item->setToolTip(entry.packagePath);
                self->ui->listCgPackages->addItem(item);
            }
            self->ui->listCgPackages->blockSignals(false);
            if (!self->m_cgEntries.empty()) {
                int targetRow = 0;
                if (!self->m_selectedCgPath.isEmpty()) {
                    for (size_t i = 0; i < self->m_cgEntries.size(); ++i) {
                        if (self->m_cgEntries[i].packagePath == self->m_selectedCgPath) {
                            targetRow = static_cast<int>(i);
                            break;
                        }
                    }
                }
                self->ui->listCgPackages->setCurrentRow(targetRow);
                self->onCgPackageSelected(targetRow);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void AddInputDialog::onCgPackageSelected(int row) {
    if (row < 0 || row >= static_cast<int>(m_cgEntries.size()))
        return;
    const auto &entry = m_cgEntries[static_cast<size_t>(row)];
    m_selectedCgPath = entry.packagePath;
    ui->lblCgPkgInfo->setText(QStringLiteral("%1  (.n2mcg)").arg(entry.name));
}

void AddInputDialog::onBrowseCgPackage() {
    const QString p = QFileDialog::getOpenFileName(
        this,
        tr("Load Now2Mix CG Package"),
        QString(),
        tr("Now2Mix CG Package (*.n2mcg);;All Files (*.*)"),
        nullptr,
        QFileDialog::DontUseNativeDialog | QFileDialog::DontResolveSymlinks);
    if (p.isEmpty())
        return;

    CgProjectData probe;
    if (!probe.loadFromPackage(p)) {
        QMessageBox::warning(this, tr("CG Package"), tr("Invalid .n2mcg package file."));
        return;
    }

    CgTemplateEntry custom;
    custom.name = probe.name().isEmpty() ? QFileInfo(p).completeBaseName() : probe.name();
    custom.packagePath = QFileInfo(p).absoluteFilePath();
    custom.previewImage = probe.previewImage();
    m_cgEntries.push_back(custom);

    auto *item = new QListWidgetItem(buildCgCardIcon(custom.previewImage), custom.name);
    item->setTextAlignment(Qt::AlignHCenter | Qt::AlignBottom);
    item->setSizeHint(QSize(180, 124));
    item->setToolTip(custom.packagePath);
    ui->listCgPackages->addItem(item);
    ui->listCgPackages->setCurrentRow(ui->listCgPackages->count() - 1);
    ui->comboCgStartMode->setCurrentIndex(1);
}

void AddInputDialog::onPickSolidColor() {
    const QColor c = QColorDialog::getColor(QColor(m_solidColorHex), this, tr("Select Matte Color"));
    if (c.isValid()) {
        m_solidColorHex = c.name(QColor::HexRgb);
        ui->btnPickSolidColor->setStyleSheet(
            QString("background-color: %1; color: #ffffff; font-weight: bold;").arg(m_solidColorHex));
    }
}

int AddInputDialog::comboIndexToChannelCount(int idx, bool hasDisabledAtEnd) {
    switch (idx) {
        case 0: return 2;
        case 1: return 4;
        case 2: return 6;
        case 3: return 8;
        case 4: return 16;
        case 5: return hasDisabledAtEnd ? 0 : 2;
        default: return 2;
    }
}

int AddInputDialog::channelCountToComboIndex(int chCount, bool hasDisabledAtEnd, int maxItems) {
    int idx = 0;
    if (chCount <= 0) {
        idx = hasDisabledAtEnd ? 5 : 0;
    } else if (chCount <= 2) {
        idx = 0;
    } else if (chCount <= 4) {
        idx = 1;
    } else if (chCount <= 6) {
        idx = 2;
    } else if (chCount <= 8) {
        idx = 3;
    } else {
        idx = 4;
    }
    return std::clamp(idx, 0, std::max(0, maxItems - 1));
}

void AddInputDialog::onAcceptClicked() {
    const int cat = ui->listCategories->currentRow();
    if (cat == 0 && ui->editVideoFile->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, tr("Video Input"), tr("Please select a video file."));
        return;
    }
    if (cat == 1 && ui->listPlaylistFiles->count() == 0) {
        QMessageBox::warning(this, tr("Playlist Input"), tr("Please add at least one video file."));
        return;
    }
    if (cat == 2 && (!ui->comboCamDevice->currentData().isValid() || ui->comboCamDevice->currentData().toInt() < 0)) {
        QMessageBox::warning(this, tr("Camera / Capture Input"), tr("Please wait for device scan to complete and select a valid capture device."));
        return;
    }
    if (cat == 3 && ui->comboNetSource->currentData().toJsonObject().isEmpty()) {
        QMessageBox::warning(this, tr("Network Input"), tr("Please wait for source scan to complete and select a valid network/desktop source."));
        return;
    }
    if (cat == 4 && ui->editStreamUrl->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, tr("Stream Input"), tr("Please enter a stream URL."));
        return;
    }
    if (cat == 5 && ui->editImageFile->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, tr("Image Input"), tr("Please select an image file."));
        return;
    }
    if (cat == 6) {
        if (ui->comboAudioInputMode->currentIndex() == 1 && ui->editAudioFile->text().trimmed().isEmpty()) {
            QMessageBox::warning(this, tr("Audio Input"), tr("Please select an audio file."));
            return;
        }
        if (ui->comboAudioInputMode->currentIndex() == 0 &&
            (!ui->comboAudioDevice->currentData().isValid() || ui->comboAudioDevice->currentData().toInt() < 0)) {
            QMessageBox::warning(this, tr("Audio Input"), tr("Please wait for audio device scan to complete and select a valid device."));
            return;
        }
    }
    if (cat == 7 && !ui->chkEmptyGfx->isChecked() && m_selectedGfxPath.isEmpty()) {
        QMessageBox::warning(this, tr("GFX Input"), tr("Please select a GFX template or check 'Create Empty GFX'."));
        return;
    }
    if (cat == 10 && ui->comboCgStartMode->currentIndex() == 1 && m_selectedCgPath.isEmpty()) {
        QMessageBox::warning(this, tr("CG Input"), tr("Please select a saved .n2mcg package or switch Mode to 'Design New CG'."));
        return;
    }
    accept();
}

InputCreationSpec AddInputDialog::spec() const {
    InputCreationSpec s;
    s.name = ui->editInputName->text().trimmed();
    const int cat = std::clamp(ui->listCategories->currentRow(), 0, 10);
    s.type = static_cast<InputType>(cat);

    switch (s.type) {
        case InputType::Video:
            s.filePath = ui->editVideoFile->text().trimmed();
            s.audioTrackIndex = ui->spinVideoAudioTrack->value();
            s.audioChannels = comboIndexToChannelCount(ui->comboVideoAudioChannels->currentIndex(), true);
            s.loop = ui->chkVideoLoop->isChecked();
            s.deinterlace = ui->chkVideoDeinterlace->isChecked();
            if (s.name.isEmpty())
                s.name = QFileInfo(s.filePath).completeBaseName();
            break;

        case InputType::List:
            for (int i = 0; i < ui->listPlaylistFiles->count(); ++i)
                s.playlistFiles.append(ui->listPlaylistFiles->item(i)->text());
            s.loop = ui->chkListLoop->isChecked();
            s.audioChannels = comboIndexToChannelCount(ui->comboListAudioChannels->currentIndex(), false);
            if (s.name.isEmpty())
                s.name = QStringLiteral("Video List");
            break;

        case InputType::Camera:
            s.deviceIndex = ui->comboCamDevice->currentData().toInt();
            s.channelIndex = std::max(0, ui->comboCamChannel->currentIndex());
            s.formatIndex = std::max(0, ui->comboCamFormat->currentIndex());
            s.deviceName = ui->comboCamDevice->currentText();
            s.channelName = ui->comboCamChannel->currentText();
            s.audioChannels = comboIndexToChannelCount(ui->comboCamAudioChannels->currentIndex(), true);
            s.deinterlace = ui->chkCamDeinterlace->isChecked();
            if (s.name.isEmpty())
                s.name = !s.channelName.isEmpty() ? s.channelName : s.deviceName;
            break;

        case InputType::NetworkCapture: {
            s.networkSubMode = ui->comboNetMode->currentIndex();
            const QJsonObject ref = ui->comboNetSource->currentData().toJsonObject();
            s.deviceIndex = ref.value("dev").toInt(0);
            s.channelIndex = ref.value("ch").toInt(0);
            s.deviceName = ref.value("dev_name").toString();
            s.channelName = ui->comboNetSource->currentText();
            s.formatIndex = (s.networkSubMode == 2) ? std::max(0, ui->comboDesktopFormat->currentIndex()) : 0;
            s.audioChannels = comboIndexToChannelCount(ui->comboNetAudioChannels->currentIndex(), true);
            s.vtpTier = (ui->comboVtpTier->currentIndex() == 1) ? QStringLiteral("proxy") : QStringLiteral("full");
            s.vtpTransport = (ui->comboVtpTransport->currentIndex() == 1) ? QStringLiteral("udp") : QStringLiteral("tcp");
            s.vtpAutoReconnect = ui->chkVtpReconnect->isChecked();
            s.ndiLowBandwidth = ui->chkNdiLowBw->isChecked();
            if (s.name.isEmpty())
                s.name = !s.channelName.isEmpty() ? s.channelName : QStringLiteral("Network Input");
            break;
        }

        case InputType::Stream: {
            static const QStringList kProtos = {
                QStringLiteral("srt"), QStringLiteral("rtmp"), QStringLiteral("rtsp"),
                QStringLiteral("udp"), QStringLiteral("http")
            };
            s.streamUrl = sanitizeStreamInputUrl(ui->editStreamUrl->text());
            const QString hint = kProtos.value(ui->comboStreamProto->currentIndex(), QStringLiteral("srt"));
            const int protoIdx = detectStreamProtoComboIndex(s.streamUrl, hint);
            if (protoIdx == 4) {
                s.streamProtocol = s.streamUrl.contains(QStringLiteral(".m3u8"), Qt::CaseInsensitive)
                                       ? QStringLiteral("hls")
                                       : QStringLiteral("http");
            } else {
                s.streamProtocol = kProtos.value(protoIdx, QStringLiteral("srt"));
            }
            s.bufferMb = ui->spinStreamBufferMb->value();
            s.lowLatency = (protoIdx == 1 || protoIdx == 4) ? false : ui->chkStreamLowLatency->isChecked();
            s.audioChannels = comboIndexToChannelCount(ui->comboStreamAudioChannels->currentIndex(), false);
            s.srtLatencyMs = ui->spinSrtLatency->value();
            s.srtPassphrase = ui->editSrtPassphrase->text();
            s.srtStreamId = ui->editSrtStreamId->text().trimmed();
            s.rtspTransport = (ui->comboRtspTransport->currentIndex() == 1) ? QStringLiteral("udp") : QStringLiteral("tcp");
            if (s.name.isEmpty())
                s.name = s.streamProtocol.toUpper() + QStringLiteral(" Stream");
            break;
        }

        case InputType::Image:
            s.filePath = ui->editImageFile->text().trimmed();
            s.imageScaleMode = ui->comboImageScale->currentIndex();
            s.audioChannels = 0;
            if (s.name.isEmpty())
                s.name = QFileInfo(s.filePath).completeBaseName();
            break;

        case InputType::AudioInput: {
            const int uiMode = ui->comboAudioInputMode->currentIndex();
            s.audioChannels = comboIndexToChannelCount(ui->comboAudioInputChannels->currentIndex(), false);
            if (uiMode == 1) {
                s.audioInputSubMode = 1;
                s.filePath = ui->editAudioFile->text().trimmed();
                s.loop = ui->chkAudioFileLoop->isChecked();
                if (s.name.isEmpty())
                    s.name = QFileInfo(s.filePath).completeBaseName();
            } else {
                const int comboIdx = ui->comboAudioDevice->currentIndex();
                const bool isSys = (comboIdx >= 0 && comboIdx < static_cast<int>(m_audDevices.size()) &&
                                    m_audDevices[static_cast<size_t>(comboIdx)].isSystemAudio);
                s.audioInputSubMode = isSys ? 2 : 0;
                s.deviceIndex = isSys ? m_audDevices[static_cast<size_t>(comboIdx)].realDevIdx
                                      : ui->comboAudioDevice->currentData().toInt();
                s.channelIndex = isSys ? 0 : std::max(0, ui->comboAudioDeviceChannel->currentIndex());
                s.deviceName = ui->comboAudioDevice->currentText();
                s.channelName = ui->comboAudioDeviceChannel->currentText();
                if (s.name.isEmpty())
                    s.name = s.deviceName;
            }
            break;
        }

        case InputType::Gfx:
            s.emptyGfx = ui->chkEmptyGfx->isChecked();
            s.filePath = s.emptyGfx ? QString() : m_selectedGfxPath;
            s.audioChannels = 0;
            if (s.name.isEmpty()) {
                s.name = s.emptyGfx ? QStringLiteral("Empty GFX")
                                    : QFileInfo(s.filePath).completeBaseName();
            }
            break;

        case InputType::MixerScene:
            s.audioChannels = 0;
            if (s.name.isEmpty())
                s.name = QStringLiteral("Mixer Scene");
            break;

        case InputType::MatteBars:
            s.matteBarsMode = std::clamp(ui->comboMatteBarsMode->currentIndex(), 0, 1);
            s.solidColorHex = m_solidColorHex;
            s.audioChannels = 0;
            if (s.name.isEmpty()) {
                s.name = (s.matteBarsMode == 0) ? QStringLiteral("Color Matte") : QStringLiteral("Color Bars");
            }
            break;

        case InputType::Cg: {
            const bool loadPkg = (ui->comboCgStartMode->currentIndex() == 1);
            s.audioChannels = 0;
            s.cgPresetIndex = std::clamp(ui->comboCgPreset->currentIndex(), 0, 4);
            s.filePath = loadPkg ? m_selectedCgPath : QString();
            if (s.name.isEmpty()) {
                if (loadPkg && !s.filePath.isEmpty()) {
                    s.name = QFileInfo(s.filePath).completeBaseName();
                } else {
                    static const char *kDefaultNames[] = {
                        "Empty CG",
                        "Lower Third",
                        "Breaking Crawl",
                        "Scorebug Timer",
                        "Live Clock"
                    };
                    s.name = QString::fromLatin1(kDefaultNames[s.cgPresetIndex]);
                }
            }
            break;
        }
    }
    return s;
}
