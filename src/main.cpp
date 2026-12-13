#include "AppUpdater.h"
#include "LLicenseManager.h"
#include "MainWindow.h"
#include "SplashWidget.h"
#if __has_include("SdkLicense.h")
#include "SdkLicense.h"
#define NOW2MIX_HAS_SDK_LICENSE 1
#endif

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QIcon>
#include <QOpenGLWidget>
#include <QPalette>
#include <QPixmap>
#include <QProcess>
#include <QProxyStyle>
#include <QSettings>
#include <QStyleFactory>
#include <QSurfaceFormat>
#include <QtGlobal>
#include <cstring>
#include <fcntl.h>
#include <signal.h>

#ifndef _WIN32
#include <execinfo.h>
#include <unistd.h>
#endif

static void now2mixMessageHandler(QtMsgType /*type*/,
                                  const QMessageLogContext & /*ctx*/,
                                  const QString &msg) {
  if (msg.contains(QStringLiteral("QPainter::restore: Unbalanced")))
    return;
  fprintf(stderr, "%s\n", msg.toLocal8Bit().constData());
}

static char g_crashLogPath[512] = {0};

#ifndef _WIN32
static void crashSignalHandler(int sig) {
  int fd = open(g_crashLogPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd >= 0) {
    const char *sigName = "UNKNOWN";
    if (sig == SIGSEGV)
      sigName = "SIGSEGV";
    else if (sig == SIGFPE)
      sigName = "SIGFPE";
    else if (sig == SIGILL)
      sigName = "SIGILL";
    else if (sig == SIGABRT)
      sigName = "SIGABRT";
    else if (sig == SIGBUS)
      sigName = "SIGBUS";
    else if (sig == SIGSYS)
      sigName = "SIGSYS";

    size_t sigLen = 0;
    while (sigName[sigLen] != '\0')
      ++sigLen;
    (void)write(fd, "Signal: ", 8);
    (void)write(fd, sigName, sigLen);
    (void)write(fd, "\nStack trace:\n", 14);
    void *array[32];
    int size = backtrace(array, 32);
    if (size > 0) {
      backtrace_symbols_fd(array, size, fd);
    }
    close(fd);
  }

  signal(sig, SIG_DFL);
  kill(getpid(), sig);
}
#endif

static QIcon buildSmoothAppIcon() {
  QIcon ic;
  const QPixmap base(QStringLiteral(":/icon-mix.png"));
  if (!base.isNull()) {
    for (int sz : {16, 24, 32, 48, 64, 96, 128, 256}) {
      ic.addPixmap(
          base.scaled(sz, sz, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
  } else {
    ic = QIcon(QStringLiteral(":/icon-mix.png"));
  }
  return ic;
}

class StudioFusionStyle final : public QProxyStyle {
public:
  StudioFusionStyle()
      : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

  int styleHint(StyleHint hint, const QStyleOption *opt = nullptr,
                const QWidget *widget = nullptr,
                QStyleHintReturn *returnData = nullptr) const override {
    if (hint == QStyle::SH_DialogButtonBox_ButtonsHaveIcons) {
      if (widget && widget->window() &&
          widget->window()->inherits("QFileDialog"))
        return QProxyStyle::styleHint(hint, opt, widget, returnData);
      return 0;
    }
    return QProxyStyle::styleHint(hint, opt, widget, returnData);
  }

  int pixelMetric(PixelMetric metric, const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr) const override {
    if (metric == QStyle::PM_MessageBoxIconSize) {
      return 48;
    }
    return QProxyStyle::pixelMetric(metric, option, widget);
  }

  QIcon standardIcon(StandardPixmap standardIcon,
                     const QStyleOption *option = nullptr,
                     const QWidget *widget = nullptr) const override {
    switch (standardIcon) {
    case QStyle::SP_MessageBoxInformation:
    case QStyle::SP_MessageBoxWarning:
    case QStyle::SP_MessageBoxCritical:
    case QStyle::SP_MessageBoxQuestion:
    case QStyle::SP_TitleBarMenuButton: {
      if (m_appIcon.isNull())
        m_appIcon = buildSmoothAppIcon();
      return m_appIcon;
    }
    default:
      break;
    }
    return QProxyStyle::standardIcon(standardIcon, option, widget);
  }

private:
  mutable QIcon m_appIcon;
};

int main(int argc, char *argv[]) {
  qInstallMessageHandler(now2mixMessageHandler);

#if !defined(_WIN32) && !defined(__APPLE__)
  qputenv("QT_QPA_PLATFORM", "xcb");
  qputenv("QSG_RHI_BACKEND", "opengl");

  QSurfaceFormat format;
  format.setRenderableType(QSurfaceFormat::OpenGL);
  format.setProfile(QSurfaceFormat::CompatibilityProfile);
  QSurfaceFormat::setDefaultFormat(format);
#elif defined(_WIN32)
  qputenv("QSG_RHI_BACKEND", "opengl");

  QSurfaceFormat format;
  format.setRenderableType(QSurfaceFormat::OpenGL);
  format.setProfile(QSurfaceFormat::CompatibilityProfile);
  format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
  format.setSwapInterval(0);
  QSurfaceFormat::setDefaultFormat(format);
#endif

  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  (void)&QOpenGLWidget::staticMetaObject;

  QApplication a(argc, argv);
  a.setOrganizationName("now2media");
  a.setApplicationName("now2mix");
  a.setApplicationVersion(QStringLiteral(APP_VERSION));
  a.setWindowIcon(buildSmoothAppIcon());

#ifndef _WIN32
  {
    QString configRoot = QDir::homePath() + "/.config/now2media";
    QDir().mkpath(configRoot + "/now2mix");
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope,
                       configRoot);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configRoot);

    QString dataHome = qEnvironmentVariable("XDG_DATA_HOME");
    if (dataHome.isEmpty()) {
      dataHome = QDir::homePath() + "/.local/share";
    }
    QString mimePkg = dataHome + "/mime/packages/now2mix.xml";
    if (!QFile::exists(mimePkg)) {
      QDir().mkpath(dataHome + "/mime/packages");
      QString xmlPath = QCoreApplication::applicationDirPath() + "/now2mix.xml";
      if (QFile::exists(xmlPath)) {
        QFile::copy(xmlPath, mimePkg);
      } else if (QFile::exists(":/now2mix.xml")) {
        QFile::copy(":/now2mix.xml", mimePkg);
        QFile::setPermissions(
            mimePkg, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                         QFileDevice::ReadGroup | QFileDevice::ReadOther);
      }

      const QStringList themes = {"hicolor", "breeze", "breeze-dark"};
      const QStringList sizes = {"16x16", "22x22",   "32x32",  "48x48",
                                 "64x64", "128x128", "256x256"};
      for (const QString &theme : themes) {
        QString themeBase = dataHome + "/icons/" + theme;
        QDir().mkpath(themeBase + "/scalable/mimetypes");
        QFile::copy(
            ":/icons/n2mix.svg",
            themeBase +
                "/scalable/mimetypes/application-x-now2mix-project.svg");

        for (const QString &sz : sizes) {
          QDir().mkpath(themeBase + "/" + sz + "/mimetypes");
          QFile::copy(":/icons/n2mix.png",
                      themeBase + "/" + sz +
                          "/mimetypes/application-x-now2mix-project.png");
        }

        if (theme != "hicolor") {
          for (const QString &bsz :
               {"16", "22", "32", "48", "64", "128", "256"}) {
            QString bDir = themeBase + "/mimetypes/" + bsz;
            QDir().mkpath(bDir);
            QFile::copy(":/icons/n2mix.png",
                        bDir + "/application-x-now2mix-project.png");
          }
          QString bScalable = themeBase + "/mimetypes/scalable";
          QDir().mkpath(bScalable);
          QFile::copy(":/icons/n2mix.svg",
                      bScalable + "/application-x-now2mix-project.svg");
        }
      }

      QProcess::startDetached("update-mime-database", {dataHome + "/mime"});
      QProcess::startDetached("kbuildsycoca6", {"--noincremental"});
      QProcess::startDetached("kbuildsycoca5", {"--noincremental"});
    }
  }
#else
  {
    QString appPath =
        QDir::toNativeSeparators(QCoreApplication::applicationFilePath());

    QSettings regExtProject("HKEY_CURRENT_USER\\Software\\Classes\\.n2mix",
                            QSettings::NativeFormat);
    regExtProject.setValue(".", "Now2Mix.Project");
    regExtProject.setValue("Content Type", "application/x-now2mix-project");

    QSettings regProj("HKEY_CURRENT_USER\\Software\\Classes\\Now2Mix.Project",
                      QSettings::NativeFormat);
    regProj.setValue(".", "Now2Mix Project");
    regProj.setValue("DefaultIcon/.", QString("\"%1\",1").arg(appPath));
    regProj.setValue("shell/open/command/.",
                     QString("\"%1\" \"%2\"").arg(appPath, "%1"));
  }
#endif

#ifndef _WIN32
  {
    QString path = QDir::homePath() + "/.now2mix_crash.log";
    strncpy(g_crashLogPath, path.toUtf8().constData(),
            sizeof(g_crashLogPath) - 1);

    signal(SIGSEGV, crashSignalHandler);
    signal(SIGFPE, crashSignalHandler);
    signal(SIGILL, crashSignalHandler);
    signal(SIGABRT, crashSignalHandler);
#ifdef SIGBUS
    signal(SIGBUS, crashSignalHandler);
#endif
#ifdef SIGSYS
    signal(SIGSYS, crashSignalHandler);
#endif
  }
#endif

  // Dark Fusion theme
  a.setStyle(new StudioFusionStyle());
  QPalette darkPalette;
  darkPalette.setColor(QPalette::Window, QColor(18, 20, 26));
  darkPalette.setColor(QPalette::WindowText, QColor(232, 235, 242));
  darkPalette.setColor(QPalette::Base, QColor(13, 15, 20));
  darkPalette.setColor(QPalette::AlternateBase, QColor(22, 25, 33));
  darkPalette.setColor(QPalette::ToolTipBase, QColor(24, 27, 36));
  darkPalette.setColor(QPalette::ToolTipText, QColor(244, 244, 245));
  darkPalette.setColor(QPalette::Text, QColor(232, 235, 242));
  darkPalette.setColor(QPalette::Button, QColor(30, 34, 44));
  darkPalette.setColor(QPalette::ButtonText, QColor(228, 231, 239));
  darkPalette.setColor(QPalette::BrightText, Qt::red);
  darkPalette.setColor(QPalette::Link, QColor(56, 189, 248));
  darkPalette.setColor(QPalette::Highlight, QColor(234, 88, 12));
  darkPalette.setColor(QPalette::HighlightedText, Qt::white);
  a.setPalette(darkPalette);

  a.setStyleSheet(R"(
        QMenuBar {
            background-color: #161820;
            color: #d4d8e2;
            border-bottom: 1px solid #262a36;
            padding: 1px 4px;
        }
        QMenuBar::item {
            background: transparent;
            padding: 4px 10px;
            border-radius: 3px;
        }
        QMenuBar::item:selected {
            background-color: #252936;
            color: #ffffff;
        }
        QMenu {
            background-color: #181b24;
            color: #e4e7ef;
            border: 1px solid #323748;
            padding: 4px;
        }
        QMenu::item {
            padding: 5px 22px 5px 12px;
            border-radius: 3px;
        }
        QMenu::item:selected {
            background-color: #c2410c;
            color: #ffffff;
        }
        QMenu::separator {
            height: 1px;
            background: #2b3040;
            margin: 4px 6px;
        }
        QPushButton {
            background-color: #1e222e;
            color: #dce0ea;
            border: 1px solid #313748;
            border-radius: 4px;
            padding: 4px 8px;
        }
        #ChannelCardWidget QPushButton, #AudioStripWidget QPushButton {
            padding: 2px 4px;
        }
        QPushButton:hover {
            background-color: #292e3e;
            border-color: #495168;
            color: #ffffff;
        }
        QPushButton:pressed {
            background-color: #141720;
        }
        QPushButton:disabled {
            background-color: #151820;
            color: #4d5364;
            border-color: #222632;
        }
        QLineEdit {
            background-color: #10131a;
            color: #e4e7ef;
            border: 1px solid #2d3242;
            border-radius: 4px;
            padding: 2px 6px;
        }
        QLineEdit:hover {
            border-color: #464e66;
        }
        QComboBox QAbstractItemView {
            background-color: #161922;
            color: #e4e7ef;
            border: 1px solid #353b4d;
            selection-background-color: #c2410c;
            selection-color: #ffffff;
        }
        QGroupBox {
            background-color: #151821;
            border: 1px solid #2a2f3d;
            border-radius: 6px;
            margin-top: 10px;
            font-weight: bold;
            color: #e4e7ef;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 10px;
            padding: 0 5px;
            color: #b8becf;
        }
        QSplitter::handle {
            background-color: #1d202b;
        }
        QSplitter::handle:vertical {
            height: 4px;
            border-top: 1px solid #272c3a;
            border-bottom: 1px solid #0b0d12;
        }
        QSplitter::handle:hover {
            background-color: #ea580c;
        }
        QScrollBar:vertical {
            background: #0e1016;
            width: 10px;
            margin: 0px;
        }
        QScrollBar::handle:vertical {
            background: #2a2f3e;
            min-height: 24px;
            border-radius: 4px;
            margin: 2px;
        }
        QScrollBar::handle:vertical:hover {
            background: #3d4459;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0px;
        }
        QScrollBar:horizontal {
            background: #0e1016;
            height: 10px;
            margin: 0px;
        }
        QScrollBar::handle:horizontal {
            background: #2a2f3e;
            min-width: 24px;
            border-radius: 4px;
            margin: 2px;
        }
        QScrollBar::handle:horizontal:hover {
            background: #3d4459;
        }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
            width: 0px;
        }
        QTabWidget::pane {
            border: 1px solid #2c3140;
            border-radius: 4px;
            background-color: #141720;
        }
        QTabBar::tab {
            background: #1a1d27;
            color: #9da3b4;
            border: 1px solid #2c3140;
            padding: 6px 14px;
            margin-right: 2px;
            border-top-left-radius: 4px;
            border-top-right-radius: 4px;
        }
        QTabBar::tab:selected {
            background: #252b3b;
            color: #f97316;
            border-bottom-color: #252b3b;
            font-weight: bold;
        }
        QToolTip {
            color: #f4f4f5;
            background-color: #181b24;
            border: 1px solid #3f465a;
            border-radius: 4px;
            padding: 3px 7px;
        }
    )");

  SplashWidget *splash = new SplashWidget();
  splash->setWindowFlags(Qt::Window | Qt::FramelessWindowHint |
                         Qt::WindowStaysOnTopHint);
  splash->show();
  QApplication::processEvents();

  // Otomatik güncelleme denetimi (Aynı Major Sürüm İzolasyonlu)
  if (AppUpdater::checkAtStartup("NOW2MIX", "now2mix", splash)) {
    splash->deleteLater();
    return 0;
  }

  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < 1500) {
    QApplication::processEvents();
  }

#ifdef NOW2MIX_HAS_SDK_LICENSE
  now2sdk::LLicenseManager::initialize(now2mix::kSdkLicenseData);
#endif

  MainWindow w;
  w.show();

  const QStringList args = a.arguments();
  for (int i = 1; i < args.size(); ++i) {
    const QString &arg = args.at(i);
#ifdef _WIN32
    const bool isSwitch = arg.startsWith('-') || arg.startsWith('/');
#else
    const bool isSwitch = arg.startsWith('-');
#endif
    if (!isSwitch) {
      if (w.openFile(arg)) {
        break;
      }
    }
  }

  splash->close();
  splash->deleteLater();

#ifndef _WIN32
  signal(SIGSEGV, crashSignalHandler);
  signal(SIGFPE, crashSignalHandler);
  signal(SIGILL, crashSignalHandler);
  signal(SIGABRT, crashSignalHandler);
#ifdef SIGBUS
  signal(SIGBUS, crashSignalHandler);
#endif
#ifdef SIGSYS
  signal(SIGSYS, crashSignalHandler);
#endif
#endif

  return a.exec();
}
