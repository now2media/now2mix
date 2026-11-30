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

    ui->versionLabel->setText(QStringLiteral("v" APP_VERSION));
}

SplashWidget::~SplashWidget() {
    delete ui;
}
