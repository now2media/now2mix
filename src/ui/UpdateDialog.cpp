#include "UpdateDialog.h"
#include "ui_UpdateDialog.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QSettings>
#include <QUrl>
#include <filesystem>

#ifndef _WIN32
#include <unistd.h>
#endif

UpdateDialog::UpdateDialog(const AppUpdateInfo &info, QWidget *parent)
    : QDialog(parent),
      ui(new Ui::UpdateDialog),
      m_info(info),
      m_nam(new QNetworkAccessManager(this)) {
    ui->setupUi(this);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);

    ui->lblHeaderTitle->setText(QStringLiteral("Update Available — %1").arg(m_info.productName));
    QString verText = QStringLiteral("v%1 → v%2 (v%3.x Release Branch)")
                          .arg(m_info.currentVersion, m_info.latestVersion)
                          .arg(m_info.majorVersion);
    if (!m_info.fileSize.isEmpty()) {
        verText += QStringLiteral(" • %1").arg(m_info.fileSize);
    }
    ui->lblVersionSummary->setText(verText);

    QString notes = m_info.releaseNotes.trimmed();
    if (notes.isEmpty()) {
        notes = QStringLiteral("New maintenance and stability update v%1 for the v%2.x series.")
                    .arg(m_info.latestVersion)
                    .arg(m_info.majorVersion);
    }
    ui->txtReleaseNotes->setPlainText(notes);
    ui->frameProgress->setVisible(false);

    if (m_info.isMandatory) {
        ui->btnSkipVersion->setVisible(false);
        ui->btnLater->setText(QStringLiteral("Exit"));
    }

    connect(ui->btnUpdateNow, &QPushButton::clicked, this, &UpdateDialog::onUpdateNowClicked);
    connect(ui->btnLater, &QPushButton::clicked, this, &UpdateDialog::onLaterClicked);
    connect(ui->btnSkipVersion, &QPushButton::clicked, this, &UpdateDialog::onSkipVersionClicked);
}

UpdateDialog::~UpdateDialog() {
    if (m_alive)
        *m_alive = false;
    if (m_reply) {
        m_reply->abort();
    }
    if (m_applyThread.joinable()) {
        m_applyThread.join();
    }
    delete ui;
}

void UpdateDialog::closeEvent(QCloseEvent *event) {
    if (m_applyingUpdate.load()) {
        event->ignore();
        return;
    }
    QDialog::closeEvent(event);
}

void UpdateDialog::onLaterClicked() {
    if (m_applyingUpdate.load())
        return;
    if (m_reply) {
        m_reply->abort();
        return;
    }
    if (m_info.isMandatory) {
        m_shouldExitApp = true;
        accept();
        return;
    }
    reject();
}

void UpdateDialog::onSkipVersionClicked() {
    QSettings settings(QStringLiteral("now2media"), m_info.appId);
    settings.setValue(QStringLiteral("updater/skipped_version"), m_info.latestVersion);
    settings.sync();
    reject();
}

void UpdateDialog::onUpdateNowClicked() {
    // 1. Preferred path: Delegate update to installed Now2Media Launcher
    const QString launcherExe = AppUpdater::installedLauncherPath();
    if (!launcherExe.isEmpty() && QFile::exists(launcherExe)) {
        QStringList args = {
            QStringLiteral("--update"), m_info.appId,
            QStringLiteral("--major"), QString::number(m_info.majorVersion),
            QStringLiteral("--relaunch"),
            QStringLiteral("--wait-pid"), QString::number(QCoreApplication::applicationPid())
        };
        if (QProcess::startDetached(launcherExe, args, QFileInfo(launcherExe).absolutePath())) {
            m_shouldExitApp = true;
            accept();
            return;
        }
    }

    // 2. Standalone fallback if Now2Media Launcher is not yet installed on this machine
    startDirectFallbackUpdate();
}

void UpdateDialog::startDirectFallbackUpdate() {
    if (m_info.downloadUrl.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Update Error"), QStringLiteral("Download URL is missing."));
        return;
    }

    ui->btnUpdateNow->setEnabled(false);
    ui->btnSkipVersion->setEnabled(false);
    ui->btnLater->setText(QStringLiteral("Cancel"));
    ui->frameProgress->setVisible(true);
    ui->progressBar->setValue(0);
    ui->lblDownloadStatus->setText(QStringLiteral("Downloading %1 v%2...").arg(m_info.productName, m_info.latestVersion));

    const QString urlPath = QUrl(m_info.downloadUrl).path().toLower();
    const QString ext = urlPath.endsWith(QStringLiteral(".zip"))
                            ? QStringLiteral(".zip")
                            : QStringLiteral(".tar.gz");
    const QString tmpPath = QDir::tempPath() + QStringLiteral("/%1_upd_%2%3")
                                                   .arg(m_info.appId)
                                                   .arg(QDateTime::currentMSecsSinceEpoch())
                                                   .arg(ext);

    m_tempFile = std::make_unique<QFile>(tmpPath);
    if (!m_tempFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ui->btnUpdateNow->setEnabled(true);
        QMessageBox::critical(this, QStringLiteral("File Error"), QStringLiteral("Cannot write temporary update file."));
        return;
    }

    QNetworkRequest req{QUrl(m_info.downloadUrl)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    req.setRawHeader("Cache-Control", "no-cache, no-store");
    m_reply = m_nam->get(req);

    connect(m_reply, &QNetworkReply::readyRead, this, [this]() {
        if (m_tempFile && m_reply) {
            m_tempFile->write(m_reply->readAll());
        }
    });

    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 recv, qint64 tot) {
        if (tot > 0) {
            int pct = static_cast<int>((recv * 92) / tot);
            ui->progressBar->setValue(pct);
            ui->lblDownloadStatus->setText(
                QStringLiteral("Downloading: %1 MB / %2 MB")
                    .arg(recv / (1024.0 * 1024.0), 0, 'f', 1)
                    .arg(tot / (1024.0 * 1024.0), 0, 'f', 1));
        }
    });

    connect(m_reply, &QNetworkReply::finished, this, [this, tmpPath]() {
        if (!m_reply) return;
        const auto err = m_reply->error();
        const QString errStr = m_reply->errorString();
        m_reply->deleteLater();
        m_reply = nullptr;

        if (m_tempFile) {
            m_tempFile->flush();
            m_tempFile->close();
        }

        if (err != QNetworkReply::NoError) {
            QFile::remove(tmpPath);
            ui->btnUpdateNow->setEnabled(true);
            ui->btnSkipVersion->setEnabled(!m_info.isMandatory);
            ui->btnLater->setText(m_info.isMandatory ? QStringLiteral("Exit") : QStringLiteral("Later"));
            ui->frameProgress->setVisible(false);
            if (err != QNetworkReply::OperationCanceledError) {
                QMessageBox::critical(this, QStringLiteral("Download Failed"), errStr);
            }
            return;
        }

        if (m_applyThread.joinable()) {
            m_applyThread.join();
        }

        m_applyingUpdate = true;
        ui->btnLater->setEnabled(false);
        ui->progressBar->setValue(96);
        ui->lblDownloadStatus->setText(
            m_info.sha256.isEmpty()
                ? QStringLiteral("Applying update...")
                : QStringLiteral("Verifying checksum and applying update..."));

        const AppUpdateInfo infoCopy = m_info;
        const QString appDir = QCoreApplication::applicationDirPath();
        const QString appFilePath = QCoreApplication::applicationFilePath();
        const auto alive = m_alive;
        QPointer<UpdateDialog> self(this);

        m_applyThread = std::thread([self, alive, infoCopy, tmpPath, appDir, appFilePath]() {
            QString failTitle = QStringLiteral("Update Error");
            QString failErr;
            QString relaunchExe;
            bool ok = true;

            if (!infoCopy.sha256.isEmpty()) {
                QFile hf(tmpPath);
                if (!hf.open(QIODevice::ReadOnly)) {
                    ok = false;
                    failTitle = QStringLiteral("Checksum Error");
                    failErr = QStringLiteral("Cannot open downloaded package for SHA-256 verification.");
                } else {
                    QCryptographicHash h(QCryptographicHash::Sha256);
                    h.addData(&hf);
                    hf.close();
                    if (QString::fromLatin1(h.result().toHex()).toLower() != infoCopy.sha256.toLower()) {
                        ok = false;
                        failTitle = QStringLiteral("Checksum Error");
                        failErr = QStringLiteral("Downloaded package failed SHA-256 verification.");
                    }
                }
            }

            if (ok) {
                ok = applyStandaloneUpdateArchive(infoCopy, tmpPath, appDir, appFilePath, &failErr, &relaunchExe);
            }
            QFile::remove(tmpPath);

            if (!alive->load() || !qApp)
                return;

            QMetaObject::invokeMethod(
                qApp,
                [self, alive, ok, failTitle, failErr, relaunchExe, appDir]() {
                    if (!alive->load() || !self)
                        return;
                    self->m_applyingUpdate = false;
                    self->ui->btnLater->setEnabled(true);
                    if (!ok) {
                        self->ui->btnUpdateNow->setEnabled(true);
                        self->ui->btnSkipVersion->setEnabled(!self->m_info.isMandatory);
                        self->ui->btnLater->setText(self->m_info.isMandatory ? QStringLiteral("Exit") : QStringLiteral("Later"));
                        self->ui->frameProgress->setVisible(false);
                        QMessageBox::critical(self, failTitle, failErr);
                        return;
                    }
                    if (!relaunchExe.isEmpty()) {
                        QProcess::startDetached(relaunchExe, {}, appDir);
                    }
                    self->m_shouldExitApp = true;
                    self->accept();
                },
                Qt::QueuedConnection);
        });
    });
}

static bool copyTreeWithWinRename(const QString &srcDir, const QString &dstDir) {
    QDir s(srcDir);
    if (!s.exists()) return false;
    QDir().mkpath(dstDir);
    const QFileInfoList items = s.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    for (const QFileInfo &fi : items) {
        const QString target = dstDir + QLatin1Char('/') + fi.fileName();
        if (fi.isSymLink()) {
#ifndef _WIN32
            std::error_code ec;
            const auto linkTarget = std::filesystem::read_symlink(fi.absoluteFilePath().toStdString(), ec);
            if (ec)
                return false;
            std::filesystem::remove(target.toStdString(), ec);
            ec.clear();
            std::filesystem::create_symlink(linkTarget, target.toStdString(), ec);
            if (ec)
                return false;
#else
            QFile::remove(target);
            if (!QFile::link(fi.symLinkTarget(), target))
                return false;
#endif
        } else if (fi.isDir()) {
            if (!copyTreeWithWinRename(fi.absoluteFilePath(), target)) return false;
        } else {
            if (QFile::exists(target) && !QFile::remove(target)) {
                const QString bak = target + QStringLiteral(".old_bak");
                QFile::remove(bak);
                QFile::rename(target, bak);
            }
            if (!QFile::copy(fi.absoluteFilePath(), target)) return false;
            QFile::setPermissions(target, fi.permissions());
        }
    }
    return true;
}

bool UpdateDialog::applyStandaloneUpdateArchive(const AppUpdateInfo &info,
                                                const QString &archivePath,
                                                const QString &appDir,
                                                const QString &appFilePath,
                                                QString *errorOut,
                                                QString *relaunchExeOut) {
    const QString tempExtract = QDir::tempPath() + QStringLiteral("/now2_sa_ext_%1").arg(QDateTime::currentMSecsSinceEpoch());
    QDir().mkpath(tempExtract);

    bool extracted = false;
#ifdef _WIN32
    {
        QProcess tarProc;
        tarProc.start(QStringLiteral("tar.exe"),
                      {QStringLiteral("-xf"), QDir::toNativeSeparators(archivePath),
                       QStringLiteral("-C"), QDir::toNativeSeparators(tempExtract)});
        if (tarProc.waitForFinished(300000) &&
            tarProc.exitStatus() == QProcess::NormalExit &&
            tarProc.exitCode() == 0) {
            extracted = true;
        }
    }
    if (!extracted) {
        QProcess ps;
        const QString cmd = QStringLiteral("Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force")
                                .arg(QDir::toNativeSeparators(archivePath).replace('\'', QStringLiteral("''")),
                                     QDir::toNativeSeparators(tempExtract).replace('\'', QStringLiteral("''")));
        ps.start(QStringLiteral("powershell.exe"),
                 {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-Command"), cmd});
        if (ps.waitForFinished(300000) &&
            ps.exitStatus() == QProcess::NormalExit &&
            ps.exitCode() == 0) {
            extracted = true;
        }
    }
#else
    QProcess tarProc;
    tarProc.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), archivePath, QStringLiteral("-C"), tempExtract});
    if (tarProc.waitForFinished(300000) &&
        tarProc.exitStatus() == QProcess::NormalExit &&
        tarProc.exitCode() == 0) {
        extracted = true;
    }
#endif

    if (!extracted) {
        QDir(tempExtract).removeRecursively();
        if (errorOut) *errorOut = QStringLiteral("Failed to extract update archive.");
        return false;
    }

    QString contentDir = tempExtract;
    const QFileInfoList top = QDir(tempExtract).entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries);
    if (top.size() == 1 && top.first().isDir()) {
        contentDir = top.first().absoluteFilePath();
    }

    {
        QJsonObject mfObj;
        mfObj[QStringLiteral("app_id")]            = info.appId;
        mfObj[QStringLiteral("product_code")]      = info.productCode;
        mfObj[QStringLiteral("installed_version")] = info.latestVersion;
        mfObj[QStringLiteral("major_version")]     = info.majorVersion;
        mfObj[QStringLiteral("installed_at")]      = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        QFile mf(contentDir + QStringLiteral("/now2_manifest.json"));
        if (mf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            mf.write(QJsonDocument(mfObj).toJson(QJsonDocument::Indented));
            mf.close();
        }
    }

#ifdef _WIN32
    bool ok = copyTreeWithWinRename(contentDir, appDir);
    QDir(tempExtract).removeRecursively();
    if (!ok) {
        if (errorOut) *errorOut = QStringLiteral("Could not write updated files to ") + appDir;
        return false;
    }
    const QString exePath = appDir + QLatin1Char('/') + info.appId + QStringLiteral(".exe");
    if (relaunchExeOut) {
        *relaunchExeOut = QFile::exists(exePath) ? exePath : appFilePath;
    }
    return true;
#else
    QFileInfo dirInfo(appDir);
    bool ok = false;
    if (dirInfo.isWritable()) {
        ok = copyTreeWithWinRename(contentDir, appDir);
    } else {
        QProcess pk;
        const QString script = QStringLiteral("cp -a --remove-destination --no-preserve=ownership \"$1/.\" \"$2/\"");
        QStringList args = {QStringLiteral("-c"), script, QStringLiteral("sh"), contentDir, appDir};
        if (geteuid() == 0) pk.start(QStringLiteral("sh"), args);
        else pk.start(QStringLiteral("pkexec"), QStringList{QStringLiteral("sh")} + args);
        if (pk.waitForFinished(-1) &&
            pk.exitStatus() == QProcess::NormalExit &&
            pk.exitCode() == 0) {
            ok = true;
        }
    }
    QDir(tempExtract).removeRecursively();
    if (!ok) {
        if (errorOut) *errorOut = QStringLiteral("Administrator permission required to update ") + appDir;
        return false;
    }
    const QString wrapperPath = appDir + QLatin1Char('/') + info.appId;
    if (relaunchExeOut) {
        *relaunchExeOut = QFile::exists(wrapperPath) ? wrapperPath : appFilePath;
    }
    return true;
#endif
}
