#include "AppUpdater.h"
#include "UpdateDialog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QSslError>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QWidget>

namespace {
struct ParsedSemVer {
  int major = 0;
  int minor = 0;
  int patch = 0;
  bool valid = false;

  static ParsedSemVer parse(const QString &raw) {
    ParsedSemVer v;
    QString s = raw.trimmed();
    if (s.startsWith('v') || s.startsWith('V'))
      s.remove(0, 1);
    static const QRegularExpression re(
        QStringLiteral("^(\\d+)(?:\\.(\\d+))?(?:\\.(\\d+))?"));
    QRegularExpressionMatch m = re.match(s);
    if (!m.hasMatch())
      return v;
    v.major = m.captured(1).toInt();
    v.minor = m.captured(2).isEmpty() ? 0 : m.captured(2).toInt();
    v.patch = m.captured(3).isEmpty() ? 0 : m.captured(3).toInt();
    v.valid = true;
    return v;
  }

  bool isStrictlyNewerSameMajor(const ParsedSemVer &current) const {
    if (!valid || !current.valid)
      return false;
    if (major != current.major)
      return false; // Never cross major versions (e.g. v0.x -> v1.x forbidden)
    if (minor != current.minor)
      return minor > current.minor;
    return patch > current.patch;
  }
};

void cleanupOldBakFilesInAppDir() {
  const QString appDir = QCoreApplication::applicationDirPath();
  QDirIterator it(appDir, QStringList{QStringLiteral("*.old_bak")}, QDir::Files,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    QFile::remove(it.next());
  }
}

void syncSelfManifestIfWritable(const QString &productCode,
                                const QString &appId, const QString &ver,
                                int major) {
  const QString appDir = QCoreApplication::applicationDirPath();
  if (QFile::exists(appDir + QStringLiteral("/CMakeCache.txt")) ||
      QFile::exists(appDir + QStringLiteral("/../CMakeCache.txt"))) {
    return;
  }
  const QString mfPath = appDir + QStringLiteral("/now2_manifest.json");
  QFileInfo dirFi(appDir);
  if (!dirFi.isWritable())
    return;

  QJsonObject obj;
  obj[QStringLiteral("app_id")] = appId;
  obj[QStringLiteral("product_code")] = productCode;
  obj[QStringLiteral("installed_version")] = ver;
  obj[QStringLiteral("major_version")] = major;
  obj[QStringLiteral("updated_at")] =
      QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

  QFile f(mfPath);
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    f.close();
  }
}
} // namespace

QString AppUpdater::currentAppVersion() {
#ifdef APP_VERSION
  return QStringLiteral(APP_VERSION);
#else
  return QStringLiteral("0.1.0");
#endif
}

QString AppUpdater::installedLauncherPath() {
#ifdef _WIN32
  QString pf = qEnvironmentVariable("ProgramW6432");
  if (pf.isEmpty()) {
    pf = qEnvironmentVariable("ProgramFiles",
                              QStringLiteral("C:/Program Files"));
  }
  return QDir::fromNativeSeparators(pf) +
         QStringLiteral("/now2media/now2launcher/now2launcher.exe");
#else
  return QStringLiteral("/opt/now2media/now2launcher/now2launcher");
#endif
}

bool AppUpdater::checkAtStartup(const QString &productCode,
                                const QString &appId, QWidget *splashWidget) {
  cleanupOldBakFilesInAppDir();

  const QString curVerStr = currentAppVersion();
  const ParsedSemVer localVer = ParsedSemVer::parse(curVerStr);
  if (!localVer.valid) {
    return false;
  }

  syncSelfManifestIfWritable(productCode, appId,
                             QStringLiteral("%1.%2.%3")
                                 .arg(localVer.major)
                                 .arg(localVer.minor)
                                 .arg(localVer.patch),
                             localVer.major);

#ifdef _WIN32
  const QString osTag = QStringLiteral("windows");
#elif defined(__APPLE__)
  const QString osTag = QStringLiteral("mac");
#else
  const QString osTag = QStringLiteral("linux");
#endif

  QUrl url(QStringLiteral("https://now2media.com/"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("action"), QStringLiteral("check"));
  query.addQueryItem(QStringLiteral("product_code"), productCode);
  query.addQueryItem(QStringLiteral("app_id"), appId);
  query.addQueryItem(QStringLiteral("current_version"), curVerStr);
  query.addQueryItem(QStringLiteral("major_version"),
                     QString::number(localVer.major));
  query.addQueryItem(QStringLiteral("os"), osTag);
  url.setQuery(query);

  QNetworkAccessManager nam;
  QNetworkRequest req(url);
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);
  req.setHeader(QNetworkRequest::UserAgentHeader,
                QStringLiteral("%1/%2").arg(appId, curVerStr));

  QEventLoop loop;
  QTimer timeoutTimer;
  timeoutTimer.setSingleShot(true);

  QNetworkReply *reply = nam.get(req);
  QObject::connect(
      reply, &QNetworkReply::sslErrors, reply,
      qOverload<const QList<QSslError> &>(&QNetworkReply::ignoreSslErrors));
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QObject::connect(&timeoutTimer, &QTimer::timeout, [&]() {
    if (reply && reply->isRunning()) {
      reply->abort();
    }
    loop.quit();
  });

  timeoutTimer.start(3000);
  loop.exec();
  timeoutTimer.stop();

  if (reply->error() != QNetworkReply::NoError) {
    reply->deleteLater();
    return false;
  }

  const QByteArray raw = reply->readAll();
  reply->deleteLater();

  QJsonParseError jerr;
  const QJsonDocument doc = QJsonDocument::fromJson(raw, &jerr);
  if (jerr.error != QJsonParseError::NoError || !doc.isObject()) {
    return false;
  }

  const QJsonObject root = doc.object();
  if (!root.value(QStringLiteral("success")).toBool()) {
    return false;
  }

  const QJsonObject data = root.value(QStringLiteral("data")).toObject();
  if (!data.value(QStringLiteral("update_available")).toBool()) {
    return false;
  }

  const QString latestVerStr =
      data.value(QStringLiteral("latest_version")).toString();
  const ParsedSemVer remoteVer = ParsedSemVer::parse(latestVerStr);

  // Client-side Double Guard: Strictly forbid cross-major updates (v0.x.x ->
  // v1.x.x blocked)
  if (!remoteVer.isStrictlyNewerSameMajor(localVer)) {
    return false;
  }

  const bool isMandatory = data.value(QStringLiteral("is_mandatory")).toBool();
  if (!isMandatory) {
    QSettings settings(QStringLiteral("now2media"), appId);
    if (settings.value(QStringLiteral("updater/skipped_version")).toString() ==
        latestVerStr) {
      return false;
    }
  }

  AppUpdateInfo info;
  info.productCode = productCode;
  info.appId = appId;
  info.productName = data.value(QStringLiteral("product_name")).toString(appId);
  info.currentVersion = curVerStr;
  info.latestVersion = latestVerStr;
  info.majorVersion = localVer.major;
  info.downloadUrl = data.value(QStringLiteral("download_url")).toString();
  info.fileSize = data.value(QStringLiteral("file_size")).toString();
  info.sha256 = data.value(QStringLiteral("sha256")).toString();
  info.releaseNotes = data.value(QStringLiteral("release_notes")).toString();
  info.isMandatory = isMandatory;

  if (info.downloadUrl.isEmpty()) {
    return false;
  }

  const bool wasSplashVisible = (splashWidget && splashWidget->isVisible());
  if (wasSplashVisible) {
    splashWidget->hide();
  }

  UpdateDialog dlg(info);
  dlg.exec();

  if (dlg.shouldExitApplication()) {
    return true;
  }

  if (wasSplashVisible && splashWidget) {
    splashWidget->show();
  }
  return false;
}
