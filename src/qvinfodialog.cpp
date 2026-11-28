#include "qvinfodialog.h"
#include "ui_qvinfodialog.h"
#include "qvapplication.h"
#include "nativedialogs.h"
#include "settingsmanager.h"
#include <QDateTime>
#include <QMimeDatabase>
#include <QTimer>
#include <QShowEvent>
#include <QLabel>
#include <QFormLayout>

static int getGcd(int a, int b)
{
    return (b == 0) ? a : getGcd(b, a % b);
}

QVInfoDialog::QVInfoDialog(QWidget *parent) : QDialog(parent), ui(new Ui::QVInfoDialog)
{
    ui->setupUi(this);
    // Word-wrapped color values must use the available value column. macOS's
    // default FieldsStayAtSizeHint can allocate a narrow field but one row's
    // height, clipping the second line after a translation or profile update.
    ui->formLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    ui->formLayout->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
    ui->formLayout->setContentsMargins(20, 16, 20, 18);
    ui->formLayout->setHorizontalSpacing(16);
    ui->formLayout->setVerticalSpacing(5);
    setMinimumWidth(420);
    for (int row = 0; row < ui->formLayout->rowCount(); ++row) {
        if (auto *item = ui->formLayout->itemAt(row, QFormLayout::LabelRole)) {
            auto *label = static_cast<QLabel *>(item->widget());
            label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            label->setForegroundRole(QPalette::PlaceholderText);
        }
        if (auto *item = ui->formLayout->itemAt(row, QFormLayout::FieldRole)) {
            auto *label = static_cast<QLabel *>(item->widget());
            label->setTextFormat(Qt::PlainText);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        }
    }
    for (auto *label : { ui->nameLabel, ui->locationLabel }) {
        label->setWordWrap(true);
        label->setMaximumWidth(420);
    }
    const auto insertHeading = [this](int row, QLabel *heading) {
        QFont font = heading->font();
        font.setWeight(QFont::DemiBold);
        heading->setFont(font);
        heading->setContentsMargins(0, row ? 8 : 0, 0, 3);
        ui->formLayout->insertRow(row, heading);
    };
    fileSection = new QLabel(tr("File"), this);
    fileSection->setObjectName("fileInfoFileSection");
    imageSection = new QLabel(tr("Image"), this);
    imageSection->setObjectName("fileInfoImageSection");
    colorSection = new QLabel(tr("Color Management"), this);
    colorSection->setObjectName("fileInfoColorSection");
    insertHeading(9, colorSection);
    insertHeading(5, imageSection);
    insertHeading(0, fileSection);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    colorRefreshTimer = new QTimer(this);
    colorRefreshTimer->setInterval(100);
    connect(colorRefreshTimer, &QTimer::timeout, this, [this]() {
        if (isVisible())
            updateColorInfo();
        else
            colorRefreshTimer->stop();
    });
}

QVInfoDialog::~QVInfoDialog()
{
    delete ui;
}

void QVInfoDialog::showEvent(QShowEvent *event)
{
    updateColorInfo();
    colorRefreshTimer->start();
    NativeDialogs::applyTheme(this);
    QDialog::showEvent(event);
}

void QVInfoDialog::setInfo(const QFileInfo fileInfo, const QSize imageSize, const int frameCount,
                           const QString &cameraModel)
{
    this->fileInfo = fileInfo;
    this->imageSize = imageSize;
    this->frameCount = frameCount;
    this->cameraModel = cameraModel.trimmed();

    // If the dialog is visible, defer updateInfo through the event queue so the font is ready
    // before first use and the main window can repaint first, giving the appearance of better
    // responsiveness. If the dialog is not visible, however, it means we're preparing to display
    // for an image already opened. In this case there is no urgency to repaint the main window, and
    // we need to process the updates here synchronously to avoid the caller showing the dialog
    // before it's ready (i.e. to avoid showing outdated info or placeholder text).
    if (isVisible())
        QTimer::singleShot(0, this, &QVInfoDialog::updateInfo);
    else
        updateInfo();
}

void QVInfoDialog::updateInfo()
{
    const QLocale locale;
    const QMimeDatabase mimeDb;
    const QMimeType mime = fileInfo.filePath().isEmpty()
            ? QMimeType()
            : mimeDb.mimeTypeForFile(fileInfo.absoluteFilePath(), QMimeDatabase::MatchContent);
    const int width = imageSize.width();
    const int height = imageSize.height();
    const bool hasDimensions = width > 0 && height > 0;
    const qreal megapixels = (qint64(width) * height) / 1000000.0;
    ui->cameraModelLabel->setText(cameraModel.isEmpty() ? tr("Unknown") : cameraModel);
    ui->nameLabel->setText(fileInfo.fileName());
    ui->typeLabel->setText(mime.isValid() ? mime.name() : tr("Unknown"));
    ui->locationLabel->setText(fileInfo.path());
    const qint64 bytes = fileInfo.size();
    const QString formattedBytes = formatBytes(bytes);
    ui->sizeLabel->setText(bytes < 1024 ? formattedBytes
            : tr("%1 (%2 bytes)").arg(formattedBytes, locale.toString(bytes)));
    ui->modifiedLabel->setText(formatModifiedDateTime(
            fileInfo.lastModified(),
            qvApp->getSettingsManager().getString(QStringLiteral("language"))));
    ui->dimensionsLabel->setText(hasDimensions
            ? tr("%1 × %2 (%3 MP)").arg(QString::number(width), QString::number(height),
                                       QString::number(megapixels, 'f', 1))
            : tr("Unknown"));
    const int gcd = hasDimensions ? getGcd(width, height) : 1;
    ui->ratioLabel->setText(hasDimensions ? QString::number(width / gcd) + ":" + QString::number(height / gcd)
                                         : tr("Unknown"));
    if (frameCount != 0) {
        ui->framesLabel2->show();
        ui->framesLabel->show();
        ui->framesLabel->setText(QString::number(frameCount));
    } else {
        ui->framesLabel2->hide();
        ui->framesLabel->hide();
    }
    updateColorInfo();
    window()->adjustSize();
}

void QVInfoDialog::setColorInfoProvider(std::function<QvColor::Information()> provider)
{
    colorInfoProvider = std::move(provider);
    updateColorInfo();
}

void QVInfoDialog::updateColorInfo()
{
    const auto info = colorInfoProvider ? colorInfoProvider() : QvColor::Information{ };
    const auto &source = info.source;
    QString space = tr("Unknown");
    if (source.isRaw)
        space = tr("RAW (camera color space)");
    else if (source.isVector)
        space = tr("Document-defined color spaces");
    else if (source.conflictingDeclarations)
        space = tr("Conflicting color declarations");
    else if (!source.spaceName.isEmpty())
        space = source.origin == QvColor::Origin::ICC ? tr("Embedded ICC: %1").arg(source.spaceName)
                                                      : tr("Container: %1").arg(source.spaceName);
    else if (info.hasOutput && source.iccState == QvColor::ICCState::Absent
             && (source.decoderSpace.isEmpty() || source.decoderSpace == QStringLiteral("sRGB")))
        space = tr("Unspecified (assumed sRGB for display)");
    else if (!source.decoderSpace.isEmpty())
        space = tr("Decoder: %1").arg(source.decoderSpace);
    QString icc;
    switch (source.iccState) {
    case QvColor::ICCState::Absent:
        icc = tr("Not embedded");
        break;
    case QvColor::ICCState::Invalid:
        icc = tr("Invalid profile");
        break;
    case QvColor::ICCState::Unsupported:
        icc = tr("Unsupported profile");
        break;
    case QvColor::ICCState::Embedded: {
        icc = tr("Embedded ICC (%1 bytes)").arg(source.iccData.size());
        const auto description =
                source.profileDescription.isEmpty() ? source.spaceName : source.profileDescription;
        if (!description.isEmpty())
            icc += QStringLiteral(" — ") + description;
        break;
    }
    case QvColor::ICCState::Unknown:
        icc = tr("Unknown");
        break;
    }
    QString output = !info.hasOutput     ? tr("No output")
            : info.outputSpace.isEmpty() ? tr("Unknown")
                                         : info.outputSpace;
    if (info.preview)
        output = tr("Preview: %1").arg(output);
    const bool changed = ui->sourceColorSpaceLabel->text() != space
            || ui->iccProfileLabel->text() != icc || ui->outputColorSpaceLabel->text() != output;
    ui->sourceColorSpaceLabel->setText(space);
    ui->iccProfileLabel->setText(icc);
    ui->outputColorSpaceLabel->setText(output);
    if (changed)
        adjustSize();
}

void QVInfoDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) {
        ui->retranslateUi(this);
        fileSection->setText(tr("File"));
        imageSection->setText(tr("Image"));
        colorSection->setText(tr("Color Management"));
        updateInfo();
    }
}

QString QVInfoDialog::formatModifiedDateTime(const QDateTime &dateTime, const QString &languageCode)
{
    QString resolvedLanguage = languageCode;
    if (resolvedLanguage == QStringLiteral("system"))
        resolvedLanguage = SettingsManager::languageCodeForLocale(QLocale::system());

    QLocale locale(QStringLiteral("en_US"));
    QString format = QStringLiteral("MMM d, yyyy, h:mm AP");
    if (resolvedLanguage == QStringLiteral("zh_Hans")) {
        locale = QLocale(QStringLiteral("zh_CN"));
        format = QStringLiteral("yyyy年M月d日 HH:mm");
    } else if (resolvedLanguage == QStringLiteral("zh_Hant")) {
        locale = QLocale(QStringLiteral("zh_TW"));
        format = QStringLiteral("yyyy年M月d日 APh:mm");
    } else if (resolvedLanguage == QStringLiteral("es")) {
        locale = QLocale(QStringLiteral("es_ES"));
        format = QStringLiteral("d MMM yyyy, HH:mm");
    } else if (resolvedLanguage == QStringLiteral("ja")) {
        locale = QLocale(QStringLiteral("ja_JP"));
        format = QStringLiteral("yyyy年M月d日 HH:mm");
    }

    return locale.toString(dateTime, format);
}

void QVInfoDialog::keyPressEvent(QKeyEvent *event)
{
    if (qvApp->getActionManager().wouldTriggerAction(event, "showfileinfo")) {
        close();
        return;
    }

    QDialog::keyPressEvent(event);
}
