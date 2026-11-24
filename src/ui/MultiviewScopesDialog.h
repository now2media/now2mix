#ifndef MULTIVIEWSCOPESDIALOG_H
#define MULTIVIEWSCOPESDIALOG_H

#include <QDialog>
#include <memory>

QT_BEGIN_NAMESPACE
namespace Ui {
class MultiviewScopesDialog;
}
QT_END_NAMESPACE

class BroadcastEngine;
class LPreview;
class LScope;

class MultiviewScopesDialog : public QDialog {
    Q_OBJECT

public:
    explicit MultiviewScopesDialog(BroadcastEngine *engine, QWidget *parent = nullptr);
    ~MultiviewScopesDialog() override;

    void refreshScopeSources();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private slots:
    void onScopeSourceChanged(int index);
    void onScopeTypeChanged(int index);

private:
    void ensureViewsInitialized();
    void populateTargetScreens();
    void applyScreenFullscreen(bool fullscreen);

    Ui::MultiviewScopesDialog *ui;
    BroadcastEngine *m_engine = nullptr;
    std::unique_ptr<LPreview> m_mvPreview;
    std::unique_ptr<LScope> m_scope;
    bool m_initialized = false;
};

#endif // MULTIVIEWSCOPESDIALOG_H
