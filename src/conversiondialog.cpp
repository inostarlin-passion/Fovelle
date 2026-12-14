#include "conversiondialog.h"
#include "fileversion.h"
#include "imageconversion.h"
#include "nativedialogs.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPlainTextEdit>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStylePainter>
#include <QPointer>
#include <QMimeData>
#include <QProgressBar>
#include <QRegularExpression>
#include <QScreen>
#include <QProcess>
#include <QSignalBlocker>
#include <QShortcut>
#include <QSet>
#include <QPushButton>
#include <QSpinBox>
#include <QSlider>
#include <QToolButton>
#include <QTreeWidget>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace {
QString localized(const char *message)
{
    return QCoreApplication::translate("ConversionDialog", message);
}

QString impactLabel(const QString &code)
{
    if (code == "flatten")
        return localized("Transparent areas will be filled with white.");
    if (code == "rasterize")
        return localized("The vector image is rasterized at the chosen size.");
    if (code == "raw-develop")
        return localized("The RAW image is developed with the system defaults.");
    if (code == "raw-preview")
        return localized("The camera's embedded RAW preview is used for this output.");
    if (code == "hdr-to-sdr")
        return localized("HDR brightness is mapped to SDR for this output.");
    if (code == "reduce-depth")
        return localized("Color precision is reduced to 8 bits per channel.");
    if (code == "color-conversion")
        return localized("The source colors are converted to sRGB.");
    if (code == "palette")
        return localized("GIF limits colors and uses binary transparency.");
    if (code == "animation-timeline")
        return localized("Only the first animation frame is saved.");
    if (code == "animation-delay-default")
        return localized("Animation frames without a positive delay use 100 ms.");
    if (code == "page-structure")
        return localized("Pages are selected or saved as separate files.");
    if (code == "stretch")
        return localized("The image may stretch to the chosen dimensions.");
    return localized("The color space is assumed to be sRGB.");
}

QString errorLabel(const QString &code, const QString &target)
{
    if (code == "choose-sequence" || code == "sequence-unavailable")
        return localized("Choose the first frame or page, or separate files.");
    if (code == "source-changed")
        return localized("The source changed. Run the preview again.");
    if (code == "unsupported-source" || code == "raw-unavailable" || code == "eps-unavailable")
        return localized("This source representation cannot be converted.");
    if (code == "dimension-invalid")
        return localized("The requested image dimensions cannot be represented.");
    if (code == "dimension-limit")
        return localized("%1 supports up to %2 pixels per side.")
                .arg(target.toUpper(),
                     QLocale().toString(ImageConversion::encoderSideLimit(target)));
    if (code == "source-dimensions")
        return localized("The source dimensions cannot be read.");
    if (code == "allocation-failed")
        return localized("The conversion could not allocate enough memory.");
    if (code == "destination-required")
        return localized("Choose an output folder.");
    if (code == "destination-unavailable")
        return localized("The output folder is unavailable.");
    if (code == "destination-changed" || code == "destination-moved")
        return localized("The output folder changed. Choose it again.");
    if (code == "destination-journal")
        return localized("Could not prepare conversion storage.");
    if (code == "destination-write")
        return localized("Could not write to the output folder.");
    if (code == "destination-copy-uncertain")
        return localized("The output may be incomplete. Check the output folder.");
    if (code == "name-conflict" || code == "output-name")
        return localized("Choose another output name or a different conflict policy.");
    if (code == "animation-timing" || code == "animation-loops")
        return localized("The target cannot represent this animation. "
                         "Choose a still-image format to save the first frame.");
    if (code == "vector-restricted")
        return localized("This SVG uses content outside the supported static subset.");
    return localized("Conversion failed (%1).").arg(code);
}

QString statusLabel(const QString &status)
{
    if (status == "published")
        return localized("Saved");
    if (status == "sync")
        return localized("Saved · Sync pending");
    if (status == "skipped")
        return localized("Skipped");
    if (status == "cancelled")
        return localized("Cancelled");
    if (status == "uncertain")
        return localized("Needs review");
    return localized("Failed");
}

QString folderName(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    return name.isEmpty() ? QDir::toNativeSeparators(path) : name;
}

bool requiresConfirmation(const QString &impact)
{
    return impact == "animation-timeline" || impact == "animation-delay-default"
            || impact == "page-structure" || impact == "reduce-depth" || impact == "palette"
            || impact == "hdr-to-sdr" || impact == "raw-preview";
}

enum SourceColumn { ThumbnailColumn, NameColumn, SizeColumn, EstimateColumn };
constexpr int SourceVersionRole = Qt::UserRole + 1;
constexpr int SourceBytesRole = Qt::UserRole + 2;

class SourceThumbnailDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize hint = QStyledItemDelegate::sizeHint(option, index);
        // Uniform row heights use the first row, which may retain a small
        // placeholder even after other rows have received their thumbnails.
        hint.rheight() = qMax(hint.height(), option.decorationSize.height() + 6);
        return hint;
    }
};

class DisclosureButton final : public QToolButton
{
public:
    using QToolButton::QToolButton;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStylePainter painter(this);
        QStyleOption arrow;
        arrow.initFrom(this);
        arrow.rect = QRect(5, (height() - 10) / 2, 10, 10);
        painter.drawPrimitive(isChecked() ? QStyle::PE_IndicatorArrowDown
                                          : QStyle::PE_IndicatorArrowRight,
                              arrow);
        auto labelFont = font();
        labelFont.setUnderline(underMouse());
        painter.setFont(labelFont);
        painter.drawItemText(rect().adjusted(20, 0, -5, 0), Qt::AlignVCenter | Qt::AlignLeft,
                             palette(), isEnabled(), text(), QPalette::ButtonText);
        if (hasFocus()) {
            QStyleOptionFocusRect focus;
            focus.initFrom(this);
            focus.rect = rect().adjusted(1, 1, -1, -1);
            painter.drawPrimitive(QStyle::PE_FrameFocusRect, focus);
        }
    }
};

class Panel : public QDialog
{
public:
    Panel()
    {
        setObjectName("formatConversion");
        setFocusPolicy(Qt::ClickFocus);
        setAttribute(Qt::WA_QuitOnClose, true);
        setWindowFlag(Qt::WindowContextHelpButtonHint, false);
        setWindowTitle(localized("Format Conversion"));
        NativeDialogs::applyTheme(this);
        setAcceptDrops(true);
        publicationPool.setMaxThreadCount(1);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(20, 18, 20, 16);
        layout->setSpacing(13);

        editor = new QWidget(this);
        auto *editorLayout = new QVBoxLayout(editor);
        editorLayout->setContentsMargins(0, 0, 0, 0);
        editorLayout->setSpacing(14);

        singleSource = new QWidget(editor);
        auto *sourceSummary = new QHBoxLayout(singleSource);
        sourceSummary->setContentsMargins(0, 0, 0, 0);
        sourceSummary->setSpacing(12);
        singleThumbnail = new QLabel(singleSource);
        singleThumbnail->setObjectName("conversionSourceThumbnail");
        singleThumbnail->setFixedSize(54, 54);
        singleThumbnail->setAlignment(Qt::AlignCenter);
        sourceSummary->addWidget(singleThumbnail);
        auto *sourceText = new QVBoxLayout;
        sourceText->setSpacing(3);
        sourceTitle = makeLabel(singleSource, true);
        sourceMetadata = makeLabel(singleSource);
        sourceMetadata->setForegroundRole(QPalette::PlaceholderText);
        sourceText->addStretch();
        sourceText->addWidget(sourceTitle);
        sourceText->addWidget(sourceMetadata);
        sourceText->addStretch();
        sourceSummary->addLayout(sourceText, 1);
        editorLayout->addWidget(singleSource);

        auto *columns = new QHBoxLayout;
        columns->setSpacing(20);
        queue = new QWidget(editor);
        auto *queueLayout = new QVBoxLayout(queue);
        queueLayout->setContentsMargins(0, 0, 0, 0);
        queueLayout->setSpacing(8);
        queueTitle = makeLabel(queue, true);
        queueLayout->addWidget(queueTitle);
        sourceList = new QTreeWidget(queue);
        sourceList->setObjectName("conversionSources");
        sourceList->setAccessibleName(localized("Source files"));
        sourceList->setSelectionMode(QAbstractItemView::ExtendedSelection);
        sourceList->setRootIsDecorated(false);
        sourceList->setUniformRowHeights(true);
        sourceList->setTextElideMode(Qt::ElideMiddle);
        sourceList->setIconSize(QSize(24, 24));
        sourceList->setItemDelegateForColumn(ThumbnailColumn,
                                             new SourceThumbnailDelegate(sourceList));
        sourceList->setIndentation(0);
        sourceList->setHeaderLabels({ QString(), localized("Source File"),
                                      localized("Output Dimensions"),
                                      localized("Est. File Size") });
        auto *header = sourceList->header();
        header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        header->setStretchLastSection(false);
        header->setSectionResizeMode(ThumbnailColumn, QHeaderView::Fixed);
        header->resizeSection(ThumbnailColumn, 34);
        header->setSectionResizeMode(NameColumn, QHeaderView::Stretch);
        header->setSectionResizeMode(SizeColumn, QHeaderView::ResizeToContents);
        header->setSectionResizeMode(EstimateColumn, QHeaderView::ResizeToContents);
        queueLayout->addWidget(sourceList, 1);
        auto *sourceButtons = new QHBoxLayout;
        add = new QPushButton(localized("Add Files…"), queue);
        remove = new QPushButton(localized("Remove Selected Files"), queue);
        remove->setEnabled(false);
        sourceButtons->addWidget(add);
        sourceButtons->addWidget(remove);
        sourceButtons->addStretch();
        queueLayout->addLayout(sourceButtons);
        dropHint = makeLabel(queue);
        dropHint->setText(localized("Drag images here to add them."));
        queueLayout->addWidget(dropHint);
        columns->addWidget(queue, 3);

        auto *settings = new QVBoxLayout;
        settingsLayout = settings;
        settings->setSpacing(9);
        auto *settingsTitle = makeLabel(editor, true);
        settingsTitle->setText(localized("Conversion Settings"));
        settings->addWidget(settingsTitle);
        columns->addLayout(settings, 2);
        editorLayout->addLayout(columns, 1);

        auto *form = new QFormLayout;
        form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        form->setFormAlignment(Qt::AlignTop | Qt::AlignLeft);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setHorizontalSpacing(12);
        form->setVerticalSpacing(8);
        target = new QComboBox(editor);
        target->setObjectName("conversionFormat");
        for (const auto &format : ImageConversion::formats())
            target->addItem(format.toUpper(), format);
        target->setCurrentIndex(target->findData("png"));
        form->addRow(localized("Output Format"), target);

        sizeMode = new QComboBox(editor);
        sizeMode->setObjectName("conversionSize");
        sizeMode->addItem(localized("Original size"), "original");
        sizeMode->addItem(localized("Percentage"), "percent");
        sizeMode->addItem(localized("Custom"), "custom");
        percent = spin(1, std::numeric_limits<int>::max(), 100, localized("Scale percentage"),
                       editor);
        percent->setObjectName("conversionPercentage");
        percent->setSuffix("%");
        width = dimension("conversionWidth", localized("Width"));
        height = dimension("conversionHeight", localized("Height"));
        widthLabel = new QLabel(width->accessibleName(), editor);
        widthLabel->setBuddy(width);
        heightLabel = new QLabel(height->accessibleName(), editor);
        heightLabel->setBuddy(height);
        unit = new QComboBox(editor);
        unit->setObjectName("conversionUnit");
        unit->setAccessibleName(localized("Size Unit"));
        unit->addItem(localized("Pixels"), "px");
        unit->addItem(localized("Percent"), "percent");
        unit->addItem(localized("Inches"), "in");
        unit->addItem(localized("Centimeters"), "cm");
        unit->addItem(localized("Millimeters"), "mm");
        auto *resolution = new QLabel(localized("96 px/in"), editor);
        resolutionLabel = resolution;
        form->addRow(localized("Image Size"), sizeMode);
        percentLabel = new QLabel(localized("Scale percentage"), editor);
        percentLabel->setBuddy(percent);
        percent->setMaximumWidth(120);
        form->addRow(percentLabel, percent);
        customFields = new QWidget(editor);
        auto *customLayout = new QHBoxLayout(customFields);
        customLayout->setContentsMargins(0, 0, 0, 0);
        customLayout->setSpacing(8);
        width->setMinimumWidth(48);
        height->setMinimumWidth(48);
        customLayout->addWidget(widthLabel);
        customLayout->addWidget(width);
        customLayout->addWidget(heightLabel);
        customLayout->addWidget(height);
        customLayout->addWidget(unit);
        customLayout->addWidget(resolution);
        form->addRow(customFields);

        aspectFields = new QWidget(editor);
        auto *sizeOptions = new QHBoxLayout(aspectFields);
        sizeOptions->setContentsMargins(0, 0, 0, 0);
        lock = new QCheckBox(localized("Lock aspect ratio"), editor);
        lock->setObjectName("conversionLockAspectRatio");
        lock->setToolTip(localized("The last edited dimension determines the other while locked."));
        reset = new QPushButton(localized("Reset"), editor);
        reset->setObjectName("conversionResetSize");
        noEnlarge = new QCheckBox(localized("Do not enlarge smaller images"), editor);
        noEnlarge->setObjectName("conversionLimitEnlargement");
        lock->setChecked(true);
        sizeOptions->addWidget(lock);
        sizeOptions->addWidget(reset);
        sizeOptions->addStretch();
        form->addRow(aspectFields);
        form->addRow(noEnlarge);
        quality = spin(1, 100, 90, localized("Image quality"), editor);
        quality->setObjectName("conversionQuality");
        qualityFields = new QWidget(editor);
        auto *qualityRow = new QHBoxLayout(qualityFields);
        qualityRow->setContentsMargins(0, 0, 0, 0);
        qualitySlider = new QSlider(Qt::Horizontal, editor);
        qualitySlider->setRange(1, 100);
        qualitySlider->setValue(quality->value());
        qualitySlider->setAccessibleName(localized("Image quality"));
        qualityRow->addWidget(qualitySlider, 1);
        qualityRow->addWidget(quality);
        qualityLabel = new QLabel(localized("Quality"), editor);
        qualityLabel->setBuddy(qualitySlider);
        qualityLabel->setToolTip(localized("Higher quality usually produces larger files."));
        form->addRow(qualityLabel, qualityFields);
        settings->addLayout(form);

        auto *outputTitle = makeLabel(editor, true);
        outputTitle->setText(localized("Output Settings"));
        settings->addSpacing(5);
        settings->addWidget(outputTitle);
        auto *outputForm = new QFormLayout;
        outputForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        outputForm->setFormAlignment(Qt::AlignTop | Qt::AlignLeft);
        outputForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        outputForm->setHorizontalSpacing(12);
        outputForm->setVerticalSpacing(8);
        auto *directoryRow = new QHBoxLayout;
        directory = new QLineEdit(editor);
        directory->setObjectName("conversionDirectory");
        directory->setReadOnly(true);
        auto *browse = new QPushButton(localized("Choose…"), editor);
        browse->setObjectName("conversionChooseDirectory");
        directoryRow->addWidget(directory, 1);
        directoryRow->addWidget(browse);
        auto *directoryLabel = new QLabel(localized("Save Location"), editor);
        directoryLabel->setObjectName("conversionSaveToLabel");
        directoryLabel->setBuddy(directory);
        outputForm->addRow(directoryLabel, directoryRow);
        name = new QLineEdit(editor);
        name->setObjectName("conversionName");
        nameLabel = new QLabel(localized("Output Name"), editor);
        nameLabel->setObjectName("conversionNameLabel");
        nameLabel->setBuddy(name);
        const int nameWidth = nameLabel->sizeHint().width();
        nameLabel->setText(localized("File Name Suffix"));
        const QList<QWidget *> captions{ form->labelForField(target),
                                         form->labelForField(sizeMode),
                                         percentLabel,
                                         qualityLabel,
                                         directoryLabel,
                                         nameLabel };
        int captionWidth = nameWidth;
        for (auto *caption : captions)
            captionWidth = qMax(captionWidth, caption->sizeHint().width());
        for (auto *caption : captions)
            caption->setMinimumWidth(captionWidth);
        auto *nameRow = new QHBoxLayout;
        nameRow->addWidget(name, 1);
        extension = makeLabel(editor);
        extension->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        nameRow->addWidget(extension);
        outputForm->addRow(nameLabel, nameRow);
        settings->addLayout(outputForm);
        example = makeLabel(editor);
        example->setObjectName("conversionOutputExample");
        settings->addWidget(example);
        inlineInformation = makeLabel(editor);
        inlineInformation->setObjectName("conversionInlineInformation");
        inlineInformation->setWordWrap(true);
        settings->addWidget(inlineInformation);
        settings->addStretch();
        batchSettingsMinimumWidth = settings->minimumSize().width();
        settingsWidthReserve = new QSpacerItem(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
        settings->addItem(settingsWidthReserve);
        layout->addWidget(editor, 1);

        progressPage = new QWidget(this);
        auto *progressLayout = new QVBoxLayout(progressPage);
        progressLayout->setContentsMargins(0, 2, 0, 2);
        progressLayout->setSpacing(8);
        progressTitle = makeLabel(progressPage, true, 18);
        progressTitle->setText(localized("Converting Images"));
        progressLayout->addWidget(progressTitle);
        progressSource = makeLabel(progressPage);
        progressSource->setObjectName("conversionProgressSource");
        progressLayout->addWidget(progressSource);
        progressCount = makeLabel(progressPage, true);
        progressCount->setObjectName("conversionProgressCount");
        progressLayout->addWidget(progressCount);
        progress = new QProgressBar(progressPage);
        progress->setObjectName("conversionProgress");
        progress->setAccessibleName(localized("Conversion progress"));
        progress->setTextVisible(false);
        progressLayout->addWidget(progress);
        layout->addWidget(progressPage, 1);

        resultPage = new QWidget(this);
        auto *resultLayout = new QVBoxLayout(resultPage);
        resultLayout->setContentsMargins(0, 2, 0, 0);
        resultLayout->setSpacing(10);
        resultTitle = makeLabel(resultPage, true, 20);
        resultTitle->setObjectName("conversionResultTitle");
        resultLayout->addWidget(resultTitle);
        resultStats = makeLabel(resultPage);
        resultStats->setObjectName("conversionResultSummary");
        resultStats->setWordWrap(true);
        resultLayout->addWidget(resultStats);
        resultLocation = makeLabel(resultPage);
        resultLocation->setObjectName("conversionResultLocation");
        resultLocation->setForegroundRole(QPalette::PlaceholderText);
        resultLocation->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        resultLocation->setWordWrap(true);
        resultLocation->setTextInteractionFlags(Qt::TextSelectableByMouse
                                                | Qt::TextSelectableByKeyboard);
        resultLayout->addWidget(resultLocation);
        details = new DisclosureButton(resultPage);
        details->setObjectName("conversionResultDetails");
        details->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        details->setCheckable(true);
        details->setAutoRaise(true);
        details->setArrowType(Qt::RightArrow);
        resultLayout->addWidget(details, 0, Qt::AlignLeft);
        resultList = new QListWidget(resultPage);
        resultList->setAccessibleName(localized("Conversion results"));
        resultList->setObjectName("conversionResults");
        resultList->setTextElideMode(Qt::ElideMiddle);
        resultList->setResizeMode(QListView::Adjust);
        resultList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        resultList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        resultLayout->addWidget(resultList);
        resultLayout->addStretch(1);
        auto *copyResult = new QShortcut(QKeySequence::Copy, resultList);
        copyResult->setContext(Qt::WidgetWithChildrenShortcut);
        connect(copyResult, &QShortcut::activated, this, [this] {
            if (const auto *item = resultList->currentItem())
                QGuiApplication::clipboard()->setText(item->text());
        });
        layout->addWidget(resultPage, 1);

        auto *commands = new QHBoxLayout;
        summary = makeLabel(this);
        summary->setObjectName("conversionSummary");
        summary->setWordWrap(true);
        commands->addWidget(summary, 1);
        open = new QPushButton(localized("Open Image"), this);
        open->setObjectName("conversionOpenOutput");
        reveal = new QPushButton(localized("Show in Finder"), this);
        retry = new QPushButton(localized("Retry Remaining"), this);
        changeDestination = new QPushButton(localized("Change Save Location…"), this);
        auto *actions = new QHBoxLayout;
        actions->addWidget(open);
        actions->addWidget(reveal);
        actions->addWidget(retry);
        actions->addWidget(changeDestination);
        cancel = new QPushButton(localized("Cancel Task"), this);
        close = new QPushButton(localized("Cancel"), this);
        convert = new QPushButton(localized("Convert"), this);
        convert->setObjectName("submitConversion");
        actions->addWidget(cancel);
        actions->addWidget(close);
        actions->addWidget(convert);
        commands->addLayout(actions);
        commands->setAlignment(actions, Qt::AlignRight);
        layout->addLayout(commands);

        autoPreview.setSingleShot(true);
        autoPreview.setInterval(180);
        connect(&autoPreview, &QTimer::timeout, this, [this] { startPreview(); });
        windowFit.setSingleShot(true);
        connect(&windowFit, &QTimer::timeout, this, [this] {
            const bool preserveWidth = !fitInitialWidth;
            fitInitialWidth = false;
            fitWindow(preserveWidth);
            if (!fitOnPreview || !sourceList->topLevelItemCount())
                openingPlacement.reset();
        });
        connect(&job, &QFutureWatcher<QJsonObject>::finished, this, [this] { finishJob(); });
        connect(add, &QPushButton::clicked, this, [this] {
            append(QFileDialog::getOpenFileNames(this, localized("Choose Images")));
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            for (auto *item : sourceList->selectedItems()) {
                sourceRows.remove(item->data(NameColumn, Qt::UserRole).toString());
                delete item;
            }
            sourcesChanged();
        });
        connect(sourceList, &QTreeWidget::itemSelectionChanged, this, [this] {
            remove->setEnabled(!sourceMetadataTicket && !sourceList->selectedItems().isEmpty());
        });
        connect(browse, &QPushButton::clicked, this, [this] { chooseDirectory(); });
        connect(changeDestination, &QPushButton::clicked, this, [this] {
            showingResult = false;
            changed();
            fitWindow();
            chooseDirectory();
        });
        connect(sizeMode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            changed();
            fitOnPreview = true;
            if (isVisible())
                windowFit.start(0);
        });
        connect(target, qOverload<int>(&QComboBox::activated), this, [this] { userTarget = true; });
        connect(target, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            const QString format = target->currentData().toString();
            const QSignalBlocker blocker(quality);
            quality->setValue(qualityByFormat.value(format, format == "webp" ? 85 : 90));
            const QSignalBlocker sliderBlocker(qualitySlider);
            qualitySlider->setValue(quality->value());
        });
        connect(target, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [this] { changed(); });
        connect(qualitySlider, &QSlider::valueChanged, quality, &QSpinBox::setValue);
        connect(quality, qOverload<int>(&QSpinBox::valueChanged), qualitySlider,
                &QSlider::setValue);
        connect(quality, qOverload<int>(&QSpinBox::valueChanged), this,
                [this](int value) { qualityByFormat[target->currentData().toString()] = value; });
        connect(lock, &QCheckBox::toggled, this, [this](bool locked) {
            auto *companion = widthDrives ? height : width;
            if (locked) {
                const auto *driver = widthDrives ? width : height;
                if (driver->text().trimmed().isEmpty() && !companion->text().trimmed().isEmpty()) {
                    widthDrives = !widthDrives;
                    companion = widthDrives ? height : width;
                }
                const QSignalBlocker hold(companion);
                companion->clear();
            } else {
                const QSignalBlocker hold(companion);
                companion->setText(linkedDimension());
            }
            changed();
        });
        connect(reset, &QPushButton::clicked, this, [this] {
            const QSignalBlocker holdWidth(width);
            const QSignalBlocker holdHeight(height);
            const QSignalBlocker holdLock(lock);
            width->clear();
            height->clear();
            lock->setChecked(true);
            widthDrives = true;
            changed();
        });
        connect(noEnlarge, &QCheckBox::toggled, this, [this](bool checked) {
            limitEnlargement = checked;
            changed();
        });
        for (auto *control : { percent, quality })
            connect(control, qOverload<int>(&QSpinBox::valueChanged), this, [this] { changed(); });
        for (auto *field : { width, height }) {
            connect(field, &QLineEdit::textChanged, this, [this, field] {
                widthDrives = field == width;
                if (lock->isChecked()) {
                    auto *companion = widthDrives ? height : width;
                    const QSignalBlocker hold(companion);
                    companion->clear();
                }
                changed();
            });
            connect(field, &QLineEdit::editingFinished, this, [this, field] {
                if (const auto value = dimensionValue(field)) {
                    QString normalized = field->text().trimmed();
                    if (*value > 0 && previousUnit == "px")
                        normalized = dimensionText(*value, previousUnit);
                    const QSignalBlocker hold(field);
                    field->setText(normalized);
                }
            });
        }
        connect(unit, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [this] { changeUnit(); });
        connect(name, &QLineEdit::textChanged, this, [this] { nameEdited(); });
        connect(convert, &QPushButton::clicked, this, [this] { confirm(); });
        connect(close, &QPushButton::clicked, this, &QDialog::reject);
        connect(cancel, &QPushButton::clicked, this, [this] {
            cancelled = true;
            cancel->setEnabled(false);
            progressTitle->setText(localized("Cancelling Conversion…"));
        });
        connect(open, &QPushButton::clicked, this, [this] {
            if (auto *item = resultList->currentItem()) {
                const QString path = item->data(Qt::UserRole).toString();
                if (ImageConversion::accessibleOutput(path, item->data(Qt::UserRole + 1).toString())
                    && QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
                    hide();
                }
            }
        });
        connect(reveal, &QPushButton::clicked, this, [this] {
            if (details->isChecked()) {
                if (auto *item = resultList->currentItem()) {
                    const auto path = item->data(Qt::UserRole).toString();
                    if (ImageConversion::accessibleOutput(
                                path, item->data(Qt::UserRole + 1).toString())) {
                        QProcess::startDetached("/usr/bin/open", { "-R", path });
                        return;
                    }
                }
            }
            for (const auto &entry : records) {
                const auto output = entry.toObject();
                const auto path = output.value("path").toString();
                if (ImageConversion::accessibleOutput(path, output.value("identity").toString())) {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
                    return;
                }
            }
        });
        connect(retry, &QPushButton::clicked, this, [this] { retryJob(); });
        connect(resultList, &QListWidget::currentItemChanged, this,
                [this] { updateResultActions(); });
        connect(details, &QToolButton::toggled, this, [this](bool expanded) {
            details->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
            resultList->setVisible(showingResult && expanded);
            updateResultActions();
            if (showingResult)
                windowFit.start(0);
        });
        updateControls();
    }

    ~Panel() override
    {
        cancelled = true;
        probeCancelled->store(true);
        cancelSizeMeasurement();
        QvAsync::cancel(previewTicket);
        cancelSourceProbe();
        cancelThumbnails();
        // Normal quit waits asynchronously for the running job's decision.
        // Forced destruction still lets an in-flight file publication finish.
        if (running)
            publicationPool.waitForDone();
    }

    void configure(QWidget *owner, bool singleMode, const QString &path = { },
                   std::shared_ptr<void> token = { })
    {
        if (running || reviewVisible || (showingResult && backgroundJob && singleMode == single)) {
            if (!running)
                backgroundJob = false;
            bringForward();
            return;
        }
        windowFit.stop();
        fitInitialWidth = false;
        openingPlacement.reset();
        singleOpening.reset();
        showingResult = false;
        fitOnPreview = true;
        single = singleMode;
        if (single && !isVisible())
            singleOpening = SingleOpening{ owner, owner != nullptr };
        setWindowTitle(single ? localized("Format Conversion") : localized("Batch Conversion"));
        userTarget = false;
        losslessOnly = false;
        lifetime = std::move(token);
        ++thumbnailGeneration;
        cancelSourceProbe();
        cancelThumbnails();
        sourceRows.clear();
        sourceList->clear();
        singleThumbnail->clear();
        defaultName =
                single ? QFileInfo(path).completeBaseName() + "-converted" : QString("-converted");
        {
            const QSignalBlocker blocked(name);
            name->setText(defaultName);
        }
        chosenDirectory = path.isEmpty() || lifetime ? QString() : QFileInfo(path).absolutePath();
        sourcesChanged();
        if (!path.isEmpty())
            append({ path });
        if (singleOpening)
            return;
        if (!isVisible())
            prepareOpeningPlacement(owner);
        fitWindow();
        presentEditor();
        fitInitialWidth = true;
        windowFit.start(0);
    }

    void bringForward()
    {
        show();
        raise();
        activateWindow();
    }

    bool delayExit(const std::function<void(bool)> &continuation)
    {
        if (!running)
            return false;
        if (exitDecision || exitPrompt)
            return true;
        auto *prompt = new QDialog(this);
        exitPrompt = prompt;
        prompt->setWindowTitle(localized("Conversion in Progress"));
        prompt->setAttribute(Qt::WA_DeleteOnClose);
        auto *layout = new QVBoxLayout(prompt);
        auto *message = new QLabel(
                localized("Wait for conversion to finish, or cancel the remaining work?"), prompt);
        message->setWordWrap(true);
        layout->addWidget(message);
        auto *buttons = new QDialogButtonBox(prompt);
        auto *wait = buttons->addButton(localized("Wait"), QDialogButtonBox::AcceptRole);
        auto *stop = buttons->addButton(localized("Cancel Conversion"),
                                        QDialogButtonBox::DestructiveRole);
        auto *stay = buttons->addButton(localized("Return"), QDialogButtonBox::RejectRole);
        layout->addWidget(buttons);
        connect(wait, &QPushButton::clicked, prompt, [prompt] { prompt->done(1); });
        connect(stop, &QPushButton::clicked, prompt, [prompt] { prompt->done(2); });
        connect(stay, &QPushButton::clicked, prompt, &QDialog::reject);
        connect(prompt, &QDialog::finished, this, [this, continuation](int code) {
            if (!code || !running) {
                continuation(code != 0);
                return;
            }
            exitDecision = continuation;
            if (code == 2)
                cancelled = true;
        });
        NativeDialogs::applyTheme(prompt);
        bringForward();
        prompt->open();
        return true;
    }

protected:
    void reject() override
    {
        singleOpening.reset();
        openingPlacement.reset();
        cancelSourceProbe();
        cancelSizeMeasurement();
        if (running)
            backgroundJob = true;
        QDialog::reject();
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (!single && !running && !showingResult && event->mimeData()->hasUrls())
            event->acceptProposedAction();
    }

    void dropEvent(QDropEvent *event) override
    {
        QStringList paths;
        for (const auto &url : event->mimeData()->urls()) {
            if (url.isLocalFile())
                paths.append(url.toLocalFile());
        }
        append(paths);
        event->acceptProposedAction();
    }

private:
    void presentEditor()
    {
        setFocus(Qt::OtherFocusReason);
        bringForward();
    }

    void prepareOpeningPlacement(QWidget *owner)
    {
        auto *ownerWindow = owner ? owner->window() : nullptr;
        const auto *display =
                ownerWindow ? ownerWindow->screen() : QGuiApplication::screenAt(QCursor::pos());
        if (!display)
            display = QGuiApplication::primaryScreen();
        if (!display)
            return;
        const QRect available = display->availableGeometry();
        const QPoint anchor =
                ownerWindow ? ownerWindow->frameGeometry().center() : available.center();
        openingPlacement = OpeningPlacement{ available, anchor, { } };
        // Create the native peer before showing to measure its title bar.
        (void)winId();
    }

    void presentPreparedSingle()
    {
        if (!singleOpening || !singleOpening->previewReady || !singleOpening->thumbnailReady)
            return;
        auto *owner = singleOpening->owner.data();
        const bool ownerClosed = singleOpening->ownerRequired && (!owner || !owner->isVisible());
        singleOpening.reset();
        if (ownerClosed)
            return;

        fitOnPreview = false;
        // The editor owns a nested widget layout. Flush its cached batch
        // dimensions while hidden, before measuring the top-level frame.
        ensurePolished();
        editor->layout()->invalidate();
        editor->layout()->activate();
        editor->updateGeometry();
        prepareOpeningPlacement(owner);
        fitWindow();
        openingPlacement.reset();
        presentEditor();
    }

    static QSpinBox *spin(int minimum, int maximum, int value, const QString &label,
                          QWidget *parent)
    {
        auto *control = new QSpinBox(parent);
        control->setRange(minimum, maximum);
        control->setValue(value);
        control->setAccessibleName(label);
        return control;
    }

    static QLabel *makeLabel(QWidget *parent, bool heading = false, int points = 0)
    {
        auto *label = new QLabel(parent);
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        if (heading) {
            QFont font = label->font();
            font.setWeight(QFont::DemiBold);
            if (points)
                font.setPointSize(points);
            label->setFont(font);
        }
        return label;
    }

    static void setShortText(QLabel *label, const QString &text, int space)
    {
        label->setText(label->fontMetrics().elidedText(text, Qt::ElideMiddle, space));
        label->setToolTip(text.toHtmlEscaped());
        label->setAccessibleName(text);
    }

    void fitWindow(bool preserveWidth = false)
    {
        // The first asynchronous preflight can add rows. Follow the opening
        // anchor unless the user moved the window. The layout itself can grow
        // the frame before this callback without moving its top-left corner.
        if (openingPlacement && isVisible()
            && frameGeometry().topLeft() != openingPlacement->position)
            openingPlacement.reset();
        layout()->invalidate();
        layout()->activate();
        const int defaultWidth = running || showingResult ? 470 : (single ? 510 : 830);
        const QSize minimum = layout()->totalMinimumSize();
        const int width = qMax(preserveWidth ? size().width() : defaultWidth, minimum.width());
        const int widthHeight = layout()->totalHeightForWidth(width);
        const int naturalHeight = showingResult && widthHeight >= 0
                ? widthHeight
                : qMax(layout()->sizeHint().height(), widthHeight);
        const int height = running ? 175 : (showingResult || single ? naturalHeight : 500);
        resize(width, qMax(minimum.height(), height));
        if (openingPlacement) {
            auto &[available, anchor, position] = *openingPlacement;
            QRect frame = QRect(QPoint(), size()).marginsAdded(windowHandle()->frameMargins());
            frame.moveCenter(anchor);
            const int maxX = qMax(available.left(), available.right() - frame.width() + 1);
            const int maxY = qMax(available.top(), available.bottom() - frame.height() + 1);
            move(qBound(available.left(), frame.left(), maxX),
                 qBound(available.top(), frame.top(), maxY));
            position = frameGeometry().topLeft();
        }
    }

    QString editorTitle() const
    {
        return single ? localized("Format Conversion") : localized("Batch Conversion");
    }

    void showDirectory(const QString &path)
    {
        directory->setPlaceholderText(localized("Choose an output folder."));
        bool besideSource = !path.isEmpty() && sourceList->topLevelItemCount() > 0;
        for (int i = 0; besideSource && i < sourceList->topLevelItemCount(); ++i) {
            const auto file =
                    sourceList->topLevelItem(i)->data(NameColumn, Qt::UserRole).toString();
            besideSource = path == QFileInfo(file).absolutePath();
        }
        directory->setText(besideSource ? localized("Same as source") : folderName(path));
        directory->setToolTip(path.toHtmlEscaped());
        directory->setAccessibleDescription(path);
        directory->setCursorPosition(0);
    }

    void cancelThumbnails()
    {
        for (const auto &ticket : thumbnailTickets)
            QvAsync::cancel(ticket);
        thumbnailTickets.clear();
    }

    void requestThumbnail(const QString &path, const QByteArray &version)
    {
        const auto generation = thumbnailGeneration;
        const int edge = (single ? 54 : 24) * 2;
        thumbnailTickets.append(QvAsync::run(
                *this,
                [path, version, edge, token = lifetime] {
                    Q_UNUSED(token)
                    const auto file = QvFile::stamp(path);
                    if (file.version != version || !QVCocoaFunctions::thumbnailMayReadContent(path))
                        return QImage();
                    bool fallback = false;
                    bool limited = false;
                    auto image = QVCocoaFunctions::readThumbnail(path, edge, file.bytes, fallback,
                                                                 limited);
                    if (QvAsync::isCanceled() || QvFile::version(path) != version)
                        return QImage();
                    return image;
                },
                [this, path, version, generation](QImage image) {
                    if (generation != thumbnailGeneration)
                        return;
                    QPixmap pixmap;
                    if (!image.isNull()) {
                        pixmap = QPixmap::fromImage(std::move(image));
                        pixmap.setDevicePixelRatio(2);
                    }
                    if (single) {
                        if (!pixmap.isNull())
                            singleThumbnail->setPixmap(pixmap);
                        if (singleOpening) {
                            singleOpening->thumbnailReady = true;
                            presentPreparedSingle();
                        }
                        return;
                    }
                    if (pixmap.isNull())
                        return;
                    auto *item = sourceRows.value(path);
                    if (item && item->data(NameColumn, SourceVersionRole).toByteArray() == version)
                        item->setIcon(ThumbnailColumn, QIcon(pixmap));
                },
                0, QvAsync::Lane::ConversionThumbnail));
    }

    QLineEdit *dimension(const char *id, const QString &label)
    {
        auto *field = new QLineEdit(editor);
        field->setObjectName(id);
        field->setAccessibleName(label);
        field->setPlaceholderText(localized("Auto"));
        return field;
    }

    std::optional<double> dimensionValue(const QLineEdit *field) const
    {
        const QString input = field->text().trimmed();
        if (input.isEmpty())
            return 0;
        if (previousUnit == "px") {
            static const QRegularExpression integer(QStringLiteral("^[0-9]+$"));
            if (!integer.match(input).hasMatch())
                return std::nullopt;
        }
        QLocale locale = previousUnit == "px" ? QLocale::c() : QLocale();
        locale.setNumberOptions(QLocale::RejectGroupSeparator);
        bool ok = false;
        const double value = locale.toDouble(input, &ok);
        if (!ok || !std::isfinite(value) || value <= 0 || input.contains('e', Qt::CaseInsensitive))
            return std::nullopt;
        return value;
    }

    static QString dimensionText(double value, const QString &unitId)
    {
        if (unitId == "px")
            return QString::number(value, 'f', 0);
        QLocale locale;
        locale.setNumberOptions(QLocale::OmitGroupSeparator);
        return locale.toString(value, 'f', unitId == "percent" ? 2 : 4);
    }

    bool invalidCustomDimensions() const
    {
        return sizeMode->currentData() == "custom"
                && (!dimensionValue(width) || !dimensionValue(height));
    }

    QString linkedDimension() const
    {
        const auto value = dimensionValue(widthDrives ? width : height);
        if (!value || *value == 0 || reference.isEmpty())
            return { };
        if (previousUnit == "percent")
            return dimensionText(*value, previousUnit);
        if (mixedRatios)
            return { };

        if (previousUnit == "px") {
            const QSize size = ImageConversion::plannedSize(
                    reference,
                    { { "sizeMode", "custom" }, { widthDrives ? "width" : "height", *value } },
                    false);
            return size.isEmpty()
                    ? QString()
                    : dimensionText(widthDrives ? size.height() : size.width(), previousUnit);
        }
        const double numerator = widthDrives ? reference.height() : reference.width();
        const int denominator = widthDrives ? reference.width() : reference.height();
        const double linked = *value * (numerator / denominator);
        return std::isfinite(linked) ? dimensionText(qMax(0.0001, linked), previousUnit)
                                     : QString();
    }

    void updateDimensionPlaceholders()
    {
        const QString linked = lock->isChecked() ? linkedDimension() : QString();
        const QString automatic = localized("Auto");
        width->setPlaceholderText(!widthDrives && !linked.isEmpty() ? linked : automatic);
        height->setPlaceholderText(widthDrives && !linked.isEmpty() ? linked : automatic);
    }

    void updateSourceReference(const QJsonArray &items)
    {
        QSize common;
        bool mixed = false;
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            const auto sizes = item.value("sizes").toArray();
            const int first = item.value("first").toInt();
            const auto sequence = item.value("sequence");
            const int end =
                    sequence == "split" || sequence == "preserve" ? sizes.size() : first + 1;
            if (first < 0 || end > sizes.size())
                return;
            for (int i = first; i < end; ++i) {
                const auto pair = sizes.at(i).toArray();
                const QSize size(pair.at(0).toInt(), pair.at(1).toInt());
                if (size.isEmpty())
                    return;
                if (common.isEmpty())
                    common = size;
                else if (qint64(common.width()) * size.height()
                         != qint64(common.height()) * size.width())
                    mixed = true;
            }
        }
        reference = common;
        mixedRatios = mixed;
        updateDimensionPlaceholders();
    }

    void sourcesChanged()
    {
        reference = { };
        mixedRatios = false;
        showDirectory(chosenDirectory);
        changed();
    }

    void chooseDirectory()
    {
        QString initial = directory->accessibleDescription();
        if (initial.isEmpty())
            initial = plan.value("directory").toString();
        auto *chooser = new QFileDialog(this, localized("Choose Output Folder"), initial);
        chooser->setObjectName("conversionDirectoryPicker");
        chooser->setFileMode(QFileDialog::Directory);
        chooser->setOption(QFileDialog::ShowDirsOnly);
        chooser->setAttribute(Qt::WA_DeleteOnClose);
        NativeDialogs::applyTheme(chooser);
        connect(chooser, &QFileDialog::fileSelected, this, [this](const QString &path) {
            chosenDirectory = path;
            showDirectory(path);
            changed();
        });
        connect(chooser, &QDialog::finished, this, [this] {
            QTimer::singleShot(0, this, [this] {
                if (isVisible())
                    bringForward();
            });
        });
        chooser->open();
    }

    void changeUnit()
    {
        const QString next = unit->currentData().toString();
        const auto convert = [&](QLineEdit *field, int axis) {
            const auto value = dimensionValue(field);
            const double oldFactor = ImageConversion::pixelsPerUnit(previousUnit, axis);
            const double newFactor = ImageConversion::pixelsPerUnit(next, axis);
            if (!value || *value == 0 || oldFactor <= 0 || newFactor <= 0)
                return;
            double converted = *value * oldFactor / newFactor;
            if (!std::isfinite(converted))
                return;
            if (next == "px")
                converted = qMax(1.0, std::round(converted));
            else
                converted = qMax(next == "percent" ? 0.01 : 0.0001, converted);
            const QSignalBlocker hold(field);
            field->setText(dimensionText(converted, next));
        };
        const QSize unitReference = sourceList->topLevelItemCount() == 1 ? reference : QSize();
        convert(width, unitReference.width());
        convert(height, unitReference.height());
        previousUnit = next;
        changed();
    }

    using SourceStamp = std::pair<QString, QvFile::Stamp>;

    void append(const QStringList &paths)
    {
        if (running || showingResult || paths.isEmpty())
            return;
        pendingSources.append(paths);
        startSourceProbe();
    }

    void cancelSourceProbe()
    {
        QvAsync::cancel(sourceMetadataTicket);
        sourceMetadataTicket.reset();
        pendingSources.clear();
    }

    void startSourceProbe()
    {
        if (sourceMetadataTicket || pendingSources.isEmpty())
            return;

        QStringList previous;
        for (int i = 0; i < sourceList->topLevelItemCount(); ++i)
            previous.append(sourceList->topLevelItem(i)->data(NameColumn, Qt::UserRole).toString());
        sourceMetadataTicket = QvAsync::run(
                *this,
                [previous = std::move(previous), paths = std::exchange(pendingSources, { }),
                 token = lifetime] {
                    Q_UNUSED(token)
                    QList<SourceStamp> files;
                    QSet<QByteArray> versions;
                    QSet<QString> scanned;
                    for (const auto &path : previous) {
                        if (QvAsync::isCanceled())
                            return files;
                        auto stamp = QvFile::stamp(path);
                        versions.insert(stamp.version);
                        scanned.insert(path);
                        files.append({ path, std::move(stamp) });
                    }
                    for (const auto &path : paths) {
                        if (files.size() >= 500 || QvAsync::isCanceled())
                            break;
                        if (scanned.contains(path))
                            continue;
                        scanned.insert(path);
                        auto stamp = QvFile::stamp(path);
                        if (stamp.version.isEmpty() || versions.contains(stamp.version))
                            continue;
                        versions.insert(stamp.version);
                        files.append({ path, std::move(stamp) });
                    }
                    return files;
                },
                [this](QList<SourceStamp> files) {
                    sourceMetadataTicket.reset();
                    applySourceProbe(files);
                    startSourceProbe();
                },
                0, QvAsync::Lane::FileMetadata);
        updateControls();
    }

    void applySourceProbe(const QList<SourceStamp> &files)
    {
        const auto defaultIcon = style()->standardIcon(QStyle::SP_FileIcon);
        bool sourcesUpdated = false;
        QList<QTreeWidgetItem *> additions;
        for (const auto &[path, stamp] : files) {
            auto *item = sourceRows.value(path);
            if (item && stamp.version == item->data(NameColumn, SourceVersionRole).toByteArray())
                continue;
            if (!item) {
                const QFileInfo file(path);
                item = new QTreeWidgetItem;
                additions.append(item);
                sourceRows.insert(path, item);
                item->setText(NameColumn, file.fileName());
                item->setTextAlignment(NameColumn, Qt::AlignLeft | Qt::AlignVCenter);
                item->setData(NameColumn, Qt::UserRole, path);
                item->setToolTip(NameColumn, path.toHtmlEscaped());
                if (single) {
                    singleThumbnail->setPixmap(defaultIcon.pixmap(36));
                    setShortText(sourceTitle, file.fileName(), 400);
                    sourceMetadata->setText(file.suffix().toUpper());
                }
            }
            item->setData(NameColumn, SourceVersionRole, stamp.version);
            item->setData(NameColumn, SourceBytesRole, stamp.bytes);
            item->setIcon(ThumbnailColumn, defaultIcon);
            if (!stamp.version.isEmpty())
                requestThumbnail(path, stamp.version);
            sourcesUpdated = true;
        }
        sourceList->addTopLevelItems(additions);
        if (single || sourcesUpdated) {
            sourcesChanged();
        } else {
            updateControls();
            if (plan.isEmpty() && !autoPreview.isActive())
                startPreview();
        }
        if (singleOpening) {
            const bool hasSource = sourceList->topLevelItemCount() > 0;
            singleOpening->previewReady = !hasSource || invalidCustomDimensions();
            singleOpening->thumbnailReady = !hasSource;
            presentPreparedSingle();
        }
    }

    void changed()
    {
        ++revision;
        probeCancelled->store(true);
        cancelSizeMeasurement();
        measuredSizes.clear();
        summary->setToolTip({ });
        losslessOnly = false;
        const bool hadPreview = !plan.isEmpty();
        plan = { };
        updateDimensionPlaceholders();
        updateControls();
        autoPreview.stop();
        inlineInformation->hide();
        example->hide();
        if (hadPreview) {
            for (int i = 0; i < sourceList->topLevelItemCount(); ++i) {
                auto *item = sourceList->topLevelItem(i);
                item->setText(SizeColumn, { });
                item->setText(EstimateColumn, { });
                item->setToolTip(EstimateColumn, { });
                item->setToolTip(NameColumn,
                                 item->data(NameColumn, Qt::UserRole).toString().toHtmlEscaped());
            }
        }
        if (invalidCustomDimensions()) {
            summary->setText(
                    previousUnit == "px"
                            ? localized("Enter a positive whole number of pixels, or leave it "
                                        "blank for Auto.")
                            : localized("Enter a positive size, or leave it blank for Auto."));
        } else if (sourceList->topLevelItemCount() && !running) {
            summary->setText(localized("Inspecting sources…"));
            if (singleOpening)
                startPreview();
            else
                autoPreview.start();
        } else {
            summary->setText(localized("Choose image files to convert."));
        }
        if (single && isVisible())
            windowFit.start(0);
    }

    QString batchSuffix() const
    {
        return name->text().isEmpty() ? QStringLiteral("-converted") : name->text();
    }

    bool namesCurrent() const
    {
        return single || plan.value("options").toObject().value("suffix") == batchSuffix();
    }

    bool invalidBatchNames() const
    {
        if (single)
            return false;
        for (const auto &entry : plan.value("items").toArray()) {
            if (entry.toObject().value("error") == "output-name")
                return true;
        }
        return false;
    }

    void nameEdited()
    {
        if (single) {
            changed();
            return;
        }
        updateControls();
        if (plan.value("options").isObject()) {
            if (namesCurrent())
                autoPreview.stop();
            else
                autoPreview.start();
        }
    }

    QJsonObject request() const
    {
        QJsonArray sources;
        for (int i = 0; i < sourceList->topLevelItemCount(); ++i)
            sources.append(sourceList->topLevelItem(i)->data(NameColumn, Qt::UserRole).toString());
        const QString size = sizeMode->currentData().toString();
        const QString format = target->currentData().toString();
        return { { "sources", sources },
                 { "directory", chosenDirectory },
                 { "target", format },
                 { "batch", !single },
                 { "standardDefaults", true },
                 { "name", single && name->text() != defaultName ? name->text() : QString() },
                 { "suffix", single ? QString("-converted") : batchSuffix() },
                 { "sizeMode", size },
                 { "unit", size == "custom" ? unit->currentData().toString() : QString("px") },
                 { "width", size == "custom" ? dimensionValue(width).value_or(0) : 0 },
                 { "height", size == "custom" ? dimensionValue(height).value_or(0) : 0 },
                 { "percent", size == "percent" ? percent->value() : 100 },
                 { "limitEnlarge", offersEnlargementLimit() && noEnlarge->isChecked() },
                 { "lock", size != "custom" || lock->isChecked() },
                 { "quality", quality->value() } };
    }

    void startPreview()
    {
        if (running || showingResult || probing || !sourceList->topLevelItemCount()
            || sourceMetadataTicket || !pendingSources.isEmpty() || invalidCustomDimensions())
            return;
        probing = true;
        probeRevision = revision;
        probeCancelled = std::make_shared<std::atomic_bool>(false);
        namesOnlyPreview = !single && plan.value("options").isObject();
        const auto completion = [this](QJsonObject incoming) {
            finishPreview(std::move(incoming));
        };
        if (namesOnlyPreview) {
            previewTicket = QvAsync::run(
                    *this,
                    [validatedGeometry = plan, suffix = batchSuffix(), cancel = probeCancelled] {
                        return ImageConversion::replanBatchNames(validatedGeometry, suffix,
                                                                 *cancel);
                    },
                    completion, 0, QvAsync::Lane::ConversionPreview);
        } else {
            previewTicket = QvAsync::run(
                    *this,
                    [draft = request(), token = lifetime, cancel = probeCancelled] {
                        Q_UNUSED(token);
                        auto inspected = ImageConversion::preflight(draft, *cancel);
                        return ImageConversion::measureSizes(std::move(inspected), *cancel, true);
                    },
                    completion, 0, QvAsync::Lane::ConversionPreview);
        }
    }

    void finishPreview(QJsonObject incoming)
    {
        probing = false;
        if (running || showingResult)
            return;
        if (revision != probeRevision) {
            if (!autoPreview.isActive())
                startPreview();
            return;
        }
        if (namesOnlyPreview && namesCurrent()
            && incoming.value("options").toObject().value("suffix") != batchSuffix())
            return;
        plan = incoming;
        if (namesOnlyPreview) {
            updatePreviewFeedback();
            return;
        }
        const auto items = plan.value("items").toArray();
        if (!userTarget && !items.isEmpty()) {
            QString recommended = "jpg";
            bool animation = false;
            bool pages = false;
            for (const auto &entry : items) {
                const auto item = entry.toObject();
                const auto kind = item.value("type").toString();
                animation |= kind == "animation";
                pages |= kind == "pages";
                if (item.value("alpha").toBool() || item.value("highDepth").toBool()
                    || kind == "vector")
                    recommended = "png";
            }
            if (animation != pages)
                recommended = animation ? "webp" : "tiff";
            if (animation && pages)
                recommended = target->currentData().toString();
            userTarget = true;
            if (target->currentData().toString() != recommended) {
                target->setCurrentIndex(target->findData(recommended));
                return;
            }
            if (revision != probeRevision)
                return;
        }
        updateSourceReference(items);
        const QString format = target->currentData().toString();
        if (chosenDirectory.isEmpty())
            showDirectory(plan.value("directory").toString());
        QHash<QString, QJsonObject> bySource;
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            bySource.insert(item.value("source").toString(), item);
        }
        const QLocale locale;
        for (int i = 0; i < sourceList->topLevelItemCount(); ++i) {
            auto *row = sourceList->topLevelItem(i);
            const auto path = row->data(NameColumn, Qt::UserRole).toString();
            const auto item = bySource.take(path);
            const auto dimensions = item.value("dimensions").toArray();
            if (single) {
                const auto sizes = item.value("sizes").toArray();
                const int first = item.value("first").toInt();
                QString metadata = QFileInfo(path).suffix().toUpper();
                if (first >= 0 && first < sizes.size()) {
                    const auto size = sizes.at(first).toArray();
                    metadata += localized(" · %1 × %2 px")
                                        .arg(size.at(0).toInt())
                                        .arg(size.at(1).toInt());
                }
                const auto inputBytes = row->data(NameColumn, SourceBytesRole).toLongLong();
                if (inputBytes > 0)
                    metadata = localized("%1 · %2").arg(metadata,
                                                        locale.formattedDataSize(inputBytes, 1));
                if (item.value("alpha").toBool()
                    && (format == "png" || format == "tiff" || format == "webp"))
                    metadata += localized(" · Transparency preserved");
                sourceMetadata->setText(metadata);
            }
            if (dimensions.isEmpty()
                || (item.contains("error") && item.value("error") != "output-name")) {
                const auto reason = item.contains("error")
                        ? errorLabel(item.value("error").toString(), format)
                        : localized("Excluded or duplicate");
                row->setText(SizeColumn, localized("Excluded"));
                row->setToolTip(NameColumn, (path + '\n' + reason).toHtmlEscaped());
                continue;
            }
            const auto size = dimensions.first().toArray();
            const auto estimate = qRound64(item.value("estimatedBytes").toDouble());
            row->setText(SizeColumn,
                         localized("%1 × %2").arg(size.at(0).toInt()).arg(size.at(1).toInt()));
            showEstimate(row, estimate);
            row->setToolTip(NameColumn, path.toHtmlEscaped());
        }
        startSizeMeasurement(items);
        updatePreviewFeedback();
    }

    static QString exactSize(qint64 bytes)
    {
        return bytes > 0 ? QLocale().toString(bytes) + QStringLiteral(" B") : QString();
    }

    static void showEstimate(QTreeWidgetItem *row, qint64 bytes)
    {
        row->setText(EstimateColumn,
                     bytes > 0 ? QLocale().formattedDataSize(bytes, 1) : QStringLiteral("—"));
        row->setToolTip(EstimateColumn, exactSize(bytes));
    }

    void cancelSizeMeasurement()
    {
        if (sizeMeasureCancel)
            sizeMeasureCancel->store(true);
        sizeMeasureCancel.reset();
        QvAsync::cancel(sizeMeasurementTicket);
        sizeMeasurementTicket.reset();
    }

    void startSizeMeasurement(const QJsonArray &items)
    {
        const auto needsMeasurement =
                std::any_of(items.begin(), items.end(), [](const auto &entry) {
                    const auto item = entry.toObject();
                    return !item.contains("error") && !item.contains("estimatedBytes");
                });
        if (!needsMeasurement || plan.contains("error") || (!isVisible() && !singleOpening))
            return;
        cancelSizeMeasurement();
        sizeMeasurementRevision = revision;
        sizeMeasureCancel = std::make_shared<std::atomic_bool>(false);
        sizeMeasurementTicket = QvAsync::run(
                *this,
                [draft = plan, cancel = sizeMeasureCancel, token = lifetime]() mutable {
                    Q_UNUSED(token);
                    return ImageConversion::measureSizes(std::move(draft), *cancel);
                },
                [this](QJsonObject result) { finishSizeMeasurement(result); }, 0,
                QvAsync::Lane::ConversionEstimate);
    }

    void finishSizeMeasurement(const QJsonObject &result)
    {
        if (!sizeMeasureCancel || sizeMeasurementRevision != revision || running || showingResult)
            return;
        sizeMeasureCancel.reset();
        const auto measured = result.value("items").toArray();
        for (const auto &entry : measured) {
            const auto item = entry.toObject();
            const auto estimate = qRound64(item.value("estimatedBytes").toDouble());
            if (estimate > 0)
                measuredSizes.insert(item.value("source").toString(), estimate);
        }
        for (int i = 0; i < sourceList->topLevelItemCount(); ++i) {
            auto *row = sourceList->topLevelItem(i);
            const auto path = row->data(NameColumn, Qt::UserRole).toString();
            if (const qint64 bytes = measuredSizes.value(path); bytes > 0)
                showEstimate(row, bytes);
        }
        updatePreviewFeedback();
    }

    void updatePreviewFeedback()
    {
        const auto items = plan.value("items").toArray();
        const auto format = target->currentData().toString();
        const bool current = namesCurrent();
        QStringList impacts;
        QSet<QString> seenImpacts;
        qint64 totalBytes = 0;
        int conflicts = 0;
        bool hasGeometry = false;
        bool allSizesKnown = true;
        losslessOnly = true;
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            if (item.contains("error") && (single || item.value("error") != "output-name")) {
                if (single)
                    impacts.append(errorLabel(item.value("error").toString(), format));
                continue;
            }
            hasGeometry = true;
            const auto estimate =
                    measuredSizes.value(item.value("source").toString(),
                                        qRound64(item.value("estimatedBytes").toDouble()));
            allSizesKnown &= estimate > 0;
            totalBytes += estimate;
            losslessOnly &= item.value("lossless").toBool();
            conflicts += item.value("conflicts").toInt();
            for (const auto &impact : item.value("impacts").toArray()) {
                const auto code = impact.toString();
                if (!seenImpacts.contains(code)) {
                    impacts.append(impactLabel(code));
                    seenImpacts.insert(code);
                }
            }
        }
        losslessOnly &= hasGeometry;
        if (conflicts && current)
            impacts.append(localized("Existing names will receive a numbered suffix."));
        inlineInformation->setText(impacts.join('\n'));
        inlineInformation->setVisible(!impacts.isEmpty());

        if (single && !items.isEmpty()) {
            const auto first = items.first().toObject();
            const auto outputs = first.value("outputs").toArray();
            const auto sizes = first.value("dimensions").toArray();
            QString output = outputs.isEmpty() ? QString() : outputs.first().toString();
            if (!sizes.isEmpty() && !output.isEmpty()) {
                const auto size = sizes.first().toArray();
                output +=
                        localized(" · %1 × %2 px").arg(size.at(0).toInt()).arg(size.at(1).toInt());
            }
            setShortText(example, output, 430);
            example->setVisible(!output.isEmpty());
        }
        summary->setToolTip({ });
        if (plan.contains("error"))
            summary->setText(errorLabel(plan.value("error").toString(), format));
        else if (current && invalidBatchNames())
            summary->setText(
                    localized("Some output names are invalid. Edit the file name suffix."));
        else if (hasGeometry && !allSizesKnown)
            summary->setText(sizeMeasureCancel ? localized("Estimating file size…")
                                               : localized("File size estimate unavailable."));
        else if (totalBytes > 0) {
            summary->setToolTip(exactSize(totalBytes));
            summary->setText(localized("Est. file size: %1")
                                     .arg(QLocale().formattedDataSize(totalBytes, 1)));
        } else
            summary->setText(localized("No files are ready to convert."));
        updateControls();
        if (singleOpening) {
            singleOpening->previewReady = true;
            presentPreparedSingle();
        } else if ((single || fitOnPreview) && isVisible()) {
            fitOnPreview = false;
            windowFit.start(0);
        }
        if (!current && plan.value("options").isObject())
            autoPreview.start();
    }

    bool offersEnlargementLimit() const
    {
        const auto mode = sizeMode->currentData();
        return !single && (mode == "custom" || (mode == "percent" && percent->value() > 100));
    }

    void updateControls()
    {
        const QString format = target->currentData().toString();
        const auto mode = sizeMode->currentData().toString();
        const bool options = !running && !showingResult;
        const bool webp = format == "webp";
        const bool custom = mode == "custom";
        const int reserveWidth = single ? 0 : batchSettingsMinimumWidth;
        if (settingsWidthReserve->minimumSize().width() != reserveWidth) {
            settingsWidthReserve->changeSize(reserveWidth, 0, QSizePolicy::Fixed,
                                             QSizePolicy::Fixed);
            settingsLayout->invalidate();
        }
        const auto unitId = unit->currentData().toString();
        percentLabel->setVisible(mode == "percent");
        percent->setVisible(mode == "percent");
        widthLabel->setVisible(custom);
        width->setVisible(custom);
        heightLabel->setVisible(custom);
        height->setVisible(custom);
        unit->setVisible(custom);
        resolutionLabel->setVisible(custom && unitId != "px" && unitId != "percent");
        lock->setVisible(custom);
        reset->setVisible(custom);
        noEnlarge->setVisible(offersEnlargementLimit());
        {
            const QSignalBlocker hold(noEnlarge);
            noEnlarge->setChecked(limitEnlargement.value_or(false));
        }
        const auto label = single ? localized("Output Name") : localized("File Name Suffix");
        nameLabel->setText(label);
        name->setAccessibleName(label);
        extension->setText("." + format);
        extension->setVisible(single);
        const bool showQuality = format == "jpg" || (webp && !losslessOnly);
        qualityLabel->setVisible(showQuality);
        qualityFields->setVisible(showQuality);
        quality->setEnabled(showQuality);
        qualitySlider->setEnabled(showQuality);
        customFields->setVisible(custom);
        aspectFields->setVisible(custom);
        singleSource->setVisible(single);
        queue->setVisible(!single);
        const int sources = sourceList->topLevelItemCount();
        remove->setEnabled(options && !sourceMetadataTicket && pendingSources.isEmpty()
                           && !sourceList->selectedItems().isEmpty());
        queueTitle->setText(localized("Source Images (%1)").arg(sources));
        dropHint->setVisible(sources == 0);
        editor->setVisible(options);
        progressPage->setVisible(running);
        resultPage->setVisible(showingResult);
        resultList->setVisible(showingResult && details->isChecked());
        summary->setVisible(options);
        const int outputs = plan.value("outputCount").toInt();
        convert->setVisible(options);
        QString submitText = localized("Convert");
        if (!single && outputs > 0)
            submitText = outputs == 1 ? localized("Convert 1 Image")
                                      : localized("Convert %1 Images").arg(outputs);
        convert->setText(submitText);
        convert->setEnabled(options && canConvert());
        convert->setDefault(options);
        close->setText(running ? localized("Hide")
                               : (showingResult ? localized("Done") : localized("Cancel")));
        close->setDefault(showingResult);
        cancel->setVisible(running);
        cancel->setEnabled(!cancelled);
        retry->setVisible(showingResult && retryable);
        changeDestination->setVisible(showingResult && destinationError && !savedOutputs);
        updateResultActions();
    }

    void updateResultActions()
    {
        const auto *item = resultList->currentItem();
        const bool present = item && !item->data(Qt::UserRole).toString().isEmpty();
        auto openPolicy = open->sizePolicy();
        const bool reserveOpen = showingResult && savedOutputs > 0;
        if (openPolicy.retainSizeWhenHidden() != reserveOpen) {
            openPolicy.setRetainSizeWhenHidden(reserveOpen);
            open->setSizePolicy(openPolicy);
        }
        open->setVisible(showingResult && present && (records.size() == 1 || details->isChecked()));
        open->setText(showingResult && (!single || records.size() > 1)
                              ? localized("Open Selected Image")
                              : localized("Open Image"));
        reveal->setVisible(showingResult && savedOutputs > 0);
    }

    bool canConvert() const
    {
        return !sourceMetadataTicket && pendingSources.isEmpty() && !plan.contains("error")
                && plan.value("outputCount").toInt() > 0 && namesCurrent() && !invalidBatchNames();
    }

    void confirm()
    {
        if (running || !canConvert())
            return;
        const QString format = target->currentData().toString();
        QStringList impacts;
        QStringList excluded;
        const auto items = plan.value("items").toArray();
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            const QString file = QFileInfo(item.value("source").toString()).fileName();
            if (item.contains("error")) {
                excluded.append(file + " — " + errorLabel(item.value("error").toString(), format));
                continue;
            }
            const auto codes = item.value("impacts").toArray();
            for (const auto &code : codes) {
                if (requiresConfirmation(code.toString()))
                    impacts.append(file + " — " + impactLabel(code.toString()));
            }
        }
        if (!impacts.isEmpty() || !excluded.isEmpty()) {
            if (reviewVisible)
                return;
            const auto approvedPlan = plan;
            const int total = plan.value("outputCount").toInt();
            const auto folder = plan.value("directory").toString();
            QDialog review(this, Qt::Sheet);
            review.setObjectName("conversionReview");
            review.setWindowTitle(localized("Confirm Format Conversion"));
            review.setWindowModality(Qt::WindowModal);
            review.setFixedWidth(370);
            auto *layout = new QVBoxLayout(&review);
            layout->setContentsMargins(18, 15, 18, 15);
            layout->setSpacing(10);
            auto *title = makeLabel(&review, true, 15);
            title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
            title->setText(localized("Review Conversion Changes"));
            layout->addWidget(title);
            auto *destination = makeLabel(&review);
            destination->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
            setShortText(destination,
                         localized("%1 · %2 files · %3")
                                 .arg(format.toUpper())
                                 .arg(total)
                                 .arg(folderName(folder)),
                         322);
            destination->setToolTip(folder.toHtmlEscaped());
            layout->addWidget(destination);
            if (!excluded.isEmpty()) {
                impacts.append(localized("%1 source(s) will be excluded.").arg(excluded.size()));
                impacts.append(excluded);
            }
            const auto message = impacts.join('\n');
            if (impacts.size() <= 3 && message.size() <= 300) {
                auto *explanation = new QLabel(message, &review);
                explanation->setTextFormat(Qt::PlainText);
                explanation->setWordWrap(true);
                layout->addWidget(explanation);
            } else {
                auto *explanation = new QPlainTextEdit(message, &review);
                explanation->setReadOnly(true);
                explanation->setMaximumHeight(148);
                layout->addWidget(explanation);
            }
            auto *buttons = new QDialogButtonBox(&review);
            auto *cancelReview =
                    buttons->addButton(localized("Cancel"), QDialogButtonBox::RejectRole);
            auto *confirmReview = buttons->addButton(localized("Continue Conversion"),
                                                     QDialogButtonBox::AcceptRole);
            cancelReview->setAutoDefault(false);
            confirmReview->setDefault(true);
            connect(buttons, &QDialogButtonBox::accepted, &review, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &review, &QDialog::reject);
            layout->addWidget(buttons);
            NativeDialogs::applyTheme(&review);
            reviewVisible = true;
            const bool accepted = review.exec() == QDialog::Accepted;
            reviewVisible = false;
            if (!accepted || approvedPlan != plan || !canConvert())
                return;
        }
        auto options = plan.value("options").toObject();
        options.insert("approved", true);
        options.insert("exclude", !excluded.isEmpty());
        plan.insert("options", options);
        records = { };
        startJob();
    }

    void startJob()
    {
        openingPlacement.reset();
        autoPreview.stop();
        probeCancelled->store(true);
        cancelSizeMeasurement();
        ++revision;
        cancelled = false;
        backgroundJob = false;
        running = true;
        showingResult = false;
        heldQuit = qvApp->quitOnLastWindowClosed();
        qvApp->setQuitOnLastWindowClosed(false);
        progressTitle->setText(localized("Converting Images"));
        showProgress(0, ImageConversion::pendingSources(plan), { });
        setWindowTitle(editorTitle());
        updateControls();
        fitWindow();
        const auto task = plan;
        const auto token = lifetime;
        job.setFuture(QtConcurrent::run(&publicationPool, [this, task, token] {
            return ImageConversion::execute(
                    task, cancelled, [this](int completed, int total, const QString &source) {
                        QMetaObject::invokeMethod(
                                this,
                                [this, completed, total, source] {
                                    if (running)
                                        showProgress(completed, total, source);
                                },
                                Qt::QueuedConnection);
                    });
        }));
    }

    void showProgress(int completed, int total, const QString &source)
    {
        progress->setRange(0, qMax(1, total));
        progress->setValue(completed);
        const int percentComplete = total ? completed * 100 / total : 0;
        progressCount->setText(localized("%1 of %2 processed · %3%")
                                       .arg(completed)
                                       .arg(total)
                                       .arg(percentComplete));
        if (!source.isEmpty())
            setShortText(progressSource,
                         localized("Processing %1").arg(QFileInfo(source).fileName()), 415);
        else
            setShortText(progressSource,
                         completed > 0 ? localized("Finishing conversion…")
                                       : localized("Preparing files…"),
                         415);
    }

    void retryJob()
    {
        auto options = plan.value("options").toObject();
        QJsonObject done;
        for (const auto &entry : records) {
            const auto result = entry.toObject();
            const QString status = result.value("status").toString();
            if (status == "failed" || status == "cancelled")
                continue;
            const QString i = QString::number(result.value("item").toInt());
            auto outputs = done.value(i).toArray();
            outputs.append(result.value("output"));
            done.insert(i, outputs);
        }
        options.insert("published", done);
        plan.insert("options", options);
        startJob();
    }

    void finishJob()
    {
        running = false;
        qvApp->setQuitOnLastWindowClosed(heldQuit);
        showingResult = true;
        resultList->clear();
        const auto result = job.result();
        const auto entries = result.value("results").toArray();
        QJsonArray retained;
        for (const auto &entry : records) {
            const auto status = entry.toObject().value("status").toString();
            if (status != "failed" && status != "cancelled")
                retained.append(entry);
        }
        for (const auto &entry : entries)
            retained.append(entry);
        records = retained;
        const QString format = target->currentData().toString();
        savedOutputs = 0;
        retryable = false;
        const QString taskError = result.value("error").toString();
        destinationError = taskError.startsWith("destination-");
        int failed = 0, skipped = 0, stopped = 0, review = 0, sync = 0;
        QListWidgetItem *firstSaved = nullptr;
        const auto items = plan.value("items").toArray();
        const QLocale locale;
        for (const auto &entry : records) {
            const auto row = entry.toObject();
            const auto status = row.value("status").toString();
            const auto error = row.value("error").toString();
            const bool saved = status == "published" || status == "sync";
            QString label = row.value("name").toString();
            if (saved) {
                const auto item = items.at(row.value("item").toInt(-1)).toObject();
                const auto size = item.value("dimensions")
                                          .toArray()
                                          .at(row.value("output").toInt(-1))
                                          .toArray();
                if (size.size() == 2)
                    label += localized(" · %1 × %2 px")
                                     .arg(size.at(0).toInt())
                                     .arg(size.at(1).toInt());
                if (row.value("bytes").isDouble())
                    label = localized("%1 · %2").arg(
                            label, locale.formattedDataSize(row.value("bytes").toInteger(), 1));
            }
            if (status != "published")
                label += " — " + statusLabel(status);
            if (!error.isEmpty())
                label += " · " + errorLabel(error, format);
            auto *item = new QListWidgetItem(label);
            if (error.isEmpty())
                resultList->addItem(item);
            else
                resultList->insertItem(failed + review, item);
            item->setData(Qt::UserRole, row.value("path").toString());
            item->setData(Qt::UserRole + 1, row.value("identity").toString());
            if (saved && !firstSaved && !row.value("path").toString().isEmpty())
                firstSaved = item;
            savedOutputs += saved;
            failed += status == "failed";
            skipped += status == "skipped";
            stopped += status == "cancelled";
            review += status == "uncertain";
            sync += status == "sync";
            destinationError |= error.startsWith("destination-");
            retryable |= (status == "failed" && error != "source-changed") || status == "cancelled";
        }
        int exclusions = 0;
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            if (!item.contains("error"))
                continue;
            const auto source = QFileInfo(item.value("source").toString()).fileName();
            const auto reason = errorLabel(item.value("error").toString(), format);
            resultList->insertItem(failed + review + exclusions,
                                   source + " — " + localized("Excluded") + " · " + reason);
            ++exclusions;
            ++skipped;
        }
        const bool needsAttention =
                !taskError.isEmpty() || failed || review || sync || destinationError;
        QString headline;
        if (!savedOutputs && (failed || !taskError.isEmpty()))
            headline = localized("Conversion Failed");
        else if (needsAttention)
            headline = localized("Conversion Needs Attention");
        else if (stopped)
            headline = localized("Conversion Cancelled");
        else if (skipped)
            headline = localized("Conversion Completed with Skipped Files");
        else
            headline = single && savedOutputs == 1 ? localized("Image Converted")
                                                   : localized("All Images Converted");
        resultTitle->setText(headline);
        setWindowTitle(localized("Conversion Results"));
        QStringList counts{ localized("Saved %1").arg(savedOutputs) };
        if (failed)
            counts.append(localized("Failed %1").arg(failed));
        if (skipped)
            counts.append(localized("Skipped %1").arg(skipped));
        if (stopped)
            counts.append(localized("Cancelled %1").arg(stopped));
        if (review)
            counts.append(localized("Needs review %1").arg(review));
        if (sync)
            counts.append(localized("Sync pending %1").arg(sync));
        const auto resultCounts = counts.join(QStringLiteral("  ·  "));
        resultStats->setText(taskError.isEmpty()
                                     ? resultCounts
                                     : errorLabel(taskError, format) + '\n' + resultCounts);
        const auto folder = plan.value("directory").toString();
        resultLocation->setText(
                localized("%1 · %2").arg(format.toUpper(), QDir::toNativeSeparators(folder)));
        resultLocation->setVisible(!folder.isEmpty());
        details->setText(localized("Details (%1)").arg(resultList->count()));
        details->setVisible(resultList->count() > 0);
        const bool expandDetails = (needsAttention || skipped) && resultList->count();
        resultList->setCurrentItem(expandDetails ? resultList->item(0) : firstSaved);
        int rowsHeight = 2 * resultList->frameWidth();
        for (int row = 0; row < resultList->count() && rowsHeight < 190; ++row)
            rowsHeight +=
                    qMax(resultList->fontMetrics().height() + 2, resultList->sizeHintForRow(row));
        resultList->setFixedHeight(qMin(rowsHeight, 190));
        {
            const QSignalBlocker blocked(details);
            details->setChecked(expandDetails);
            details->setArrowType(details->isChecked() ? Qt::DownArrow : Qt::RightArrow);
        }
        if (savedOutputs)
            qvApp->invalidateFolderListings();
        updateControls();
        fitWindow();
        windowFit.start(0);
        if (exitDecision) {
            auto continuation = std::move(exitDecision);
            exitDecision = { };
            continuation(true);
        }
    }

    QWidget *editor, *queue, *singleSource, *customFields, *aspectFields, *qualityFields;
    QVBoxLayout *settingsLayout;
    QSpacerItem *settingsWidthReserve;
    int batchSettingsMinimumWidth = 0;
    bool fitInitialWidth = false;
    QWidget *progressPage, *resultPage;
    QTreeWidget *sourceList;
    QListWidget *resultList;
    QComboBox *target, *sizeMode, *unit;
    QSpinBox *percent, *quality;
    QSlider *qualitySlider;
    QCheckBox *lock, *noEnlarge;
    QLineEdit *directory, *name, *width, *height;
    QPushButton *add, *remove, *convert, *cancel, *close, *open, *reveal, *retry, *reset,
            *changeDestination;
    QLabel *summary, *nameLabel, *resolutionLabel, *widthLabel, *heightLabel, *qualityLabel,
            *percentLabel;
    QLabel *queueTitle, *dropHint, *singleThumbnail, *sourceTitle, *sourceMetadata, *extension;
    QLabel *example, *inlineInformation, *progressTitle, *progressSource, *progressCount;
    QLabel *resultTitle, *resultStats, *resultLocation;
    QToolButton *details;
    QProgressBar *progress;
    QTimer autoPreview, windowFit;
    struct OpeningPlacement
    {
        QRect available;
        QPoint anchor;
        QPoint position;
    };
    std::optional<OpeningPlacement> openingPlacement;
    struct SingleOpening
    {
        QPointer<QWidget> owner;
        bool ownerRequired;
        bool previewReady = false;
        bool thumbnailReady = false;
    };
    std::optional<SingleOpening> singleOpening;
    QThreadPool publicationPool;
    QFutureWatcher<QJsonObject> job;
    QvAsync::Ticket previewTicket, sizeMeasurementTicket;
    QvAsync::Ticket sourceMetadataTicket;
    QStringList pendingSources;
    QHash<QString, QTreeWidgetItem *> sourceRows;
    QList<QvAsync::Ticket> thumbnailTickets;
    QJsonObject plan;
    QJsonArray records;
    QHash<QString, int> qualityByFormat;
    QHash<QString, qint64> measuredSizes;
    std::shared_ptr<void> lifetime;
    std::shared_ptr<std::atomic_bool> sizeMeasureCancel;
    std::atomic_bool cancelled{ false };
    std::shared_ptr<std::atomic_bool> probeCancelled = std::make_shared<std::atomic_bool>(false);
    std::function<void(bool)> exitDecision;
    QPointer<QDialog> exitPrompt;
    QSize reference;
    QString chosenDirectory, defaultName;
    QString previousUnit = "px";
    bool widthDrives = true;
    bool mixedRatios = false;
    std::optional<bool> limitEnlargement;
    bool losslessOnly = false;
    quint64 revision = 0, probeRevision = 0, sizeMeasurementRevision = 0, thumbnailGeneration = 0;
    int savedOutputs = 0;
    bool reviewVisible = false, destinationError = false, backgroundJob = false;
    bool namesOnlyPreview = false, fitOnPreview = false;
    bool single = false, userTarget = false, probing = false, running = false;
    bool showingResult = false, retryable = false, heldQuit = true;
};

Panel *panel = nullptr;

Panel &ensurePanel()
{
    if (!panel)
        panel = new Panel;
    return *panel;
}
} // namespace

void ConversionDialog::showSingle(const QString &path, std::shared_ptr<void> lifetime,
                                  QWidget *owner)
{
    if (!path.isEmpty())
        ensurePanel().configure(owner, true, path, std::move(lifetime));
}

void ConversionDialog::showBatch(QWidget *owner)
{
    ensurePanel().configure(owner, false);
}

bool ConversionDialog::deferExit(const std::function<void(bool)> &continuation)
{
    return panel && panel->delayExit(continuation);
}

void ConversionDialog::stopAndClose()
{
    delete panel;
    panel = nullptr;
}
