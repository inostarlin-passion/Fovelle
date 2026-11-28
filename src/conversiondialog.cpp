#include "conversiondialog.h"
#include "imageconversion.h"
#include "nativedialogs.h"
#include "qvapplication.h"

#include <QCheckBox>
#include <QColorDialog>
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
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QMimeData>
#include <QProgressBar>
#include <QProcess>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QPushButton>
#include <QSpinBox>
#include <QSlider>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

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

QString errorLabel(const QString &code)
{
    if (code == "choose-sequence" || code == "sequence-unavailable")
        return localized("Choose the first frame or page, or separate files.");
    if (code == "source-changed")
        return localized("The source changed. Run the preview again.");
    if (code == "unsupported-source" || code == "apng-unavailable" || code == "hdr-unavailable")
        return localized("This source representation cannot be converted.");
    if (code == "dimension-limit" || code == "source-dimensions" || code == "memory-budget")
        return localized("The image exceeds a conversion limit. Adjust the size or format.");
    if (code.startsWith("destination"))
        return localized("The destination moved or is unavailable. Choose it again.");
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
        sourceList->setMinimumHeight(140);
        editorLayout->addWidget(sourceList);

        auto *sourceButtons = new QHBoxLayout;
        add = new QPushButton(localized("Add Files…"), editor);
        remove = new QPushButton(localized("Remove Selected"), editor);
        sourceButtons->addWidget(add);
        sourceButtons->addWidget(remove);
        sourceButtons->addStretch();
        editorLayout->addLayout(sourceButtons);

        auto *form = new QFormLayout;
        target = new QComboBox(editor);
        target->setObjectName("conversionFormat");
        for (const auto &format : ImageConversion::formats())
            target->addItem(format.toUpper(), format);
        target->setCurrentIndex(target->findData("png"));
        form->addRow(localized("Format"), target);

        auto *sizeRow = new QHBoxLayout;
        sizeMode = new QComboBox(editor);
        sizeMode->addItem(localized("Original size"), "original");
        sizeMode->addItem(localized("Percentage"), "percent");
        sizeMode->addItem(localized("Custom"), "custom");
        percent = spin(1, 1000, 100, localized("Scale percentage"), editor);
        percent->setSuffix("%");
        width = spin(0, ImageConversion::MaxSide, 0, localized("Width in pixels"), editor);
        height = spin(0, ImageConversion::MaxSide, 0, localized("Height in pixels"), editor);
        width->setSpecialValueText(localized("Auto width"));
        height->setSpecialValueText(localized("Auto height"));
        sizeRow->addWidget(sizeMode);
        sizeRow->addWidget(percent);
        sizeRow->addWidget(width);
        sizeRow->addWidget(height);
        form->addRow(localized("Size"), sizeRow);

        auto *sizeOptions = new QHBoxLayout;
        lock = new QCheckBox(localized("Lock aspect ratio"), editor);
        noEnlarge = new QCheckBox(localized("Limit enlargement"), editor);
        lock->setChecked(true);
        noEnlarge->setChecked(true);
        sizeOptions->addWidget(lock);
        sizeOptions->addWidget(noEnlarge);
        form->addRow(QString(), sizeOptions);
        quality = spin(1, 100, 90, localized("Image quality"), editor);
        auto *qualityRow = new QHBoxLayout;
        qualitySlider = new QSlider(Qt::Horizontal, editor);
        qualitySlider->setRange(1, 100);
        qualitySlider->setValue(quality->value());
        qualitySlider->setAccessibleName(localized("Image quality"));
        qualityRow->addWidget(qualitySlider, 1);
        qualityRow->addWidget(quality);
        form->addRow(localized("Quality"), qualityRow);

        auto *chooseDirectory = new QHBoxLayout;
        directory = new QLineEdit(editor);
        directory->setReadOnly(true);
        auto *browse = new QPushButton(localized("Choose…"), editor);
        chooseDirectory->addWidget(directory, 1);
        chooseDirectory->addWidget(browse);
        form->addRow(localized("Save to"), chooseDirectory);
        name = new QLineEdit(editor);
        form->addRow(localized("Name or batch suffix"), name);
        editorLayout->addLayout(form);

        auto *details = new QGroupBox(localized("Advanced Options"), editor);
        details->setCheckable(true);
        details->setChecked(false);
        auto *advanced = new QWidget(details);
        auto *advancedLayout = new QVBoxLayout(details);
        advancedLayout->addWidget(advanced);
        auto *detailForm = new QFormLayout(advanced);
        advanced->hide();
        sequence = new QComboBox(details);
        sequence->addItem(localized("Preserve when supported"), "");
        sequence->addItem(localized("First frame or page"), "first");
        sequence->addItem(localized("Current frame"), "current");
        sequence->addItem(localized("Choose frame or page number"), "selected");
        sequence->addItem(localized("Separate files"), "split");
        frame = spin(1, ImageConversion::MaxFrames, 1, localized("Frame or page number"), details);
        detailForm->addRow(localized("Frames and pages"), sequence);
        detailForm->addRow(localized("Index"), frame);

        conflict = new QComboBox(details);
        conflict->addItem(localized("Add a number"), "number");
        conflict->addItem(localized("Skip"), "skip");
        conflict->addItem(localized("Pause for a new name"), "ask");
        detailForm->addRow(localized("Name conflicts"), conflict);
        compression = spin(0, 9, 6, localized("PNG compression"), details);
        detailForm->addRow(localized("PNG compression"), compression);
        method = spin(0, 6, 4, localized("WebP encoding effort"), details);
        detailForm->addRow(localized("WebP effort"), method);
        lossless = new QCheckBox(localized("Lossless WebP"), details);
        uncompressed = new QCheckBox(localized("Uncompressed TIFF"), details);
        detailForm->addRow(lossless);
        detailForm->addRow(uncompressed);
        depth = new QComboBox(details);
        depth->addItem(localized("Match source"), 0);
        depth->addItem(localized("8 bits"), 8);
        depth->addItem(localized("16 bits"), 16);
        detailForm->addRow(localized("Color depth"), depth);
        icc = new QCheckBox(localized("Preserve compatible ICC profile"), details);
        exif = new QCheckBox(localized("Preserve supported camera metadata"), details);
        gps = new QCheckBox(localized("Include GPS for this task"), details);
        icc->setChecked(true);
        exif->setChecked(true);
        detailForm->addRow(icc);
        detailForm->addRow(exif);
        detailForm->addRow(gps);
        auto *matte = new QPushButton(localized("Background Color…"), details);
        detailForm->addRow(matte);
        editorLayout->addWidget(details);
        layout->addWidget(editor);

        resultList = new QListWidget(this);
        resultList->setAccessibleName(localized("Conversion results"));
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
        rename = new QPushButton(localized("Rename Output…"), this);
        commands->addWidget(open);
        commands->addWidget(reveal);
        commands->addWidget(retry);
        commands->addWidget(rename);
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
            changed();
        });
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString selected = QFileDialog::getExistingDirectory(
                    this, localized("Choose Output Folder"), directory->text());
            if (!selected.isEmpty()) {
                directory->setText(selected);
                gps->setChecked(false);
                changed();
            }
        });
        connect(matte, &QPushButton::clicked, this, [this] {
            const QColor chosen =
                    QColorDialog::getColor(background, this, localized("Background Color"));
            if (chosen.isValid()) {
                background = chosen;
                changed();
            }
        });
        connect(details, &QGroupBox::toggled, advanced, &QWidget::setVisible);
        for (auto *combo : { target, sizeMode, conflict, sequence, depth }) {
            connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                    [this] { changed(); });
        }
        connect(target, qOverload<int>(&QComboBox::activated), this, [this] { userTarget = true; });
        connect(target, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            const QString format = target->currentData().toString();
            const QSignalBlocker blocker(quality);
            quality->setValue(qualityByFormat.value(format, format == "webp" ? 85 : 90));
            const QSignalBlocker sliderBlocker(qualitySlider);
            qualitySlider->setValue(quality->value());
        });
        connect(quality, qOverload<int>(&QSpinBox::valueChanged), this,
                [this](int value) { qualityByFormat[target->currentData().toString()] = value; });
        for (auto *control : { lock, noEnlarge, lossless, uncompressed, icc, exif, gps })
            connect(control, &QCheckBox::toggled, this, [this] { changed(); });
        for (auto *control : { percent, width, height, frame, quality, compression, method })
            connect(control, qOverload<int>(&QSpinBox::valueChanged), this, [this] { changed(); });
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
                                                      item->data(Qt::UserRole + 1).toString()))
                    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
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
        connect(rename, &QPushButton::clicked, this, [this] { renameResult(); });
        connect(resultList, &QListWidget::currentItemChanged, this, [this](auto *item) {
            const bool present = item && !item->data(Qt::UserRole).toString().isEmpty();
            open->setEnabled(present);
            reveal->setEnabled(present);
            rename->setEnabled(item && item->data(Qt::UserRole + 2).toBool());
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
        userTarget = false;
        lifetime = std::move(token);
        currentFrame = selectedFrame;
        sourceList->clear();
        gps->setChecked(false);
        name->clear();
        sequence->setCurrentIndex(0);
        directory->setText(path.isEmpty() || lifetime ? QString() : QFileInfo(path).absolutePath());
        if (!path.isEmpty())
            append({ path });
        else
            changed();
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

    void append(const QStringList &paths)
    {
        for (const auto &path : paths) {
            if (!QFileInfo(path).isFile() || sourceList->count() >= 500)
                continue;
            auto *item = new QListWidgetItem(QFileInfo(path).fileName(), sourceList);
            item->setData(Qt::UserRole, path);
        }
        changed();
    }

    void changed()
    {
        ++revision;
        probeCancelled = true;
        plan = { };
        updateControls();
        if (sourceList->count() && !running) {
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
        QString representation = sequence->currentData().toString();
        int index = frame->value() - 1;
        if (representation == "current") {
            representation = "selected";
            index = currentFrame;
        }
        return { { "sources", sources },
                 { "directory", directory->text() },
                 { "target", format },
                 { "name", single ? name->text() : QString() },
                 { "suffix",
                   single || name->text().isEmpty() ? QString("-converted") : name->text() },
                 { "width", size == "custom" ? width->value() : 0 },
                 { "height", size == "custom" ? height->value() : 0 },
                 { "percent", size == "percent" ? percent->value() : 100 },
                 { "limitEnlarge", noEnlarge->isChecked() },
                 { "lock", lock->isChecked() },
                 { "quality", quality->value() },
                 { "compression", compression->value() },
                 { "method", method->value() },
                 { "sequence", representation },
                 { "index", index },
                 { "conflict", conflict->currentData().toString() },
                 { "depth", depth->currentData().toInt() },
                 { "background", background.name() },
                 { "icc", icc->isChecked() },
                 { "exif", exif->isChecked() },
                 { "gps", gps->isEnabled() && gps->isChecked() },
                 { "lossless", lossless->isChecked() },
                 { "uncompressed", uncompressed->isChecked() } };
    }

    void startPreview()
    {
        if (running || probing || !sourceList->count())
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
            if (animation && recommended == "webp")
                lossless->setChecked(true);
            if (target->currentData().toString() != recommended) {
                target->setCurrentIndex(target->findData(recommended));
                return;
            }
            if (revision != probeRevision)
                return;
        }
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
                row->setText(source + " — " + errorLabel(item.value("error").toString()));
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
            QString description = localized("%1 — %2 × %3 · %4 output(s) · %5")
                                          .arg(source)
                                          .arg(size.at(0).toInt())
                                          .arg(size.at(1).toInt())
                                          .arg(outputs.size())
                                          .arg(outputs.first().toString());
            if (conflicts)
                description += " · " + localized("%1 possible name conflict(s)").arg(conflicts);
            row->setText(description);
        }
        summary->setText(plan.contains("error") ? errorLabel(plan.value("error").toString())
                                                : localized("%1 planned output(s).")
                                                          .arg(plan.value("outputCount").toInt()));
        updateControls();
    }

    void updateControls()
    {
        const QString format = target->currentData().toString();
        const auto mode = sizeMode->currentData().toString();
        const bool options = !running && !showingResult;
        const bool webp = format == "webp";
        percent->setVisible(mode == "percent");
        width->setVisible(mode == "custom");
        height->setVisible(mode == "custom");
        quality->setEnabled(format == "jpg" || (webp && !lossless->isChecked()));
        qualitySlider->setEnabled(quality->isEnabled());
        compression->setEnabled(format == "png");
        method->setEnabled(webp);
        lossless->setEnabled(webp);
        uncompressed->setEnabled(format == "tiff");
        depth->setEnabled(format == "png" || format == "tiff");
        gps->setEnabled(format == "png" || format == "jpg");
        exif->setEnabled(gps->isEnabled());
        icc->setEnabled(gps->isEnabled() || format == "tiff");
        frame->setEnabled(sequence->currentData().toString() == "selected");
        if (auto *model = qobject_cast<QStandardItemModel *>(sequence->model()))
            model->item(2)->setEnabled(single && currentFrame >= 0);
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
        rename->setVisible(showingResult);
    }

    void confirm()
    {
        if (running || plan.contains("error") || plan.value("outputCount").toInt() < 1)
            return;
        QStringList impacts;
        QStringList excluded;
        const auto items = plan.value("items").toArray();
        for (const auto &entry : items) {
            const auto item = entry.toObject();
            const QString file = QFileInfo(item.value("source").toString()).fileName();
            if (item.contains("error")) {
                excluded.append(file + " — " + errorLabel(item.value("error").toString()));
                continue;
            }
            const auto codes = item.value("impacts").toArray();
            for (const auto &code : codes)
                impacts.append(file + " — " + impactLabel(code.toString()));
        }
        if (!impacts.isEmpty() || !excluded.isEmpty()) {
            const auto message = localized("Write %1 output(s) to %2?")
                                         .arg(plan.value("outputCount").toInt())
                                         .arg(directory->text());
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

    void renameResult()
    {
        const int index = resultList->currentRow();
        if (index < 0 || index >= records.size())
            return;
        const auto result = records.at(index).toObject();
        if (result.value("error") != "name-conflict")
            return;
        bool accepted = false;
        const QString name = QInputDialog::getText(
                this, localized("Rename Output…"), localized("Name or batch suffix"),
                QLineEdit::Normal, result.value("name").toString(), &accepted);
        if (!accepted)
            return;
        if (!ImageConversion::renameOutput(plan, result.value("item").toInt(),
                                           result.value("output").toInt(), name)) {
            summary->setText(errorLabel("output-name"));
            return;
        }
        retryJob();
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
        int saved = 0;
        retryable = false;
        for (const auto &entry : records) {
            const auto row = entry.toObject();
            const QString status = row.value("status").toString();
            QString title = row.value("name").toString() + " — " + statusLabel(status);
            if (row.contains("error"))
                title += " · " + errorLabel(row.value("error").toString());
            auto *item = new QListWidgetItem(title, resultList);
            item->setData(Qt::UserRole, row.value("path").toString());
            item->setData(Qt::UserRole + 1, row.value("identity").toString());
            item->setData(Qt::UserRole + 2, row.value("error") == "name-conflict");
            saved += status == "published" || status == "sync";
            retryable |= (status == "failed" && row.value("error") != "source-changed")
                    || status == "cancelled";
        }
        resultList->setCurrentRow(resultList->count() ? 0 : -1);
        summary->setText(result.contains("error") ? errorLabel(result.value("error").toString())
                                                  : localized("%1 output(s) saved.").arg(saved));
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
    QComboBox *target, *sizeMode, *sequence, *conflict, *depth;
    QSpinBox *percent, *width, *height, *frame, *quality, *compression, *method;
    QSlider *qualitySlider;
    QCheckBox *lock, *noEnlarge, *lossless, *uncompressed, *icc, *exif, *gps;
    QLineEdit *directory, *name;
    QPushButton *add, *remove, *convert, *cancel, *open, *reveal, *retry, *rename;
    QLabel *summary;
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
    QColor background = Qt::white;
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

void ConversionDialog::showTasks()
{
    ensurePanel().bringForward();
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
