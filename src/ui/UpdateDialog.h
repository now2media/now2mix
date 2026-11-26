#pragma once

#include "AppUpdater.h"
#include <QDialog>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <memory>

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

private:
    void startDirectFallbackUpdate();
    bool applyStandaloneUpdateArchive(const QString &archivePath, QString *errorOut);

    Ui::UpdateDialog *ui;
    AppUpdateInfo m_info;
    QNetworkAccessManager *m_nam;
    QNetworkReply *m_reply = nullptr;
    std::unique_ptr<QFile> m_tempFile;
    bool m_shouldExitApp = false;
};
