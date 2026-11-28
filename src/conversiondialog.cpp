#include "conversiondialog.h"
#include "imageconversion.h"
#include "nativedialogs.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"

#include <QCheckBox>
#include <QComboBox>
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
#include <QPointer>
#include <QMimeData>
#include <QProgressBar>
#include <QRegularExpression>
#include <QProcess>
#include <QSignalBlocker>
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
#include <QtConcurrentRun>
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
    if (code == "reduce-depth")
        return localized("Color precision is reduced to 8 bits per channel.");
    if (code == "color-conversion")
        return localized("The source colors are converted to sRGB.");
    if (code == "palette")
        return localized("GIF limits colors and uses binary transparency.");
    if (code == "animation-timeline")
        return localized("The selected frames are saved without their animation timeline.");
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
    if (code == "unsupported-source" || code == "apng-unavailable" || code == "hdr-unavailable")
        return localized("This source representation cannot be converted.");
    if (code == "dimension-invalid")
        return localized("The requested image dimensions cannot be represented.");
    if (code == "dimension-limit")
        return localized("%1 supports up to %2 pixels per side.")
                .arg(target.toUpper(), QLocale().toString(ImageConversion::encoderSideLimit(target)));
    if (code == "source-dimensions")
        return localized("The source dimensions cannot be read.");
    if (code == "memory-budget")
        return localized("This conversion needs more memory than the worker can use.");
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
        return localized("The target cannot represent this timeline. Export separate frames.");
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
    return impact == "animation-timeline" || impact == "page-structure"
            || impact == "reduce-depth" || impact == "palette";
}

enum SourceColumn { ThumbnailColumn, NameColumn, SizeColumn, EstimateColumn };

class Panel : public QDialog
{
public:
    Panel()
    {
        setObjectName("formatConversion");
        setAttribute(Qt::WA_QuitOnClose, true);
        setWindowFlag(Qt::WindowContextHelpButtonHint, false);
        setWindowTitle(localized("Format Conversion"));
        NativeDialogs::applyTheme(this);
        setAcceptDrops(true);
        pool.setMaxThreadCount(1);
        thumbnails.setMaxThreadCount(1);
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
        sourceList->setAlternatingRowColors(true);
        sourceList->setIconSize(QSize(24, 24));
        sourceList->setIndentation(0);
        sourceList->setHeaderLabels({ QString(), localized("Name"), localized("Output size"),
                                      localized("Estimated size") });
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
        percent = spin(1, std::numeric_limits<int>::max(), 100, localized("Scale percentage"), editor);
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
        auto *customLayout = new QVBoxLayout(customFields);
        customLayout->setContentsMargins(0, 0, 0, 0);
        customLayout->setSpacing(6);
        auto *axes = new QHBoxLayout;
        axes->setSpacing(6);
        width->setMinimumWidth(48);
        height->setMinimumWidth(48);
        axes->addWidget(widthLabel);
        axes->addWidget(width);
        axes->addWidget(heightLabel);
        axes->addWidget(height);
        customLayout->addLayout(axes);
        auto *units = new QHBoxLayout;
        units->addWidget(unit);
        units->addWidget(resolution);
        units->addStretch();
        customLayout->addLayout(units);
        form->addRow(customFields);

        aspectFields = new QWidget(editor);
        auto *sizeOptions = new QHBoxLayout(aspectFields);
        sizeOptions->setContentsMargins(0, 0, 0, 0);
        lock = new QCheckBox(localized("Lock aspect ratio"), editor);
        lock->setObjectName("conversionLockAspectRatio");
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
        quality->setSuffix("%");
        qualitySlider = new QSlider(Qt::Horizontal, editor);
        qualitySlider->setRange(1, 100);
        qualitySlider->setValue(quality->value());
        qualitySlider->setAccessibleName(localized("Image quality"));
        qualityRow->addWidget(qualitySlider, 1);
        qualityRow->addWidget(quality);
        qualityLabel = new QLabel(localized("Quality"), editor);
        qualityLabel->setBuddy(qualitySlider);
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
        nameLabel->setMinimumWidth(qMax(nameWidth, nameLabel->sizeHint().width()));
        auto *nameRow = new QHBoxLayout;
        nameRow->addWidget(name, 1);
        extension = makeLabel(editor);
        extension->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        nameRow->addWidget(extension);
        outputForm->addRow(nameLabel, nameRow);
        settings->addLayout(outputForm);
        example = makeLabel(editor);
        settings->addWidget(example);
        inlineInformation = makeLabel(editor);
        inlineInformation->setObjectName("conversionInlineInformation");
        inlineInformation->setWordWrap(true);
        settings->addWidget(inlineInformation);
        settings->addStretch();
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
        resultLocation->setForegroundRole(QPalette::PlaceholderText);
        resultLayout->addWidget(resultLocation);
        details = new QToolButton(resultPage);
        details->setObjectName("conversionResultDetails");
        details->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        details->setCheckable(true);
        details->setArrowType(Qt::RightArrow);
        resultLayout->addWidget(details, 0, Qt::AlignLeft);
        resultList = new QListWidget(resultPage);
        resultList->setAccessibleName(localized("Conversion results"));
        resultList->setObjectName("conversionResults");
        resultList->setAlternatingRowColors(true);
        resultList->setMinimumHeight(100);
        resultList->setMaximumHeight(190);
        resultLayout->addWidget(resultList, 1);
        layout->addWidget(resultPage, 1);

        auto *commands = new QHBoxLayout;
        summary = makeLabel(this);
        summary->setObjectName("conversionSummary");
        summary->setWordWrap(true);
        commands->addWidget(summary, 1);
        open = new QPushButton(localized("Open Image"), this);
        reveal = new QPushButton(localized("Show in Finder"), this);
        retry = new QPushButton(localized("Retry Remaining"), this);
        changeDestination = new QPushButton(localized("Change Save Location…"), this);
        commands->addWidget(open);
        commands->addWidget(reveal);
        commands->addWidget(retry);
        commands->addWidget(changeDestination);
        cancel = new QPushButton(localized("Cancel Task"), this);
        close = new QPushButton(localized("Cancel"), this);
        convert = new QPushButton(localized("Convert"), this);
        convert->setObjectName("submitConversion");
        commands->addWidget(cancel);
        commands->addWidget(close);
        commands->addWidget(convert);
        layout->addLayout(commands);

        autoPreview.setSingleShot(true);
        autoPreview.setInterval(180);
        connect(&autoPreview, &QTimer::timeout, this, [this] { startPreview(); });
        windowFit.setSingleShot(true);
        connect(&windowFit, &QTimer::timeout, this, [this] { fitWindow(true); });
        connect(&preview, &QFutureWatcher<QJsonObject>::finished, this,
                [this] { finishPreview(); });
        connect(&job, &QFutureWatcher<QJsonObject>::finished, this, [this] { finishJob(); });
        connect(add, &QPushButton::clicked, this, [this] {
            append(QFileDialog::getOpenFileNames(this, localized("Choose Images")));
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            for (auto *item : sourceList->selectedItems())
                delete item;
            sourcesChanged();
        });
        connect(sourceList, &QTreeWidget::itemSelectionChanged, this, [this] {
            remove->setEnabled(!sourceList->selectedItems().isEmpty());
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
        connect(target, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [this] { changed(); });
        connect(target, qOverload<int>(&QComboBox::activated), this, [this] { userTarget = true; });
        connect(target, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            const QString format = target->currentData().toString();
            const QSignalBlocker blocker(quality);
            quality->setValue(qualityByFormat.value(format, format == "webp" ? 85 : 90));
            const QSignalBlocker sliderBlocker(qualitySlider);
            qualitySlider->setValue(quality->value());
        });
        connect(qualitySlider, &QSlider::valueChanged, quality, &QSpinBox::setValue);
        connect(quality, qOverload<int>(&QSpinBox::valueChanged), qualitySlider, &QSlider::setValue);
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
                if (ImageConversion::accessibleOutput(path,
                                                      item->data(Qt::UserRole + 1).toString())
                    && QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
                    hide();
                }
            }
        });
        connect(reveal, &QPushButton::clicked, this, [this] {
            if (details->isChecked()) {
                if (auto *item = resultList->currentItem()) {
                    const auto path = item->data(Qt::UserRole).toString();
                    if (ImageConversion::accessibleOutput(path, item->data(Qt::UserRole + 1).toString())) {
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
        connect(resultList, &QListWidget::currentItemChanged, this, [this] { updateResultActions(); });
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
        probeCancelled = true;
        pool.waitForDone();
        thumbnails.clear();
        thumbnails.waitForDone();
    }

    void configure(bool singleMode, const QString &path = { }, std::shared_ptr<void> token = { },
                   int selectedFrame = -1)
    {
        if (running || reviewVisible || (showingResult && backgroundJob && singleMode == single)) {
            if (!running)
                backgroundJob = false;
            bringForward();
            return;
        }
        showingResult = false;
        fitOnPreview = true;
        single = singleMode;
        setWindowTitle(single ? localized("Format Conversion") : localized("Batch Conversion"));
        userTarget = false;
        losslessOnly = false;
        lifetime = std::move(token);
        currentFrame = selectedFrame;
        ++thumbnailGeneration;
        thumbnails.clear();
        sourceList->clear();
        singleThumbnail->clear();
        defaultName = single ? QFileInfo(path).completeBaseName() + "-converted"
                             : QString("-converted");
        {
            const QSignalBlocker blocked(name);
            name->setText(defaultName);
        }
        chosenDirectory = path.isEmpty() || lifetime ? QString() : QFileInfo(path).absolutePath();
        showDirectory(chosenDirectory);
        if (!path.isEmpty())
            append({ path });
        else
            sourcesChanged();
        fitWindow();
        bringForward();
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
        layout()->invalidate();
        layout()->activate();
        const int defaultWidth = running || showingResult ? 470 : (single ? 510 : 830);
        const int height = running ? 175 : (showingResult ? (details->isChecked() ? 330 : 186)
                                                          : (single ? 355 : 500));
        resize(QSize(preserveWidth ? size().width() : defaultWidth, height)
                       .expandedTo(layout()->totalMinimumSize()));
    }

    QString editorTitle() const
    {
        return single ? localized("Format Conversion") : localized("Batch Conversion");
    }

    void showDirectory(const QString &path)
    {
        directory->setPlaceholderText(localized("Choose an output folder."));
        const auto *source = single ? sourceList->topLevelItem(0) : nullptr;
        const bool besideSource = source && !path.isEmpty()
                && path == QFileInfo(source->data(NameColumn, Qt::UserRole).toString()).absolutePath();
        directory->setText(besideSource ? localized("Same as source") : folderName(path));
        directory->setToolTip(path.toHtmlEscaped());
        directory->setAccessibleDescription(path);
        directory->setCursorPosition(0);
    }

    void requestThumbnail(const QString &path)
    {
        const auto generation = thumbnailGeneration;
        const int edge = (single ? 54 : 24) * 2;
        thumbnails.start([this, path, generation, edge] {
            if (!QVCocoaFunctions::thumbnailMayReadContent(path))
                return;
            bool fallback = false;
            bool limited = false;
            const auto image = QVCocoaFunctions::readThumbnail(
                    path, edge, QFileInfo(path).size(), fallback, limited);
            if (image.isNull())
                return;
            QMetaObject::invokeMethod(this, [this, path, generation, image] {
                if (generation != thumbnailGeneration)
                    return;
                auto pixmap = QPixmap::fromImage(image);
                pixmap.setDevicePixelRatio(2);
                if (single) {
                    singleThumbnail->setPixmap(pixmap);
                    return;
                }
                for (int row = 0; row < sourceList->topLevelItemCount(); ++row) {
                    auto *item = sourceList->topLevelItem(row);
                    if (item->data(NameColumn, Qt::UserRole).toString() == path)
                        item->setIcon(ThumbnailColumn, QIcon(pixmap));
                }
            }, Qt::QueuedConnection);
        });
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
                    reference, { { "sizeMode", "custom" },
                                 { widthDrives ? "width" : "height", *value } }, false);
            return size.isEmpty() ? QString()
                                  : dimensionText(widthDrives ? size.height() : size.width(),
                                                  previousUnit);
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
            const int end = sequence == "split" || sequence == "preserve" ? sizes.size() : first + 1;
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
        if (chosenDirectory.isEmpty())
            showDirectory({ });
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

    void append(const QStringList &paths)
    {
        for (const auto &path : paths) {
            if (!QFileInfo(path).isFile() || sourceList->topLevelItemCount() >= 500)
                continue;
            auto *item = new QTreeWidgetItem(sourceList);
            item->setText(NameColumn, QFileInfo(path).fileName());
            item->setTextAlignment(NameColumn, Qt::AlignLeft | Qt::AlignVCenter);
            item->setData(NameColumn, Qt::UserRole, path);
            item->setToolTip(NameColumn, path.toHtmlEscaped());
            const auto defaultIcon = style()->standardIcon(QStyle::SP_FileIcon);
            item->setIcon(ThumbnailColumn, defaultIcon);
            if (single) {
                singleThumbnail->setPixmap(defaultIcon.pixmap(36));
                setShortText(sourceTitle, QFileInfo(path).fileName(), 400);
                sourceMetadata->setText(QFileInfo(path).suffix().toUpper());
                showDirectory(chosenDirectory);
            }
            requestThumbnail(path);
        }
        sourcesChanged();
    }

    void changed()
    {
        ++revision;
        probeCancelled = true;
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
                item->setToolTip(NameColumn, item->data(NameColumn, Qt::UserRole).toString().toHtmlEscaped());
            }
        }
        if (invalidCustomDimensions()) {
            const char *error = previousUnit == "px"
                    ? "Enter a positive whole number of pixels, or leave it blank for Auto."
                    : "Enter a positive size, or leave it blank for Auto.";
            summary->setText(localized(error));
        } else if (sourceList->topLevelItemCount() && !running) {
            summary->setText(localized("Inspecting sources…"));
            autoPreview.start();
        } else {
            summary->setText(localized("Choose image files to convert."));
        }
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
                 { "limitEnlarge", !single && noEnlarge->isChecked() },
                 { "lock", size != "custom" || lock->isChecked() },
                 { "quality", quality->value() },
                 { "currentFrame", currentFrame } };
    }

    void startPreview()
    {
        if (running || showingResult || probing || !sourceList->topLevelItemCount()
            || invalidCustomDimensions())
            return;
        probing = true;
        probeRevision = revision;
        probeCancelled = false;
        namesOnlyPreview = !single && plan.value("options").isObject();
        if (namesOnlyPreview) {
            const auto validatedGeometry = plan;
            const auto suffix = batchSuffix();
            preview.setFuture(QtConcurrent::run(&pool, [this, validatedGeometry, suffix] {
                return ImageConversion::replanBatchNames(validatedGeometry, suffix, probeCancelled);
            }));
        } else {
            const auto draft = request();
            const auto token = lifetime;
            preview.setFuture(QtConcurrent::run(&pool, [this, draft, token] {
                return ImageConversion::preflight(draft, probeCancelled);
            }));
        }
    }

    void finishPreview()
    {
        probing = false;
        if (running || showingResult)
            return;
        if (revision != probeRevision) {
            if (!autoPreview.isActive())
                startPreview();
            return;
        }
        const auto incoming = preview.result();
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
                    metadata += localized(" · %1 × %2 px").arg(size.at(0).toInt()).arg(size.at(1).toInt());
                }
                if (item.value("alpha").toBool() && (format == "png" || format == "tiff" || format == "webp"))
                    metadata += localized(" · Transparency preserved");
                sourceMetadata->setText(metadata);
            }
            if (dimensions.isEmpty() || (item.contains("error") && item.value("error") != "output-name")) {
                const auto reason = item.contains("error")
                        ? errorLabel(item.value("error").toString(), format)
                        : localized("Excluded or duplicate");
                row->setText(SizeColumn, localized("Excluded"));
                row->setToolTip(NameColumn, (path + '\n' + reason).toHtmlEscaped());
                continue;
            }
            const auto size = dimensions.first().toArray();
            const auto bytes = locale.formattedDataSize(qRound64(item.value("estimatedBytes").toDouble()), 1);
            row->setText(SizeColumn, localized("%1 × %2").arg(size.at(0).toInt()).arg(size.at(1).toInt()));
            row->setText(EstimateColumn, bytes);
            row->setToolTip(NameColumn, path.toHtmlEscaped());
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
        losslessOnly = true;
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            if (item.contains("error") && (single || item.value("error") != "output-name")) {
                if (single)
                    impacts.append(errorLabel(item.value("error").toString(), format));
                continue;
            }
            hasGeometry = true;
            totalBytes += qRound64(item.value("estimatedBytes").toDouble());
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
            const bool customSize = sizeMode->currentData() != "original" && !sizes.isEmpty();
            QString output;
            if (customSize) {
                const auto size = sizes.first().toArray();
                output = localized("%1 × %2").arg(size.at(0).toInt()).arg(size.at(1).toInt());
            } else if (conflicts && !outputs.isEmpty()) {
                output = outputs.first().toString();
            }
            setShortText(example, localized("Output: %1").arg(output), 438);
            example->setVisible(!output.isEmpty());
        }
        if (plan.contains("error"))
            summary->setText(errorLabel(plan.value("error").toString(), format));
        else if (current && invalidBatchNames())
            summary->setText(localized("Some output names are invalid. Edit the file name suffix."));
        else if (totalBytes > 0)
            summary->setText(localized("Estimated %1").arg(QLocale().formattedDataSize(totalBytes, 1)));
        else
            summary->setText(localized("No files are ready to convert."));
        updateControls();
        if (fitOnPreview && isVisible()) {
            fitOnPreview = false;
            windowFit.start(0);
        }
        if (!current && plan.value("options").isObject())
            autoPreview.start();
    }

    void updateControls()
    {
        const QString format = target->currentData().toString();
        const auto mode = sizeMode->currentData().toString();
        const bool options = !running && !showingResult;
        const bool webp = format == "webp";
        const bool custom = mode == "custom";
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
        noEnlarge->setVisible(!single);
        {
            const QSignalBlocker hold(noEnlarge);
            noEnlarge->setChecked(limitEnlargement.value_or(!custom));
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
        queueTitle->setText(localized("Source Images (%1)").arg(sources));
        dropHint->setVisible(sources == 0);
        editor->setVisible(options);
        progressPage->setVisible(running);
        resultPage->setVisible(showingResult);
        resultList->setVisible(showingResult && details->isChecked());
        summary->setVisible(options);
        const int outputs = plan.value("outputCount").toInt();
        convert->setVisible(options);
        convert->setText(!single && outputs > 0 ? localized("Convert %1 Images").arg(outputs)
                                               : localized("Convert"));
        convert->setEnabled(options && canConvert());
        convert->setDefault(options);
        close->setText(running ? localized("Hide") : (showingResult ? localized("Done")
                                                                  : localized("Cancel")));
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
        open->setVisible(showingResult && present && (records.size() == 1 || details->isChecked()));
        reveal->setVisible(showingResult && savedOutputs > 0);
    }

    bool canConvert() const
    {
        return !plan.contains("error") && plan.value("outputCount").toInt() > 0
                && namesCurrent() && !invalidBatchNames();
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
            setShortText(destination, localized("%1 · %2 files · %3")
                                              .arg(format.toUpper()).arg(total).arg(folderName(folder)), 322);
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
            auto *cancelReview = buttons->addButton(localized("Cancel"), QDialogButtonBox::RejectRole);
            auto *confirmReview = buttons->addButton(localized("Continue Conversion"), QDialogButtonBox::AcceptRole);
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
        autoPreview.stop();
        probeCancelled = true;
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
        job.setFuture(QtConcurrent::run(&pool, [this, task, token] {
            return ImageConversion::execute(task, cancelled,
                    [this](int completed, int total, const QString &source) {
                QMetaObject::invokeMethod(this, [this, completed, total, source] {
                    if (running)
                        showProgress(completed, total, source);
                }, Qt::QueuedConnection);
            });
        }));
    }

    void showProgress(int completed, int total, const QString &source)
    {
        progress->setRange(0, qMax(1, total));
        progress->setValue(completed);
        const int percentComplete = total ? completed * 100 / total : 0;
        progressCount->setText(localized("%1 of %2 processed · %3%")
                                       .arg(completed).arg(total).arg(percentComplete));
        if (!source.isEmpty())
            setShortText(progressSource, localized("Processing %1").arg(QFileInfo(source).fileName()), 415);
        else
            setShortText(progressSource, completed > 0 ? localized("Finishing conversion…")
                                                      : localized("Preparing files…"), 415);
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
        for (const auto &entry : records) {
            const auto row = entry.toObject();
            const auto status = row.value("status").toString();
            const auto error = row.value("error").toString();
            const bool saved = status == "published" || status == "sync";
            QString label = row.value("name").toString();
            if (status != "published")
                label += " — " + statusLabel(status);
            if (!error.isEmpty())
                label += " · " + errorLabel(error, format);
            auto *item = new QListWidgetItem(label);
            if (error.isEmpty())
                resultList->addItem(item);
            else
                resultList->insertItem(failed + review, item);
            item->setToolTip(label.toHtmlEscaped());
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
        for (const auto &entry : plan.value("items").toArray()) {
            const auto item = entry.toObject();
            if (!item.contains("error"))
                continue;
            const auto source = QFileInfo(item.value("source").toString()).fileName();
            const auto reason = errorLabel(item.value("error").toString(), format);
            auto *row = new QListWidgetItem(source + " — " + localized("Excluded") + " · " + reason,
                                            resultList);
            row->setToolTip(row->text().toHtmlEscaped());
            ++skipped;
        }
        const bool needsAttention = !taskError.isEmpty() || failed || review || sync || destinationError;
        const QString headline = needsAttention ? localized("Conversion Needs Attention")
                                 : stopped ? localized("Conversion Cancelled")
                                           : localized("Conversion Complete");
        resultTitle->setText(headline);
        setWindowTitle(localized("Conversion Results"));
        QStringList counts{ localized("Saved %1").arg(savedOutputs),
                            localized("Failed %1").arg(failed),
                            localized("Skipped %1").arg(skipped) };
        if (stopped)
            counts.append(localized("Cancelled %1").arg(stopped));
        if (review)
            counts.append(localized("Needs review %1").arg(review));
        if (sync)
            counts.append(localized("Sync pending %1").arg(sync));
        const auto resultCounts = counts.join(QStringLiteral("  ·  "));
        resultStats->setText(taskError.isEmpty() ? resultCounts
                             : errorLabel(taskError, format) + '\n' + resultCounts);
        const auto folder = plan.value("directory").toString();
        setShortText(resultLocation, localized("%1 · %2").arg(folderName(folder), format.toUpper()), 415);
        resultLocation->setToolTip(folder.toHtmlEscaped());
        resultLocation->setVisible(!folder.isEmpty());
        details->setText(localized("Conversion Details (%1)").arg(resultList->count()));
        details->setVisible(resultList->count() > 0);
        resultList->setCurrentItem(needsAttention && resultList->count() ? resultList->item(0) : firstSaved);
        {
            const QSignalBlocker blocked(details);
            details->setChecked(needsAttention && !records.isEmpty());
            details->setArrowType(details->isChecked() ? Qt::DownArrow : Qt::RightArrow);
        }
        if (savedOutputs)
            qvApp->invalidateFolderListings();
        updateControls();
        fitWindow();
        if (exitDecision) {
            auto continuation = std::move(exitDecision);
            exitDecision = { };
            continuation(true);
        }
    }

    QWidget *editor, *queue, *singleSource, *customFields, *aspectFields, *qualityFields;
    QWidget *progressPage, *resultPage;
    QTreeWidget *sourceList;
    QListWidget *resultList;
    QComboBox *target, *sizeMode, *unit;
    QSpinBox *percent, *quality;
    QSlider *qualitySlider;
    QCheckBox *lock, *noEnlarge;
    QLineEdit *directory, *name, *width, *height;
    QPushButton *add, *remove, *convert, *cancel, *close, *open, *reveal, *retry, *reset, *changeDestination;
    QLabel *summary, *nameLabel, *resolutionLabel, *widthLabel, *heightLabel, *qualityLabel, *percentLabel;
    QLabel *queueTitle, *dropHint, *singleThumbnail, *sourceTitle, *sourceMetadata, *extension;
    QLabel *example, *inlineInformation, *progressTitle, *progressSource, *progressCount;
    QLabel *resultTitle, *resultStats, *resultLocation;
    QToolButton *details;
    QProgressBar *progress;
    QTimer autoPreview, windowFit;
    QThreadPool pool, thumbnails;
    QFutureWatcher<QJsonObject> preview, job;
    QJsonObject plan;
    QJsonArray records;
    QHash<QString, int> qualityByFormat;
    std::shared_ptr<void> lifetime;
    std::atomic_bool cancelled{ false }, probeCancelled{ false };
    std::function<void(bool)> exitDecision;
    QPointer<QDialog> exitPrompt;
    QSize reference;
    QString chosenDirectory, defaultName;
    QString previousUnit = "px";
    bool widthDrives = true;
    bool mixedRatios = false;
    std::optional<bool> limitEnlargement;
    bool losslessOnly = false;
    quint64 revision = 0, probeRevision = 0, thumbnailGeneration = 0;
    int savedOutputs = 0;
    bool reviewVisible = false, destinationError = false, backgroundJob = false;
    bool namesOnlyPreview = false, fitOnPreview = false;
    int currentFrame = -1;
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
                                  int currentFrame)
{
    if (!path.isEmpty())
        ensurePanel().configure(true, path, std::move(lifetime), currentFrame);
}

void ConversionDialog::showBatch()
{
    ensurePanel().configure(false);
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
