#include "qvaboutdialog.h"
#include "ui_qvaboutdialog.h"

#include "nativedialogs.h"
#include "qvapplication.h"

#include <QPixmap>
#include <QShowEvent>

QVAboutDialog::QVAboutDialog(QWidget *parent) : QDialog(parent), ui(new Ui::QVAboutDialog)
{
    ui->setupUi(this);

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setWindowModality(Qt::ApplicationModal);
    layout()->setSizeConstraint(QLayout::SetFixedSize);
    const qreal scale = devicePixelRatioF();
    auto icon =
            QPixmap(QStringLiteral(":/icons/Fovelle.png"))
                    .scaled(QSize(64, 64) * scale, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    icon.setDevicePixelRatio(scale);
    ui->appIconLabel->setPixmap(icon);

    connect(ui->checkForUpdatesButton, &QPushButton::clicked, this,
            &QVAboutDialog::checkForUpdatesButtonClicked);

    retranslateContent();
    updateCheckForUpdatesButtonState();
}

void QVAboutDialog::retranslateContent()
{
    ui->subtitleLabel->setText(tr("Version %1").arg(QCoreApplication::applicationVersion()));

    ui->infoLabel2->setText(tr(
            "Based on qView<br>"
            "Copyright © 2018–2025 jurplel and qView contributors<br>"
            R"(Fovelle changes © 2026 <a href="https://github.com/inostarlin-passion/Fovelle">Fovelle</a> contributors<br><br>)"
            R"(Includes parts of commits from <a href="https://github.com/jdpurcell/qView">jdpurcell’s qView fork</a>.<br><br>)"
            "GNU General Public License, version 3 (GPLv3)"));
    // Recompute the wrapped height when switching to a shorter translation.
    ui->infoLabel2->setMinimumHeight(0);
    ui->infoLabel2->setMinimumHeight(ui->infoLabel2->heightForWidth(ui->infoLabel2->width()));
}

QVAboutDialog::~QVAboutDialog()
{
    delete ui;
}

void QVAboutDialog::showEvent(QShowEvent *event)
{
    NativeDialogs::applyTheme(this);
    retranslateContent();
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
