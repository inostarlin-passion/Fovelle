#include "qvinfodialog.h"
#include "ui_qvinfodialog.h"
#include "qvapplication.h"
#include "nativedialogs.h"
#include "settingsmanager.h"
#include <QDateTime>
#include <QKeyEvent>
#include <QMimeDatabase>
#include <QTimer>
#include <QShowEvent>
#include <QLabel>
#include <QScreen>
#include <QScrollBar>
#include <QStyle>
#include <QTimeZone>
#include <cmath>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QSlider>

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
    ui->formLayout->setFormAlignment(Qt::AlignTop);
    for (int row = 0; row < ui->formLayout->rowCount(); ++row) {
        if (auto *item = ui->formLayout->itemAt(row, QFormLayout::LabelRole)) {
            auto *label = static_cast<QLabel *>(item->widget());
            label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            label->setForegroundRole(QPalette::PlaceholderText);
        }
        if (auto *item = ui->formLayout->itemAt(row, QFormLayout::FieldRole)) {
            auto *label = static_cast<QLabel *>(item->widget());
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            // Keep the width of the longest unbreakable word in the layout's
            // minimum. The scroll area can expose that text without changing it.
            label->setTextInteractionFlags(Qt::TextSelectableByMouse
                                           | Qt::TextSelectableByKeyboard);
        }
    }
    for (auto *heading :
         { ui->fileInfoFileSection, ui->fileInfoImageSection, ui->fileInfoCaptureSection,
           ui->fileInfoColorSection, ui->fileInfoHdrSection, ui->fileInfoRenderingSection }) {
        QFont font = heading->font();
        font.setWeight(QFont::DemiBold);
        heading->setFont(font);
        heading->setContentsMargins(0, heading == ui->fileInfoFileSection ? 0 : 8, 0, 3);
    }
    sequenceControls = new QWidget(this);
    auto *controlsLayout = new QHBoxLayout(sequenceControls);
    controlsLayout->setContentsMargins(20, 8, 20, 4);
    sequenceCaption = new QLabel(sequenceControls);
    sequenceSlider = new QSlider(Qt::Horizontal, sequenceControls);
    sequencePosition = new QLabel(sequenceControls);
    sequenceCaption->setBuddy(sequenceSlider);
    controlsLayout->addWidget(sequenceCaption);
    controlsLayout->addWidget(sequenceSlider, 1);
    controlsLayout->addWidget(sequencePosition);
    ui->dialogLayout->insertWidget(0, sequenceControls);
    sequenceControls->hide();
    connect(sequenceSlider, &QSlider::valueChanged, this, [this](int index) {
        sequencePosition->setText(
                QStringLiteral("%1 / %2").arg(index + 1).arg(sequenceSlider->maximum() + 1));
        emit frameRequested(index);
    });

    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    colorRefreshTimer = new QTimer(this);
    colorRefreshTimer->setInterval(100);
    connect(colorRefreshTimer, &QTimer::timeout, this, [this]() {
        if (isVisible())
            updateColorInfo();
        else
            colorRefreshTimer->stop();
    });
    updateInfo();
}

QVInfoDialog::~QVInfoDialog()
{
    delete ui;
}

void QVInfoDialog::showEvent(QShowEvent *event)
{
    updateColorInfo(true);
    fitToContent();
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
    QvAsync::cancel(metadataTicket);
    metadataTicket.reset();
    fileMetadata = { };

    const auto path = fileInfo.absoluteFilePath();
    if (!path.isEmpty()) {
        const bool needsFormat =
                !colorInfoProvider || colorInfoProvider().source.properties.format.isEmpty();
        metadataTicket = QvAsync::run(
                *this,
                [path, needsFormat] {
                    const QFileInfo file(path);
                    FileMetadata metadata;
                    metadata.exists = file.exists();
                    if (metadata.exists) {
                        metadata.size = file.size();
                        metadata.created = file.birthTime();
                        metadata.modified = file.lastModified();
                    }
                    if (needsFormat && !QvAsync::isCanceled() && file.isFile()) {
                        const auto mime =
                                QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
                        if (!mime.isDefault())
                            metadata.format = mime.preferredSuffix().toUpper();
                        if (metadata.format == "JPG")
                            metadata.format = QStringLiteral("JPEG");
                        if (metadata.format == "TIF")
                            metadata.format = QStringLiteral("TIFF");
                    }
                    return metadata;
                },
                [this](FileMetadata metadata) {
                    metadataTicket.reset();
                    fileMetadata = std::move(metadata);
                    updateFileMetadata();
                    updateColorInfo(true);
                    fitToContent();
                },
                0, QvAsync::Lane::FileMetadata);
    }

    // Show the new image's labels immediately on first display, and let the
    // main view finish its own update when the inspector is already visible.
    if (isVisible())
        QTimer::singleShot(0, this, &QVInfoDialog::updateInfo);
    else
        updateInfo();
}

void QVInfoDialog::setSequencePosition(int index, int count, bool animation)
{
    sequenceControls->setVisible(count > 1);
    if (count < 2)
        return;
    const auto caption = animation ? tr("Frame") : tr("Image");
    sequenceCaption->setText(caption);
    sequenceSlider->setAccessibleName(caption);
    if (sequenceSlider->isSliderDown() && count == sequenceSlider->maximum() + 1)
        return;
    const QSignalBlocker block(sequenceSlider);
    sequenceSlider->setRange(0, count - 1);
    sequenceSlider->setValue(qBound(0, index, count - 1));
    sequencePosition->setText(
            QStringLiteral("%1 / %2").arg(sequenceSlider->value() + 1).arg(count));
}

void QVInfoDialog::updateInfo()
{
    const int width = imageSize.width();
    const int height = imageSize.height();
    const bool hasDimensions = width > 0 && height > 0;
    const qreal megapixels = (qint64(width) * height) / 1000000.0;
    QLocale numberLocale;
    numberLocale.setNumberOptions(numberLocale.numberOptions() | QLocale::OmitGroupSeparator);
    const QString unknown = tr("Unknown");
    ui->nameLabel->setText(fileInfo.fileName().isEmpty() ? unknown : fileInfo.fileName());
    ui->locationLabel->setText(fileInfo.path().isEmpty() ? unknown : fileInfo.path());
    updateFileMetadata();
    ui->dimensionsLabel->setText(hasDimensions
                                         ? tr("%1 × %2 (%3 MP)")
                                                   .arg(numberLocale.toString(width),
                                                        numberLocale.toString(height),
                                                        numberLocale.toString(megapixels, 'f', 1))
                                         : tr("Unknown"));
    const int gcd = hasDimensions ? getGcd(width, height) : 1;
    ui->ratioLabel->setText(hasDimensions ? QString::number(width / gcd) + ":"
                                            + QString::number(height / gcd)
                                          : tr("Unknown"));
    updateColorInfo(true);
    fitToContent();
    ui->fileInfoScrollArea->horizontalScrollBar()->setValue(0);
    ui->fileInfoScrollArea->verticalScrollBar()->setValue(0);
}

void QVInfoDialog::updateFileMetadata()
{
    const QString unknown = tr("Unknown");
    const qint64 bytes = fileMetadata.size;
    const QString formattedBytes = formatBytes(bytes);
    ui->sizeLabel->setText(
            !fileMetadata.exists ? unknown
                    : bytes < 1024
                    ? formattedBytes
                    : tr("%1 (%2 bytes)").arg(formattedBytes, QLocale().toString(bytes)));
    const auto language = qvApp->getSettingsManager().activeLanguagePreference();
    const auto created = formatModifiedDateTime(fileMetadata.created, language);
    ui->createdLabel->setText(created.isEmpty() ? unknown : created);
    const auto modified = formatModifiedDateTime(fileMetadata.modified, language);
    ui->modifiedLabel->setText(modified.isEmpty() ? unknown : modified);
}

void QVInfoDialog::setColorInfoProvider(std::function<QvColor::Information()> provider)
{
    colorInfoProvider = std::move(provider);
    updateColorInfo(true);
}

void QVInfoDialog::setZoomLevelProvider(std::function<QString()> provider)
{
    zoomLevelProvider = std::move(provider);
    updateColorInfo();
}

void QVInfoDialog::updateColorInfo(bool refreshMetadata)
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
    const auto &meta = source.properties;
    const QLocale locale;
    const auto number = [&locale](double value) { return locale.toString(value, 'g', 12); };
    const auto formatNumber = [&number](const std::optional<double> &value,
                                        const QString &pattern) {
        return value ? pattern.arg(number(*value)) : QString();
    };
    const QString unknown = tr("Unknown");
    const auto yesNo = [this](const std::optional<bool> &value) {
        return value ? (*value ? tr("Yes") : tr("No")) : tr("Unknown");
    };
    bool changed = false;
    const auto assign = [&](QLabel *field, const QString &text, bool optional = false) {
        if (field->text() != text) {
            field->setText(text);
            changed = true;
        }
        const bool visible = !optional || !text.isEmpty();
        if (field->isHidden() == visible) {
            field->setVisible(visible);
            ui->formLayout->labelForField(field)->setVisible(visible);
            changed = true;
        }
    };
    const auto group = [&changed](QLabel *heading, bool visible) {
        if (heading->isHidden() == visible) {
            heading->setVisible(visible);
            changed = true;
        }
    };

    if (refreshMetadata) {
        const QString &format = meta.format.isEmpty() ? fileMetadata.format : meta.format;
        assign(ui->typeLabel, format.isEmpty() ? unknown : format);
        assign(ui->bitDepthLabel, meta.depth > 0 ? tr("%1 bits/channel").arg(meta.depth) : unknown);
        assign(ui->colorModelLabel,
               meta.colorModel == "Gray"           ? tr("Grayscale")
                       : meta.colorModel.isEmpty() ? unknown
                                                   : meta.colorModel);
        assign(ui->alphaChannelLabel, yesNo(meta.alpha));
        const QStringList orientations{ QString(),
                                        QString(),
                                        tr("Mirrored horizontally"),
                                        tr("Rotated 180°"),
                                        tr("Mirrored vertically"),
                                        tr("Transposed"),
                                        tr("Rotated 90° clockwise"),
                                        tr("Transverse"),
                                        tr("Rotated 90° counterclockwise") };
        assign(ui->orientationLabel, orientations.value(meta.orientation), true);
        QString resolution;
        if (meta.dpiX && *meta.dpiX > 0 && meta.dpiY && *meta.dpiY > 0)
            resolution = *meta.dpiX == *meta.dpiY
                    ? tr("%1 DPI").arg(number(*meta.dpiX))
                    : tr("%1 × %2 DPI").arg(number(*meta.dpiX), number(*meta.dpiY));
        assign(ui->resolutionLabel, resolution, true);
        const auto frames = qMax(frameCount, meta.frames);
        assign(ui->framesLabel, frames > 1 ? locale.toString(frames) : QString(), true);
        assign(ui->durationLabel, formatNumber(meta.duration, tr("%1 s")), true);
        assign(ui->compressionLabel, meta.compression, true);

        QString dateTaken;
        if (!meta.dateTaken.isEmpty()) {
            // EXIF DateTimeOriginal is a wall time. Preserve it without inferring a timezone.
            const auto date =
                    QDate::fromString(meta.dateTaken.left(10), QStringLiteral("yyyy:MM:dd"));
            const auto time = QTime::fromString(meta.dateTaken.mid(11), QStringLiteral("HH:mm:ss"));
            if (meta.dateTaken.size() == 19 && meta.dateTaken.at(10) == QLatin1Char(' '))
                dateTaken = formatModifiedDateTime(
                        QDateTime(date, time, QTimeZone::utc()),
                        qvApp->getSettingsManager().activeLanguagePreference());
            if (dateTaken.isEmpty())
                dateTaken = tr("Unreadable");
        }
        const QString cameraValue = cameraModel.isEmpty() ? unknown : cameraModel;
        if (ui->cameraModelLabel->text() != cameraValue) {
            ui->cameraModelLabel->setText(cameraValue);
            changed = true;
        }
        if (ui->cameraModelLabel->isHidden() == !cameraModel.isEmpty()) {
            ui->cameraModelLabel->setVisible(!cameraModel.isEmpty());
            ui->cameraModelCaption->setVisible(!cameraModel.isEmpty());
            changed = true;
        }
        assign(ui->dateTakenLabel, dateTaken, true);
        assign(ui->lensModelLabel, meta.lensModel, true);
        QString focalLength = formatNumber(meta.focalLength, tr("%1 mm"));
        if (meta.equivalentFocalLength && *meta.equivalentFocalLength > 0) {
            const QString equivalent = tr("%1 mm equiv.").arg(number(*meta.equivalentFocalLength));
            focalLength =
                    focalLength.isEmpty() ? equivalent : tr("%1 (%2)").arg(focalLength, equivalent);
        }
        assign(ui->focalLengthLabel, focalLength, true);
        assign(ui->apertureLabel, formatNumber(meta.aperture, tr("ƒ/%1")), true);
        QString shutter = formatNumber(meta.exposureTime, tr("%1 s"));
        if (meta.exposureTime && *meta.exposureTime > 0 && *meta.exposureTime < 1) {
            const double inverse = 1 / *meta.exposureTime;
            if (std::isfinite(inverse) && std::abs(inverse - std::round(inverse)) < 0.01)
                shutter = tr("1/%1 s").arg(number(std::round(inverse)));
        }
        assign(ui->shutterSpeedLabel, shutter, true);
        assign(ui->isoLabel, meta.iso ? number(*meta.iso) : QString(), true);
        assign(ui->exposureCompensationLabel, formatNumber(meta.exposureBias, tr("%1 EV")), true);
        assign(ui->flashLabel,
               meta.flash ? (*meta.flash ? tr("Fired") : tr("Did not fire")) : QString(), true);
        group(ui->fileInfoCaptureSection,
              !ui->dateTakenLabel->isHidden() || !cameraModel.isEmpty() || !meta.lensModel.isEmpty()
                      || !focalLength.isEmpty() || meta.aperture || meta.exposureTime || meta.iso
                      || meta.exposureBias || meta.flash);
    }

    assign(ui->sourceColorSpaceLabel, space);
    assign(ui->iccProfileLabel, icc);
    assign(ui->primariesLabel, source.conflictingDeclarations ? QString() : source.primaries, true);
    assign(ui->transferLabel,
           source.conflictingDeclarations        ? QString()
                   : source.transfer == "linear" ? tr("Linear")
                                                 : source.transfer,
           true);
    const bool showHdr = info.hdrSource || info.gainMap;
    group(ui->fileInfoHdrSection, showHdr);
    assign(ui->dynamicRangeLabel, showHdr ? QStringLiteral("HDR") : QString(), true);
    QString encoding = info.hdrEncoding;
    if (info.gainMap)
        encoding =
                encoding.isEmpty() ? tr("Gain Map") : tr("%1 · %2").arg(tr("Gain Map"), encoding);
    assign(ui->hdrEncodingLabel, showHdr ? encoding : QString(), true);
    assign(ui->gainMapLabel, info.gainMap ? tr("Present") : QString(), true);
    assign(ui->contentHeadroomLabel,
           showHdr && info.contentHeadroom && *info.contentHeadroom >= 1
                   ? tr("%1× (%2 stops)")
                             .arg(locale.toString(*info.contentHeadroom, 'f', 1),
                                  locale.toString(std::log2(*info.contentHeadroom), 'f', 1))
                   : QString(),
           true);
    assign(ui->gainMapDimensionsLabel,
           info.gainMap && info.gainMapSize.isValid()
                   ? tr("%1 × %2").arg(info.gainMapSize.width()).arg(info.gainMapSize.height())
                   : QString(),
           true);

    const QString zoomLevel = zoomLevelProvider ? zoomLevelProvider() : QString();
    group(ui->fileInfoRenderingSection, info.hasOutput || !zoomLevel.isEmpty());
    QString output =
            info.hasOutput ? (info.outputSpace.isEmpty() ? unknown : info.outputSpace) : QString();
    if (info.hasOutput && info.rawJpegPreview)
        output = tr("Embedded JPEG preview: %1").arg(output);
    else if (info.hasOutput && info.sequencePreview)
        output = tr("Sequence preview: %1").arg(output);
    else if (info.hasOutput && info.preview)
        output = tr("Preview: %1").arg(output);
    assign(ui->outputColorSpaceLabel, output, true);
    assign(ui->renderModeLabel,
           info.hasOutput ? (info.nativeHDR ? QStringLiteral("HDR") : QStringLiteral("SDR"))
                          : QString(),
           true);
    assign(ui->displayHeadroomLabel,
           info.hasOutput ? formatNumber(info.displayHeadroom, tr("%1×")) : QString(), true);
    assign(ui->zoomLevelLabel, zoomLevel, true);
    if (changed)
        fitToContent();
}

void QVInfoDialog::fitToContent()
{
    const auto *display = screen();
    const int maxHeight =
            display ? qMax(100, qMin(680, display->availableGeometry().height() - 44)) : 680;
    const int contentWidth =
            display ? qMax(300, qMin(540, display->availableGeometry().width() - 32)) : 540;
    ui->formLayout->invalidate();
    const auto minimum = ui->formLayout->minimumSize();
    const auto contentHeight = [this, minimum](int availableWidth) {
        return qMax(minimum.height(),
                    ui->formLayout->heightForWidth(qMax(availableWidth, minimum.width())));
    };
    const int unscrolled = contentHeight(contentWidth);
    const int scrollbar =
            style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, ui->fileInfoScrollArea);
    const int controlsHeight =
            sequenceControls->isHidden() ? 0 : sequenceControls->sizeHint().height();
    const int horizontalBar = minimum.width() > contentWidth ? scrollbar : 0;
    const int preferredHeight = unscrolled + controlsHeight + horizontalBar;
    ui->fileInfoContents->setMinimumHeight(
            preferredHeight > maxHeight ? contentHeight(contentWidth - scrollbar) : unscrolled);
    setMaximumHeight(maxHeight);
    setFixedWidth(contentWidth);
    resize(contentWidth, qMin(maxHeight, preferredHeight));
}

void QVInfoDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) {
        ui->retranslateUi(this);
        updateInfo();
    }
}

QString QVInfoDialog::formatModifiedDateTime(const QDateTime &dateTime, const QString &languageCode)
{
    if (languageCode == QStringLiteral("system"))
        return QLocale::system().toString(dateTime, QLocale::ShortFormat);

    QLocale locale(QStringLiteral("en_US"));
    QString format = QStringLiteral("MMM d, yyyy, h:mm AP");
    if (languageCode == QStringLiteral("zh_Hans")) {
        locale = QLocale(QStringLiteral("zh_CN"));
        format = QStringLiteral("yyyy年M月d日 HH:mm");
    } else if (languageCode == QStringLiteral("zh_Hant")) {
        locale = QLocale(QStringLiteral("zh_TW"));
        format = QStringLiteral("yyyy年M月d日 APh:mm");
    } else if (languageCode == QStringLiteral("es")) {
        locale = QLocale(QStringLiteral("es_ES"));
        format = QStringLiteral("d MMM yyyy, HH:mm");
    } else if (languageCode == QStringLiteral("ja")) {
        locale = QLocale(QStringLiteral("ja_JP"));
        format = QStringLiteral("yyyy年M月d日 HH:mm");
    }

    return locale.toString(dateTime, format);
}

bool QVInfoDialog::event(QEvent *event)
{
    // Selectable QLabel text handles Copy on key press, but does not claim
    // the shortcut before Qt looks for a matching menu action.
    if (event->type() == QEvent::ShortcutOverride
        && static_cast<QKeyEvent *>(event)->matches(QKeySequence::Copy)
        && qobject_cast<QLabel *>(focusWidget())) {
        event->accept();
        return true;
    }
    return QDialog::event(event);
}

void QVInfoDialog::keyPressEvent(QKeyEvent *event)
{
    if (qvApp->getActionManager().wouldTriggerAction(event, "showfileinfo")) {
        close();
        return;
    }

    QDialog::keyPressEvent(event);
}
