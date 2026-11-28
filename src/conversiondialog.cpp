#include "conversiondialog.h"
#include "imageconversion.h"
#include "nativedialogs.h"
#include "qvapplication.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QMimeData>
#include <QProgressBar>
#include <QRegularExpression>
#include <QProcess>
#include <QSignalBlocker>
#include <QPushButton>
#include <QSpinBox>
#include <QSlider>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <cmath>
#include <optional>

namespace {
QString localized(const char *message)
{
    return QCoreApplication::translate("ConversionDialog", message);
}

QString impactLabel(const QString &code)
{
    if (code == "flatten")
        return localized("Transparent pixels are composited on the selected background.");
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
    if (code == "dimension-limit") {
        const QLocale locale;
        return localized("The output exceeds a size limit. Maximum: %1 px per side and %2 pixels.")
                .arg(locale.toString(ImageConversion::sideLimit(target)),
                     locale.toString(ImageConversion::MaxPixels));
    }
    if (code == "source-dimensions" || code == "memory-budget")
        return localized("The image exceeds a conversion limit. Adjust the size or format.");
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

class Panel : public QDialog
{
public:
    Panel()
    {
        setObjectName("formatConversion");
        setAttribute(Qt::WA_QuitOnClose, true);
        setWindowFlag(Qt::WindowContextHelpButtonHint, false);
        setWindowTitle(localized("Format Conversion"));
        resize(700, 570);
        NativeDialogs::applyTheme(this);
        setAcceptDrops(true);
        pool.setMaxThreadCount(1);
        auto *layout = new QVBoxLayout(this);
        editor = new QWidget(this);
        auto *editorLayout = new QVBoxLayout(editor);
        editorLayout->setContentsMargins(0, 0, 0, 0);
        sourceList = new QListWidget(editor);
        sourceList->setAccessibleName(localized("Source files"));
        sourceList->setSelectionMode(QAbstractItemView::ExtendedSelection);
        sourceList->setObjectName("conversionSources");
        constrainListHeight(sourceList);
        editorLayout->addWidget(sourceList);

        auto *sourceButtons = new QHBoxLayout;
        add = new QPushButton(localized("Add Files…"), editor);
        remove = new QPushButton(localized("Remove Selected"), editor);
        sourceButtons->addWidget(add);
        sourceButtons->addWidget(remove);
        sourceButtons->addStretch();
        editorLayout->addLayout(sourceButtons);

        auto *form = new QFormLayout;
        form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        target = new QComboBox(editor);
        target->setObjectName("conversionFormat");
        for (const auto &format : ImageConversion::formats())
            target->addItem(format.toUpper(), format);
        target->setCurrentIndex(target->findData("png"));
        form->addRow(localized("Format"), target);

        auto *sizeRow = new QHBoxLayout;
        sizeMode = new QComboBox(editor);
        sizeMode->setObjectName("conversionSize");
        sizeMode->addItem(localized("Original size"), "original");
        sizeMode->addItem(localized("Percentage"), "percent");
        sizeMode->addItem(localized("Custom"), "custom");
        percent = spin(1, 1000, 100, localized("Scale percentage"), editor);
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
        sizeRow->addWidget(sizeMode);
        sizeRow->addWidget(percent);
        sizeRow->addWidget(widthLabel);
        sizeRow->addWidget(width);
        sizeRow->addWidget(heightLabel);
        sizeRow->addWidget(height);
        sizeRow->addWidget(unit);
        sizeRow->addWidget(resolution);
        form->addRow(localized("Size"), sizeRow);

        auto *sizeOptions = new QHBoxLayout;
        lock = new QCheckBox(localized("Lock aspect ratio"), editor);
        lock->setObjectName("conversionLockAspectRatio");
        reset = new QPushButton(localized("Reset"), editor);
        reset->setObjectName("conversionResetSize");
        noEnlarge = new QCheckBox(localized("Limit enlargement"), editor);
        noEnlarge->setObjectName("conversionLimitEnlargement");
        lock->setChecked(true);
        sizeOptions->addWidget(lock);
        sizeOptions->addWidget(noEnlarge);
        sizeOptions->addWidget(reset);
        sizeOptions->addStretch();
        form->addRow(QString(), sizeOptions);
        quality = spin(1, 100, 90, localized("Image quality"), editor);
        quality->setObjectName("conversionQuality");
        auto *qualityRow = new QHBoxLayout;
        qualitySlider = new QSlider(Qt::Horizontal, editor);
        qualitySlider->setRange(1, 100);
        qualitySlider->setValue(quality->value());
        qualitySlider->setAccessibleName(localized("Image quality"));
        qualityRow->addWidget(qualitySlider, 1);
        qualityRow->addWidget(quality);
        form->addRow(localized("Quality"), qualityRow);

        auto *directoryRow = new QHBoxLayout;
        directory = new QLineEdit(editor);
        directory->setObjectName("conversionDirectory");
        directory->setReadOnly(true);
        auto *browse = new QPushButton(localized("Choose…"), editor);
        browse->setObjectName("conversionChooseDirectory");
        directoryRow->addWidget(directory, 1);
        directoryRow->addWidget(browse);
        auto *directoryLabel = new QLabel(localized("Save to"), editor);
        directoryLabel->setObjectName("conversionSaveToLabel");
        directoryLabel->setBuddy(directory);
        form->addRow(directoryLabel, directoryRow);
        name = new QLineEdit(editor);
        name->setObjectName("conversionName");
        nameLabel = new QLabel(localized("File Name"), editor);
        nameLabel->setObjectName("conversionNameLabel");
        nameLabel->setBuddy(name);
        const int nameWidth = nameLabel->sizeHint().width();
        nameLabel->setText(localized("File Name Suffix"));
        nameLabel->setMinimumWidth(qMax(nameWidth, nameLabel->sizeHint().width()));
        form->addRow(nameLabel, name);
        editorLayout->addLayout(form);
        layout->addWidget(editor);

        resultList = new QListWidget(this);
        resultList->setAccessibleName(localized("Conversion results"));
        resultList->setObjectName("conversionResults");
        constrainListHeight(resultList);
        layout->addWidget(resultList);
        resultList->hide();
        summary = new QLabel(this);
        summary->setWordWrap(true);
        summary->setTextFormat(Qt::PlainText);
        layout->addWidget(summary);
        progress = new QProgressBar(this);
        progress->hide();
        layout->addWidget(progress);

        auto *commands = new QHBoxLayout;
        open = new QPushButton(localized("Open Output"), this);
        reveal = new QPushButton(localized("Show in Finder"), this);
        retry = new QPushButton(localized("Retry Remaining"), this);
        commands->addWidget(open);
        commands->addWidget(reveal);
        commands->addWidget(retry);
        commands->addStretch();
        cancel = new QPushButton(localized("Cancel Task"), this);
        auto *close = new QPushButton(localized("Close"), this);
        convert = new QPushButton(localized("Convert…"), this);
        convert->setObjectName("submitConversion");
        convert->setDefault(true);
        commands->addWidget(cancel);
        commands->addWidget(close);
        commands->addWidget(convert);
        layout->addLayout(commands);

        autoPreview.setSingleShot(true);
        autoPreview.setInterval(180);
        connect(&autoPreview, &QTimer::timeout, this, [this] { startPreview(); });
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
        connect(browse, &QPushButton::clicked, this, [this] { chooseDirectory(); });
        connect(sizeMode, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [this] { changed(); });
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
        connect(name, &QLineEdit::textChanged, this, [this] { changed(); });
        connect(convert, &QPushButton::clicked, this, [this] { confirm(); });
        connect(close, &QPushButton::clicked, this, &QDialog::reject);
        connect(cancel, &QPushButton::clicked, this, [this] {
            cancelled = true;
            cancel->setEnabled(false);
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
            if (auto *item = resultList->currentItem()) {
                const QString path = item->data(Qt::UserRole).toString();
                if (ImageConversion::accessibleOutput(path,
                                                      item->data(Qt::UserRole + 1).toString()))
                    QProcess::startDetached("/usr/bin/open", { "-R", path });
            }
        });
        connect(retry, &QPushButton::clicked, this, [this] { retryJob(); });
        connect(resultList, &QListWidget::currentItemChanged, this, [this](auto *item) {
            const bool present = item && !item->data(Qt::UserRole).toString().isEmpty();
            open->setEnabled(present);
            reveal->setEnabled(present);
        });
        updateControls();
    }

    ~Panel() override
    {
        cancelled = true;
        probeCancelled = true;
        pool.waitForDone();
    }

    void configure(bool singleMode, const QString &path = { }, std::shared_ptr<void> token = { },
                   int selectedFrame = -1)
    {
        bringForward();
        if (running)
            return;
        showingResult = false;
        single = singleMode;
        setWindowTitle(single ? localized("Format Conversion") : localized("Batch Conversion"));
        userTarget = false;
        losslessOnly = false;
        lifetime = std::move(token);
        currentFrame = selectedFrame;
        sourceList->clear();
        name->clear();
        chosenDirectory = path.isEmpty() || lifetime ? QString() : QFileInfo(path).absolutePath();
        directory->setText(chosenDirectory);
        directory->setPlaceholderText(localized("Choose an output folder."));
        name->setPlaceholderText(single ? QString() : QString("-converted"));
        if (!path.isEmpty())
            append({ path });
        else
            sourcesChanged();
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

    static void constrainListHeight(QListWidget *list)
    {
        list->setFixedHeight(200);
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
            directory->clear();
        changed();
    }

    void chooseDirectory()
    {
        QString initial = directory->text();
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
            directory->setText(path);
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
        const QSize unitReference = sourceList->count() == 1 ? reference : QSize();
        convert(width, unitReference.width());
        convert(height, unitReference.height());
        previousUnit = next;
        changed();
    }

    void append(const QStringList &paths)
    {
        for (const auto &path : paths) {
            if (!QFileInfo(path).isFile() || sourceList->count() >= 500)
                continue;
            auto *item = new QListWidgetItem(QFileInfo(path).fileName(), sourceList);
            item->setData(Qt::UserRole, path);
        }
        sourcesChanged();
    }

    void changed()
    {
        ++revision;
        probeCancelled = true;
        losslessOnly = false;
        plan = { };
        updateDimensionPlaceholders();
        updateControls();
        autoPreview.stop();
        if (invalidCustomDimensions()) {
            for (int i = 0; i < sourceList->count(); ++i) {
                auto *item = sourceList->item(i);
                item->setText(QFileInfo(item->data(Qt::UserRole).toString()).fileName());
            }
            const char *error = previousUnit == "px"
                    ? "Enter a positive whole number of pixels, or leave it blank for Auto."
                    : "Enter a positive size, or leave it blank for Auto.";
            summary->setText(localized(error));
        } else if (sourceList->count() && !running) {
            summary->setText(localized("Inspecting sources…"));
            autoPreview.start();
        } else {
            summary->setText(localized("Choose image files to convert."));
        }
    }

    QJsonObject request() const
    {
        QJsonArray sources;
        for (int i = 0; i < sourceList->count(); ++i)
            sources.append(sourceList->item(i)->data(Qt::UserRole).toString());
        const QString size = sizeMode->currentData().toString();
        const QString format = target->currentData().toString();
        return { { "sources", sources },
                 { "directory", chosenDirectory },
                 { "target", format },
                 { "batch", !single },
                 { "standardDefaults", true },
                 { "name", single ? name->text() : QString() },
                 { "suffix",
                   single || name->text().isEmpty() ? QString("-converted") : name->text() },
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
        if (running || probing || !sourceList->count() || invalidCustomDimensions())
            return;
        probing = true;
        probeRevision = revision;
        probeCancelled = false;
        const auto draft = request();
        const auto token = lifetime;
        preview.setFuture(QtConcurrent::run(&pool, [this, draft, token] {
            return ImageConversion::preflight(draft, probeCancelled);
        }));
    }

    void finishPreview()
    {
        probing = false;
        if (revision != probeRevision) {
            if (!autoPreview.isActive())
                startPreview();
            return;
        }
        plan = preview.result();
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
            directory->setText(plan.value("directory").toString());
        losslessOnly = plan.value("outputCount").toInt() > 0;
        QHash<QString, QJsonObject> bySource;
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            bySource.insert(item.value("source").toString(), item);
        }
        for (int i = 0; i < sourceList->count(); ++i) {
            auto *row = sourceList->item(i);
            const auto path = row->data(Qt::UserRole).toString();
            const auto item = bySource.take(path);
            const QString source = QFileInfo(path).fileName();
            if (item.contains("error")) {
                row->setText(source + " — " + errorLabel(item.value("error").toString(), format));
                continue;
            }
            const auto dimensions = item.value("dimensions").toArray();
            const auto outputs = item.value("outputs").toArray();
            if (dimensions.isEmpty() || outputs.isEmpty()) {
                row->setText(source + " — " + localized("Excluded or duplicate"));
                continue;
            }
            const auto size = dimensions.first().toArray();
            const int conflicts = item.value("conflicts").toInt();
            const auto bytes = qRound64(item.value("estimatedBytes").toDouble());
            const QLocale locale;
            const auto estimate = localized("Estimated %1").arg(locale.formattedDataSize(bytes, 1));
            QString description = localized("%1 — %2 × %3 · %4 · %5")
                                          .arg(source)
                                          .arg(size.at(0).toInt())
                                          .arg(size.at(1).toInt())
                                          .arg(estimate, outputs.first().toString());
            losslessOnly &= item.value("lossless").toBool();
            if (conflicts)
                description += " · " + localized("%1 possible name conflict(s)").arg(conflicts);
            row->setText(description);
        }
        summary->setText(plan.contains("error")
                                 ? errorLabel(plan.value("error").toString(), format)
                                 : (single ? localized("Ready to convert.")
                                           : localized("Files ready to convert: %1")
                                                     .arg(plan.value("outputCount").toInt())));
        updateControls();
    }

    void updateControls()
    {
        const QString format = target->currentData().toString();
        const auto mode = sizeMode->currentData().toString();
        const bool options = !running && !showingResult;
        const bool webp = format == "webp";
        const bool custom = mode == "custom";
        const auto unitId = unit->currentData().toString();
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
        const auto label = single ? localized("File Name") : localized("File Name Suffix");
        nameLabel->setText(label);
        name->setAccessibleName(label);
        quality->setEnabled(format == "jpg" || (webp && !losslessOnly));
        qualitySlider->setEnabled(quality->isEnabled());
        add->setVisible(!single);
        remove->setVisible(!single);
        editor->setVisible(options);
        resultList->setVisible(showingResult);
        convert->setVisible(options);
        convert->setEnabled(options && !plan.contains("error")
                            && plan.value("outputCount").toInt() > 0);
        progress->setVisible(running);
        cancel->setVisible(running);
        cancel->setEnabled(!cancelled);
        open->setVisible(showingResult);
        reveal->setVisible(showingResult);
        retry->setVisible(showingResult && retryable);
    }

    void confirm()
    {
        if (running || plan.contains("error") || plan.value("outputCount").toInt() < 1)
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
            for (const auto &code : codes)
                impacts.append(file + " — " + impactLabel(code.toString()));
        }
        if (!impacts.isEmpty() || !excluded.isEmpty()) {
            const int total = plan.value("outputCount").toInt();
            const auto folder = plan.value("directory").toString();
            const auto message = total == 1
                    ? localized("Save to %1?").arg(folder)
                    : localized("Save %1 files to %2?").arg(total).arg(folder);
            QString detail = impacts.join('\n');
            if (!excluded.isEmpty())
                detail += "\n" + localized("%1 source(s) will be excluded.").arg(excluded.size())
                        + "\n" + localized("Excluded files:") + "\n" + excluded.join('\n');
            QDialog review(this);
            review.setWindowTitle(localized("Confirm Format Conversion"));
            review.resize(530, 340);
            auto *layout = new QVBoxLayout(&review);
            auto *title = new QLabel(message, &review);
            title->setTextFormat(Qt::PlainText);
            title->setWordWrap(true);
            layout->addWidget(title);
            auto *details = new QPlainTextEdit(detail, &review);
            details->setReadOnly(true);
            layout->addWidget(details);
            auto *buttons =
                    new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &review);
            buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
            connect(buttons, &QDialogButtonBox::accepted, &review, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &review, &QDialog::reject);
            layout->addWidget(buttons);
            NativeDialogs::applyTheme(&review);
            if (review.exec() != QDialog::Accepted)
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
        cancelled = false;
        running = true;
        showingResult = false;
        heldQuit = qvApp->quitOnLastWindowClosed();
        qvApp->setQuitOnLastWindowClosed(false);
        progress->setRange(0, plan.value("items").toArray().size());
        progress->setValue(0);
        summary->setText(localized("Converting images…"));
        updateControls();
        const auto task = plan;
        const auto token = lifetime;
        job.setFuture(QtConcurrent::run(&pool, [this, task, token] {
            return ImageConversion::execute(task, cancelled, [this](int completed, int total) {
                QMetaObject::invokeMethod(
                        this,
                        [this, completed, total] {
                            if (running) {
                                progress->setMaximum(total);
                                progress->setValue(completed);
                            }
                        },
                        Qt::QueuedConnection);
            });
        }));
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
        int saved = 0;
        retryable = false;
        for (const auto &entry : records) {
            const auto row = entry.toObject();
            const QString status = row.value("status").toString();
            QString title = row.value("name").toString() + " — " + statusLabel(status);
            if (row.contains("error"))
                title += " · " + errorLabel(row.value("error").toString(), format);
            auto *item = new QListWidgetItem(title, resultList);
            item->setData(Qt::UserRole, row.value("path").toString());
            item->setData(Qt::UserRole + 1, row.value("identity").toString());
            saved += status == "published" || status == "sync";
            retryable |= (status == "failed" && row.value("error") != "source-changed")
                    || status == "cancelled";
        }
        resultList->setCurrentRow(resultList->count() ? 0 : -1);
        summary->setText(result.contains("error")
                                 ? errorLabel(result.value("error").toString(), format)
                                 : localized("Saved files: %1").arg(saved));
        if (saved)
            qvApp->invalidateFolderListings();
        updateControls();
        if (exitDecision) {
            auto continuation = std::move(exitDecision);
            exitDecision = { };
            continuation(true);
        }
    }

    QWidget *editor;
    QListWidget *sourceList, *resultList;
    QComboBox *target, *sizeMode, *unit;
    QSpinBox *percent, *quality;
    QSlider *qualitySlider;
    QCheckBox *lock, *noEnlarge;
    QLineEdit *directory, *name, *width, *height;
    QPushButton *add, *remove, *convert, *cancel, *open, *reveal, *retry, *reset;
    QLabel *summary, *nameLabel, *resolutionLabel, *widthLabel, *heightLabel;
    QProgressBar *progress;
    QTimer autoPreview;
    QThreadPool pool;
    QFutureWatcher<QJsonObject> preview, job;
    QJsonObject plan;
    QJsonArray records;
    QHash<QString, int> qualityByFormat;
    std::shared_ptr<void> lifetime;
    std::atomic_bool cancelled{ false }, probeCancelled{ false };
    std::function<void(bool)> exitDecision;
    QPointer<QDialog> exitPrompt;
    QSize reference;
    QString chosenDirectory;
    QString previousUnit = "px";
    bool widthDrives = true;
    bool mixedRatios = false;
    std::optional<bool> limitEnlargement;
    bool losslessOnly = false;
    quint64 revision = 0, probeRevision = 0;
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
