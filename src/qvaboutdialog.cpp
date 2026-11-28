#include "qvaboutdialog.h"
#include "ui_qvaboutdialog.h"

#include "qvapplication.h"
#include "nativedialogs.h"

#include <QPixmap>
#include <QShowEvent>

QVAboutDialog::QVAboutDialog(QWidget *parent) : QDialog(parent), ui(new Ui::QVAboutDialog)
{
    ui->setupUi(this);

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setWindowModality(Qt::ApplicationModal);
    setMinimumWidth(360);
    layout()->setSizeConstraint(QLayout::SetFixedSize);
    const qreal scale = devicePixelRatioF();
    auto icon = QPixmap(QStringLiteral(":/icons/Fovelle.png"))
                        .scaled(QSize(64, 64) * scale, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    icon.setDevicePixelRatio(scale);
    ui->appIconLabel->setPixmap(icon);

    connect(ui->checkForUpdatesButton, &QPushButton::clicked, this,
            &QVAboutDialog::checkForUpdatesButtonClicked);

    retranslateContent();
    ui->infoLabel2->setTextInteractionFlags(Qt::TextBrowserInteraction);
    ui->infoLabel2->setOpenExternalLinks(true);
    updateCheckForUpdatesButtonState();
}

void QVAboutDialog::retranslateContent()
{
    const QString subtitleText = tr("version %1").arg(QCoreApplication::applicationVersion());
    ui->subtitleLabel->setText(subtitleText);

    const QString labelText2 = tr(
            "Based on qView<br>"
            "Copyright © 2018–2025 jurplel and qView contributors<br>"
            R"(Fovelle modifications © 2026 <a href="https://github.com/inostarlin-passion/Fovelle">Fovelle</a> contributors<br>)"
            R"(Includes portions of commits from <a href="https://github.com/jdpurcell/qView">jdpurcell/qView</a> by jdpurcell<br><br>)"
            "Licensed under GPLv3");

    ui->infoLabel2->setText(labelText2);
}

QVAboutDialog::~QVAboutDialog()
{
    delete ui;
}

void QVAboutDialog::showEvent(QShowEvent *event)
{
    NativeDialogs::applyTheme(this);
    QDialog::showEvent(event);
}

void QVAboutDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) {
        ui->retranslateUi(this);
        retranslateContent();
    }
}

void QVAboutDialog::done(int result)
{
    UpdateChecker::detachWindowsFromAbout(this);
    QDialog::done(result);
}

void QVAboutDialog::updateCheckForUpdatesButtonState()
{
    ui->checkForUpdatesButton->setEnabled(!qvApp->getUpdateChecker().getIsChecking());
}

void QVAboutDialog::checkForUpdatesButtonClicked()
{
    qvApp->getUpdateChecker().check(true);
    updateCheckForUpdatesButtonState();
}
