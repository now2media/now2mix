#pragma once

#include "AppUpdater.h"
#include <QDialog>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <atomic>
#include <memory>
#include <thread>

QT_BEGIN_NAMESPACE
namespace Ui { class UpdateDialog; }
QT_END_NAMESPACE

class UpdateDialog : public QDialog {
    Q_OBJECT

public:
    explicit UpdateDialog(const AppUpdateInfo &info, QWidget *parent = nullptr);
    ~UpdateDialog() override;

    bool shouldExitApplication() const { return m_shouldExitApp; }

private slots:
    void onUpdateNowClicked();
    void onLaterClicked();
    void onSkipVersionClicked();

protected:
    void closeEvent(class QCloseEvent *event) override;

private:
    void startDirectFallbackUpdate();
    static bool applyStandaloneUpdateArchive(const AppUpdateInfo &info,
                                           const QString &archivePath,
                                           const QString &appDir,
                                           const QString &appFilePath,
                                           QString *errorOut,
                                           QString *relaunchExeOut);

    Ui::UpdateDialog *ui;
    AppUpdateInfo m_info;
    QNetworkAccessManager *m_nam;
    QNetworkReply *m_reply = nullptr;
    std::unique_ptr<QFile> m_tempFile;
    bool m_shouldExitApp = false;
    std::atomic<bool> m_applyingUpdate{false};
    std::shared_ptr<std::atomic<bool>> m_alive =
        std::make_shared<std::atomic<bool>>(true);
    std::thread m_applyThread;
};
