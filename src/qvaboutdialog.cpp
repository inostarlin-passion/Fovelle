#include "qvaboutdialog.h"
#include "ui_qvaboutdialog.h"

#include "nativedialogs.h"
#include "updatechecker.h"

#include <QCoreApplication>
#include <QPixmap>
#include <QShowEvent>

QVAboutDialog::QVAboutDialog(QWidget *parent) : QDialog(parent), ui(new Ui::QVAboutDialog)
{
    ui->setupUi(this);

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setWindowModality(Qt::ApplicationModal);
    // Keep the width stable while the dialog height follows the wrapped credits.
    layout()->setSizeConstraint(QLayout::SetNoConstraint);
    setFixedWidth(416);
    const qreal scale = devicePixelRatioF();
    auto icon =
            QPixmap(QStringLiteral(":/icons/Fovelle.png"))
                    .scaled(QSize(56, 56) * scale, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    icon.setDevicePixelRatio(scale);
    ui->appIconLabel->setPixmap(icon);

    retranslateContent();
}

void QVAboutDialog::retranslateContent()
{
    ui->subtitleLabel->setText(tr("Version %1").arg(QCoreApplication::applicationVersion()));

    auto information = tr(
            "Copyright © 2018–2025 jurplel and qView contributors<br>"
            R"(Fovelle changes © 2026 <a href="https://github.com/inostarlin-passion/Fovelle">Fovelle</a> contributors<br><br>)"
            R"(Includes parts of commits from <a href="https://github.com/jdpurcell/qView">jdpurcell’s qView fork</a>.<br><br>)"
            "GNU General Public License, version 3 (GPLv3)");
    const auto text = palette().color(QPalette::WindowText);
    const auto background = palette().color(QPalette::Window);
    const auto linkColor = background.lightnessF() < 0.5 ? QStringLiteral("#8abfff")
                                                        : QStringLiteral("#0059b3");
    constexpr qreal emphasis = 0.72;
    const auto blend = [](qreal foreground, qreal back) {
        return back + (foreground - back) * emphasis;
    };
    const auto color = QColor::fromRgbF(blend(text.redF(), background.redF()),
                                        blend(text.greenF(), background.greenF()),
                                        blend(text.blueF(), background.blueF()))
                               .name();
    const bool rightToLeft = isRightToLeft();
    const auto paragraph = [&](int topMargin) {
        return QStringLiteral("<p dir='%1' align='center' style='margin:%2px 0 0; color:%3'>")
                .arg(rightToLeft ? QStringLiteral("rtl") : QStringLiteral("ltr"))
                .arg(topMargin)
                .arg(color);
    };
    information.replace(QStringLiteral("<br><br>"), QStringLiteral("</p>") + paragraph(12));
    information.replace(QStringLiteral("<a href="),
                        QStringLiteral("<a style='color:%1; text-decoration:underline' href=")
                                .arg(linkColor));
    ui->infoLabel2->setText(paragraph(0) + information + QStringLiteral("</p>"));
    setFixedHeight(layout()->totalHeightForWidth(width()));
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
    } else if (event->type() == QEvent::PaletteChange || event->type() == QEvent::LayoutDirectionChange
               || event->type() == QEvent::FontChange) {
        retranslateContent();
    }
}

void QVAboutDialog::done(int result)
{
    UpdateChecker::detachWindowsFromAbout(this);
    QDialog::done(result);
}
