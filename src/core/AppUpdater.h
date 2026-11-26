#pragma once

#include <QString>

class QWidget;

struct AppUpdateInfo {
    QString productCode;
    QString appId;
    QString productName;
    QString currentVersion;
    QString latestVersion;
    int majorVersion = 0;
    QString downloadUrl;
    QString fileSize;
    QString sha256;
    QString releaseNotes;
    bool isMandatory = false;
};

class AppUpdater {
public:
    static QString currentAppVersion();
    static QString installedLauncherPath();

    // Checks my.now2media.com/api/releases.php for same-major updates on startup.
    // Strict rule: v0.x.x ONLY accepts v0.x.x updates; v1.x.x ONLY accepts v1.x.x updates.
    // Returns true if an update was initiated and the application should exit immediately.
    static bool checkAtStartup(const QString &productCode,
                               const QString &appId,
                               QWidget *splashWidget = nullptr);
};
