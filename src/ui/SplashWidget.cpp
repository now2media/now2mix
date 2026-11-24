#include "SplashWidget.h"
#include "ui_SplashWidget.h"
#include <QColor>
#include <QPalette>

SplashWidget::SplashWidget(QWidget *parent)
    : QWidget(parent),
      ui(new Ui::SplashWidget) {
    ui->setupUi(this);

    QPalette p = ui->progressBar->palette();
    p.setColor(QPalette::Highlight, QColor("#284b7e"));
    ui->progressBar->setPalette(p);

#ifdef APP_VERSION
    ui->versionLabel->setText(QString("v%1").arg(APP_VERSION));
#else
    ui->versionLabel->setText("v0.1.0");
#endif
}

SplashWidget::~SplashWidget() {
    delete ui;
}
