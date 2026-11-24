#ifndef DISPLAYOUTPUTWINDOW_H
#define DISPLAYOUTPUTWINDOW_H

#include <QList>
#include <QRect>
#include <QString>
#include <QWidget>
#include <memory>

QT_BEGIN_NAMESPACE
namespace Ui {
class DisplayOutputWindow;
}
QT_END_NAMESPACE

class LObject;
class LPreview;
class LScope;
class QCloseEvent;
class QContextMenuEvent;
class QKeyEvent;
class QMouseEvent;
class QResizeEvent;
class QScreen;

class DisplayOutputWindow : public QWidget {
    Q_OBJECT

public:
    struct DetectedScreenInfo {
        int index = 0;
        QString name;
        QString label;
        QRect geometry;
        bool isPrimary = false;
    };

    explicit DisplayOutputWindow(QWidget *parent = nullptr);
    ~DisplayOutputWindow() override;

    static QList<DetectedScreenInfo> detectScreens();
    static QScreen *resolveScreen(const QString &preferredName, int preferredIndex);

    void showOnScreen(const QString &screenName, int screenIndex, bool fullscreen, const QString &title);
    void showVideoSource(LObject *source);
    void showScopes(LObject *source, int scopeTypeIndex, int intensityPercent, bool showGraticule);
    void shutdownCleanly();

signals:
    void closedByUser();
    void displayPlacementChanged(const QString &screenName, int screenIndex, bool fullscreen);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void ensureVideoInitialized();
    void ensureScopeInitialized();
    void applyPendingContent();
    void syncCanvasChildrenGeometry();
    void toggleFullscreenOnCurrentScreen();
    void moveToDetectedScreen(const DetectedScreenInfo &info, bool fullscreen);

    Ui::DisplayOutputWindow *ui;
    std::unique_ptr<LPreview> m_preview;
    std::unique_ptr<LScope> m_scope;
    bool m_previewInitialized = false;
    bool m_scopeInitialized = false;
    bool m_isScopeMode = false;
    bool m_closingInternally = false;
    bool m_fullscreen = true;
    QString m_targetScreenName;
    int m_targetScreenIndex = 1;

    LObject *m_pendingVideoSource = nullptr;
    LObject *m_pendingScopeSource = nullptr;
    int m_pendingScopeType = 0;
    int m_pendingScopeIntensity = 120;
    bool m_pendingScopeGraticule = true;
};

#endif // DISPLAYOUTPUTWINDOW_H
