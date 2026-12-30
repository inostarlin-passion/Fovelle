namespace {
QJsonObject conversionRequest(const QDir &root, const QString &destination)
{
    QJsonArray sources;
    for (const QString &name : { QString("first.png"), QString("second.png") }) {
        auto path = root.filePath(name);
        QImage input(8, 6, QImage::Format_RGB32);
        input.fill(name == "first.png" ? Qt::red : Qt::blue);
        if (!input.save(path))
            return { };
        sources.append(path);
    }
    return { { "sources", sources },
             { "target", "png" },
             { "directory", destination },
             { "approved", true } };
}
} // namespace

void WindowBehaviorTests::testConversionCancellation()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QDir root(temporary.path());
    QVERIFY(root.mkdir("out"));
    const QString destination = root.filePath("out");
    auto request = conversionRequest(root, destination);
    QVERIFY(!request.isEmpty());
    std::atomic_bool cancel{ false };
    auto plan = ImageConversion::preflight(request, cancel);
    QVERIFY(!plan.contains("error"));
    auto first = ImageConversion::execute(plan, cancel,
                                          [&](int done, int total, const QString &) {
                                              if (done == 1 && total == 2)
                                                  cancel = true;
                                          })
                         .value("results")
                         .toArray();
    QCOMPARE(first.size(), 2);
    QCOMPARE(first.at(0).toObject().value("status").toString(), QString("published"));
    QCOMPARE(first.at(1).toObject().value("status").toString(), QString("cancelled"));
    QCOMPARE(QDir(destination).entryList(QDir::Files), QStringList{ "first-converted.png" });
    request.insert("published", QJsonObject{ { "0", QJsonArray{ 0 } } });
    plan.insert("options", request);
    cancel = false;
    const auto retry = ImageConversion::execute(plan, cancel).value("results").toArray();
    QCOMPARE(retry.size(), 1);
    QCOMPARE(retry.first().toObject().value("name").toString(), QString("second-converted.png"));
    QCOMPARE(QDir(destination).entryList(QDir::Files).size(), 2);
}

void WindowBehaviorTests::testConversionDestinationReplaced()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QDir root(temporary.path());
    QVERIFY(root.mkdir("out"));
    const QString destination = root.filePath("out");
    const auto request = conversionRequest(root, destination);
    QVERIFY(!request.isEmpty());
    const std::atomic_bool cancel{ false };
    const auto plan = ImageConversion::preflight(request, cancel);
    QVERIFY(!plan.contains("error"));
    bool replaced = false;
    auto result = ImageConversion::execute(plan, cancel,
                                           [&](int done, int total, const QString &) {
                                               if (done == 1 && total == 2)
                                                   replaced = root.rename("out", "moved")
                                                           && root.mkdir("out");
                                           })
                          .value("results")
                          .toArray();
    QVERIFY(replaced);
    QCOMPARE(result.size(), 2);
    QCOMPARE(result.at(0).toObject().value("status").toString(), QString("published"));
    QCOMPARE(result.at(1).toObject().value("status").toString(), QString("failed"));
    QCOMPARE(result.at(1).toObject().value("error").toString(), QString("destination-changed"));
    QCOMPARE(QDir(root.filePath("moved")).entryList(QDir::Files),
             QStringList{ "first-converted.png" });
    QVERIFY(QDir(destination).entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
}

void WindowBehaviorTests::testConversionMenu()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QDir root(temporary.path());
    const auto request = conversionRequest(root, temporary.path());
    QVERIFY(!request.isEmpty());
    const auto sources = request.value("sources").toArray();
    MainWindow window(nullptr, { }, true);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    auto &manager = qvApp->getActionManager();
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ActionManager::actionTriggered(manager.getAction("batchconvert"), &window);
    const auto findPanel = [] {
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == "formatConversion")
                return qobject_cast<QDialog *>(widget);
        }
        return static_cast<QDialog *>(nullptr);
    };
    QTRY_VERIFY(findPanel() && findPanel()->isVisible());
    auto *panel = findPanel();
    QTest::keyClick(panel, Qt::Key_Escape);
    QTRY_VERIFY(!panel->isVisible());

    window.openFile(sources.at(0).toString());
    QTRY_VERIFY(window.canConvertImage());
    ActionManager::actionTriggered(manager.getAction("convertformat"), &window);
    QTRY_VERIFY(panel->isVisible());
    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    auto *button = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(format && button);
    format->setCurrentIndex(format->findData("png"));
    QMetaObject::invokeMethod(format, "activated", Q_ARG(int, format->currentIndex()));
    QTRY_VERIFY(button->isEnabled());
    window.openFile(sources.at(1).toString());
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                 sources.at(1).toString());
    button->click();
    const QString path = root.filePath("first-converted.png");
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path), 8000);
    QCOMPARE(QImage(path).pixelColor(0, 0), QColor(Qt::red));
    QTest::keyClick(panel, Qt::Key_Escape);
    QTRY_VERIFY(!panel->isVisible());
    QVERIFY(!manager.getAction("conversiontasks"));
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), sources.at(1).toString());
}

void WindowBehaviorTests::testConversionRecovery()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto identity = [](const QString &path) {
        struct stat info{ };
        if (::stat(QFile::encodeName(path), &info) != 0)
            return QString{ };
        return QString::number(info.st_dev) + ':' + QString::number(info.st_ino);
    };
    const QDir destination(temporary.path());
    const QDir registry(QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
                                .filePath("Fovelle/Conversion Cleanup"));
    QVERIFY(QDir().mkpath(registry.path()));
    for (const bool replaced : { false, true }) {
        const QString name =
                ".fovelle-conversion-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(destination.mkdir(name));
        const QString staging = destination.filePath(name);
        const QString output = QDir(staging).filePath("0.part");
        QFile input(output);
        QVERIFY(input.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(input.write("completed stage"), 15);
        input.close();
        const QJsonObject record{ { "directory", destination.path() },
                                  { "directoryIdentity", identity(destination.path()) },
                                  { "stage", name },
                                  { "stageIdentity", identity(staging) },
                                  { "files", QJsonArray{ identity(output) } } };
        QFile journal(registry.filePath(name + ".json"));
        const auto removeJournal = qScopeGuard([&] { journal.remove(); });
        QVERIFY(journal.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        const auto bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
        QCOMPARE(journal.write(bytes), bytes.size());
        journal.close();
        if (replaced) {
            QVERIFY(input.rename(output + ".original"));
            QFile newer(output);
            QVERIFY(newer.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            QCOMPARE(newer.write("replacement"), 11);
            newer.close();
        }
        ImageConversion::cleanAbandoned();
        QCOMPARE(QFileInfo::exists(journal.fileName()), replaced);
        QCOMPARE(QFileInfo::exists(output), replaced);
        QCOMPARE(QFileInfo::exists(staging), replaced);
    }
}

namespace {
QDialog *visibleConversionPanel()
{
    for (auto *widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() == "formatConversion" && widget->isVisible())
            return qobject_cast<QDialog *>(widget);
    }
    return nullptr;
}

struct SingleConversionFrame
{
    QRect frame;
    QString format, name, summary, example, information;
    QPixmap thumbnail;
    bool quality = false;
    bool canSubmit = false;

    explicit SingleConversionFrame(QDialog *panel)
        : frame(panel->frameGeometry()),
          format(panel->findChild<QComboBox *>("conversionFormat")->currentData().toString()),
          name(panel->findChild<QLineEdit *>("conversionName")->text()),
          summary(panel->findChild<QLabel *>("conversionSummary")->text()),
          information(panel->findChild<QLabel *>("conversionInlineInformation")->text()),
          quality(panel->findChild<QSpinBox *>("conversionQuality")->isVisible()),
          canSubmit(panel->findChild<QPushButton *>("submitConversion")->isEnabled())
    {
        if (const auto *label = panel->findChild<QLabel *>("conversionOutputExample"); label && label->isVisible())
            example = label->text();
        if (const auto *label = panel->findChild<QLabel *>("conversionSourceThumbnail"))
            thumbnail = label->pixmap();
    }
};

class SingleConversionOpeningProbe : public QObject
{
public:
    SingleConversionOpeningProbe() { qApp->installEventFilter(this); }
    ~SingleConversionOpeningProbe() override { qApp->removeEventFilter(this); }

    std::optional<SingleConversionFrame> shown, painted;
    QList<QRect> visibleChanges;
    int shows = 0, hides = 0;

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object->objectName() != "formatConversion")
            return false;
        auto *panel = qobject_cast<QDialog *>(object);
        if (!panel)
            return false;
        if (event->type() == QEvent::Show) {
            ++shows;
            if (!shown)
                shown.emplace(panel);
        } else if (shown && panel->isVisible()) {
            if (event->type() == QEvent::Paint && !painted)
                painted.emplace(panel);
            else if (event->type() == QEvent::Move || event->type() == QEvent::Resize)
                visibleChanges.append(panel->frameGeometry());
        }
        if (event->type() == QEvent::Hide)
            ++hides;
        return false;
    }
};
} // namespace

void WindowBehaviorTests::testSingleConversionOpeningFrame()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString path = temporary.filePath("transparent.png");
    QImage image(QSize(64, 32), QImage::Format_ARGB32);
    image.fill(QColor(20, 90, 150, 170));
    QVERIFY(image.save(path));
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    MainWindow owner(nullptr, { }, true);
    owner.setAttribute(Qt::WA_DeleteOnClose, false);
    owner.show();
    owner.openFile(path);
    QTRY_VERIFY(owner.canConvertImage());
    owner.showNormal();
    owner.resize(800, 590);
    owner.move(owner.screen()->availableGeometry().center() - QPoint(450, 310));
    QCoreApplication::processEvents();
    QRect coldFrame;
    for (const bool reuse : { false, true }) {
        if (reuse) {
            ConversionDialog::showBatch(&owner);
            auto *batch = visibleConversionPanel();
            QVERIFY(batch);
            QTest::keyClick(batch, Qt::Key_Escape);
            QTRY_VERIFY(!batch->isVisible());
        }
        SingleConversionOpeningProbe probe;
        ActionManager::actionTriggered(qvApp->getActionManager().getAction("convertformat"), &owner);
        QTRY_VERIFY(probe.shown && probe.painted);
        auto *panel = visibleConversionPanel();
        QVERIFY(panel);
        auto *submit = panel->findChild<QPushButton *>("submitConversion");
        QTRY_VERIFY(submit->isEnabled());
        QTest::qWait(120);
        QCOMPARE(probe.shows, 1);
        QCOMPARE(probe.hides, 0);
        QCOMPARE(panel->frameGeometry(), probe.shown->frame);
        QCOMPARE(probe.painted->frame, probe.shown->frame);
        QCOMPARE(panel->width(), 510);
        for (const auto &frame : probe.visibleChanges)
            QCOMPARE(frame, probe.shown->frame);
        QVERIFY((probe.shown->frame.center() - owner.frameGeometry().center()).manhattanLength() <= 2);
        if (reuse)
            QCOMPARE(probe.shown->frame, coldFrame);
        else
            coldFrame = probe.shown->frame;
        for (const auto *frame : { &*probe.shown, &*probe.painted }) {
            QCOMPARE(frame->format, QString("png"));
            QVERIFY(frame->summary.startsWith("Est. file size:"));
            QVERIFY(frame->example.contains("transparent-converted.png"));
            QVERIFY(frame->example.contains("64 × 32"));
            QVERIFY(!frame->quality);
            QVERIFY(frame->canSubmit);
            QVERIFY(!frame->thumbnail.isNull());
            const auto pixel = frame->thumbnail.toImage().pixelColor(15, 15);
            QVERIFY(pixel.blue() > pixel.red() + 70);
        }
        if (reuse) {
            const auto position = panel->frameGeometry().topLeft() + QPoint(35, 25);
            panel->move(position);
            auto *format = panel->findChild<QComboBox *>("conversionFormat");
            auto *summary = panel->findChild<QLabel *>("conversionSummary");
            auto *information = panel->findChild<QLabel *>("conversionInlineInformation");
            const int jpeg = format->findData("jpg");
            QVERIFY(jpeg >= 0);
            format->setCurrentIndex(jpeg);
            QMetaObject::invokeMethod(format, "activated", Q_ARG(int, jpeg));
            QTRY_VERIFY2_WITH_TIMEOUT(submit->isEnabled(),
                    qPrintable(summary->text() + " / " + information->text()), 1700);
            auto *quality = panel->findChild<QSpinBox *>("conversionQuality");
            QVERIFY(quality->isVisible());
            QTRY_VERIFY2_WITH_TIMEOUT(panel->frameGeometry().height() != coldFrame.height(),
                    qPrintable(QString("native heights %1 -> %2, preview %3")
                            .arg(coldFrame.height()).arg(panel->frameGeometry().height())
                            .arg(information->text())), 1200);
            QCOMPARE(panel->frameGeometry().topLeft(), position);
        }
        QTest::keyClick(panel, Qt::Key_Escape);
        QTRY_VERIFY(!panel->isVisible());
    }
}

void WindowBehaviorTests::testSingleConversionOpeningFallback()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto alphaPath = temporary.filePath("obsolete.png");
    const auto jpegPath = temporary.filePath("latest.jpg");
    const auto corruptPath = temporary.filePath("corrupt.png");
    QImage alpha(QSize(24, 16), QImage::Format_ARGB32);
    alpha.fill(QColor(20, 90, 150, 130));
    QVERIFY(alpha.save(alphaPath));
    QImage jpeg(QSize(40, 20), QImage::Format_RGB32);
    jpeg.fill(QColor(190, 35, 20));
    QVERIFY(jpeg.save(jpegPath));
    QFile corrupt(corruptPath);
    QVERIFY(corrupt.open(QIODevice::WriteOnly));
    QVERIFY(corrupt.write("not an image") > 0);
    corrupt.close();
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    for (const bool broken : { false, true }) {
        SingleConversionOpeningProbe probe;
        if (!broken)
            ConversionDialog::showSingle(alphaPath, { });
        ConversionDialog::showSingle(broken ? corruptPath : jpegPath, { });
        QTRY_VERIFY(probe.shown && probe.painted);
        QTest::qWait(120);
        QCOMPARE(probe.shows, 1);
        QCOMPARE(probe.hides, 0);
        auto *panel = visibleConversionPanel();
        QVERIFY(panel);
        QCOMPARE(panel->frameGeometry(), probe.shown->frame);
        for (const auto &frame : probe.visibleChanges)
            QCOMPARE(frame, probe.shown->frame);
        for (const auto *frame : { &*probe.shown, &*probe.painted }) {
            QCOMPARE(frame->name, broken ? QString("corrupt-converted") : QString("latest-converted"));
            QVERIFY(!frame->thumbnail.isNull());
            if (broken) {
                QVERIFY(!frame->canSubmit);
                QVERIFY(frame->example.isEmpty());
                QVERIFY(frame->information.contains("cannot be converted")
                        || frame->information.contains("dimensions cannot be read"));
            } else {
                QVERIFY(frame->canSubmit);
                QCOMPARE(frame->format, QString("jpg"));
                QVERIFY(frame->quality);
                QVERIFY(frame->example.contains("latest-converted"));
                QVERIFY(frame->example.contains("40 × 20"));
                const QImage thumbnail = frame->thumbnail.toImage();
                QVERIFY(!thumbnail.isNull());
                const auto pixel = thumbnail.pixelColor(thumbnail.rect().center());
                QVERIFY(pixel.red() > pixel.blue() + 100);
            }
        }
        QTest::keyClick(panel, Qt::Key_Escape);
        QTRY_VERIFY(!panel->isVisible());
    }
}

void WindowBehaviorTests::testConversionOpeningPlacement()
{
    QTemporaryDir temporary;
    const QString path = temporary.filePath("alpha.png");
    QImage image(QSize(64, 32), QImage::Format_ARGB32);
    image.fill(QColor(24, 69, 82, 150));
    QVERIFY(image.save(path));
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    MainWindow owner(nullptr, { }, true);
    owner.setAttribute(Qt::WA_DeleteOnClose, false);
    owner.show();
    owner.openFile(path);
    QTRY_VERIFY(owner.canConvertImage());
    owner.showNormal();
    owner.resize(800, 600);
    auto *screen = owner.screen();
    QVERIFY(screen);
    const QRect available = screen->availableGeometry();
    owner.move(available.center() - owner.frameGeometry().center() + owner.pos());
    owner.raise();
    owner.activateWindow();
    QCoreApplication::processEvents();
    auto &manager = qvApp->getActionManager();
    const auto closeEditor = [](QDialog *panel) { QTest::keyClick(panel, Qt::Key_Escape); };
    const auto isCentered = [](const QRect &frame, QPoint center) {
        return (frame.center() - center).manhattanLength() <= 2;
    };
    // The application menu dispatches without an explicit main window.
    ActionManager::actionTriggered(manager.getAction("batchconvert"));
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    QVERIFY2(isCentered(panel->frameGeometry(), owner.frameGeometry().center()),
             qPrintable(QString("batch center %1,%2 vs owner center %3,%4")
                 .arg(panel->frameGeometry().center().x()).arg(panel->frameGeometry().center().y())
                 .arg(owner.frameGeometry().center().x()).arg(owner.frameGeometry().center().y())));
    closeEditor(panel);
    QTRY_VERIFY(!panel->isVisible());

    ActionManager::actionTriggered(manager.getAction("convertformat"), &owner);
    QTRY_VERIFY(panel->isVisible());
    QVERIFY(isCentered(panel->frameGeometry(), owner.frameGeometry().center()));
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(submit);
    QTRY_VERIFY(submit->isEnabled());
    QTRY_VERIFY2(isCentered(panel->frameGeometry(), owner.frameGeometry().center()),
                 "Single conversion lost its center after preflight updated the layout");
    closeEditor(panel);
    QTRY_VERIFY(!panel->isVisible());

    owner.move(available.left() - 235, available.top() + 30);
    ActionManager::actionTriggered(manager.getAction("batchconvert"), &owner);
    QVERIFY(panel->isVisible());
    QTRY_VERIFY(available.contains(panel->frameGeometry()));
    QCOMPARE(panel->frameGeometry().left(), available.left());
    closeEditor(panel);
    QTRY_VERIFY(!panel->isVisible());

    const auto *pointerScreen = QGuiApplication::screenAt(QCursor::pos());
    if (!pointerScreen)
        pointerScreen = QGuiApplication::primaryScreen();
    QVERIFY(pointerScreen);
    ConversionDialog::showBatch();
    QTRY_VERIFY(isCentered(panel->frameGeometry(), pointerScreen->availableGeometry().center()));
    closeEditor(panel);
    QTRY_VERIFY(!panel->isVisible());

    ActionManager::actionTriggered(manager.getAction("convertformat"), &owner);
    QTRY_VERIFY(panel->isVisible());
    panel->move(available.center() - QPoint(280, 140));
    const auto chosen = panel->frameGeometry().topLeft();
    auto *name = panel->findChild<QLineEdit *>("conversionName");
    QVERIFY(name);
    name->setText("manually-positioned");
    QVERIFY(!submit->isEnabled());
    QTRY_VERIFY(submit->isEnabled());
    QCoreApplication::processEvents();
    QCOMPARE(panel->frameGeometry().topLeft(), chosen);
}

void WindowBehaviorTests::testConversionEditorFocus()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("focus.png");
    QImage image(QSize(64, 32), QImage::Format_ARGB32);
    image.fill(QColor(35, 70, 160, 180));
    QVERIFY(image.save(source));
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    QDialog *panel = nullptr;
    for (const bool batch : { false, true }) {
        if (batch)
            ConversionDialog::showBatch();
        else
            ConversionDialog::showSingle(source, { });
        QTRY_VERIFY(visibleConversionPanel());
        panel = visibleConversionPanel();
        QTRY_VERIFY(panel->isActiveWindow());
        QTRY_COMPARE_WITH_TIMEOUT(QApplication::focusWidget(), static_cast<QWidget *>(panel), 1000);
        auto *name = panel->findChild<QLineEdit *>("conversionName");
        auto *unit = panel->findChild<QComboBox *>("conversionUnit");
        auto *saveLabel = panel->findChild<QLabel *>("conversionSaveToLabel");
        auto *width = panel->findChild<QLineEdit *>("conversionWidth");
        auto *lock = panel->findChild<QToolButton *>("conversionLockAspectRatio");
        QVERIFY(name && unit && saveLabel && width && lock);
        const auto click = [panel](QWidget *target, const QPoint &position) {
            QTest::mouseClick(panel->windowHandle(), Qt::LeftButton, Qt::NoModifier,
                              target->mapTo(panel, position));
        };
        const QPoint blank(5, panel->height() / 2);
        QVERIFY(!panel->childAt(blank));
        const QList<QWidget *> fields{ name, unit };
        for (auto *field : fields) {
            field->setFocus();
            QTRY_COMPARE(QApplication::focusWidget(), field);
            click(panel, blank);
            QTRY_COMPARE_WITH_TIMEOUT(QApplication::focusWidget(), static_cast<QWidget *>(panel), 1000);
            QVERIFY(panel->isVisible());

            field->setFocus();
            QTRY_COMPARE(QApplication::focusWidget(), field);
            click(saveLabel, saveLabel->rect().center());
            QTRY_COMPARE_WITH_TIMEOUT(QApplication::focusWidget(), static_cast<QWidget *>(panel), 1000);
        }

        QTest::keyClick(panel, Qt::Key_Tab);
        QTRY_VERIFY(QApplication::focusWidget() && panel->isAncestorOf(QApplication::focusWidget()));
        unit->setFocus();
        const int original = unit->currentIndex();
        QTest::keyClick(unit, Qt::Key_Down);
        QVERIFY(unit->currentIndex() != original);
        QCOMPARE(QApplication::focusWidget(), unit);
        unit->setCurrentIndex(unit->findData("px"));
        QTRY_VERIFY(width->isVisible() && lock->isVisible());
        click(width, width->rect().center());
        QTRY_COMPARE(QApplication::focusWidget(), width);
        QTest::keyClicks(width, "42");
        QCOMPARE(width->text(), QString("42"));
        QTest::keyClick(width, Qt::Key_Tab);
        QTRY_COMPARE(QApplication::focusWidget(), lock);
        QTest::keyClick(lock, Qt::Key_Space);
        QVERIFY(!lock->isChecked());
        click(lock, lock->rect().center());
        QVERIFY(lock->isChecked());
        width->clear();
        name->setFocus();
        QTRY_COMPARE(QApplication::focusWidget(), name);
        if (batch) {
            QTest::keyClick(name, Qt::Key_Escape);
            QTRY_VERIFY(!panel->isVisible());
        }
    }
    ConversionDialog::showBatch();
    QVERIFY(panel->isVisible());
    QTRY_VERIFY(panel->isActiveWindow());
    QTRY_COMPARE_WITH_TIMEOUT(QApplication::focusWidget(), static_cast<QWidget *>(panel), 1000);
    QTest::keyClick(panel, Qt::Key_Escape);
    QTRY_VERIFY(!panel->isVisible());
}

void WindowBehaviorTests::testConversionPanelControls()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto request = conversionRequest(QDir(temporary.path()), temporary.path());
    QVERIFY(!request.isEmpty());
    MainWindow window(nullptr, { }, true);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    window.openFile(request.value("sources").toArray().first().toString());
    QTRY_VERIFY(window.canConvertImage());
    auto &manager = qvApp->getActionManager();
    ActionManager::actionTriggered(manager.getAction("convertformat"), &window);
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();
    auto *name = panel->findChild<QLineEdit *>("conversionName");
    auto *limit = panel->findChild<QCheckBox *>("conversionLimitEnlargement");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(name && limit && sources && results);
    QTRY_COMPARE(name->accessibleName(), QString("Output Name"));
    QCOMPARE(panel->windowTitle(), QString("Format Conversion"));
    QVERIFY(!limit->isVisible());
    for (auto *button : panel->findChildren<QPushButton *>())
        QVERIFY(!button->isVisible() || !button->text().contains("batch", Qt::CaseInsensitive));
    for (auto *group : panel->findChildren<QGroupBox *>())
        QVERIFY(group->title() != "Advanced Options");
    QTRY_VERIFY(!sources->topLevelItem(0)->text(3).isEmpty());
    QVERIFY(!sources->topLevelItem(0)->text(2).contains("output(s)"));

    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    QVERIFY(format);
    format->setCurrentIndex(format->findData("bmp"));
    QTRY_VERIFY(sources->topLevelItem(0)->text(3).contains(QLocale().formattedDataSize(198, 1)));

    auto *unit = panel->findChild<QComboBox *>("conversionUnit");
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    QVERIFY(unit && width && height);
    unit->setCurrentIndex(unit->findData("px"));
    width->setText("16");
    QVERIFY(height->text().isEmpty());
    unit->setCurrentIndex(unit->findData("in"));
    QTRY_VERIFY(qAbs(QLocale().toDouble(width->text()) - 16.0 / 96) < 0.0001);
    width->setText(QLocale().toString(0.001));
    unit->setCurrentIndex(unit->findData("px"));
    QTRY_COMPARE(width->text(), QString("1"));
    QVERIFY(height->text().isEmpty());
    width->setText("48");
    QTRY_VERIFY(sources->topLevelItem(0)->text(3).contains(QLocale().formattedDataSize(5238, 1)));

    ActionManager::actionTriggered(manager.getAction("batchconvert"), &window);
    QTRY_COMPARE(name->accessibleName(), QString("File Name Suffix"));
    QVERIFY(limit->isVisible());
    QVERIFY(sources->isVisible());
    QCOMPARE(sources->columnCount(), 4);
    QVERIFY(!results->isVisible());
}

void WindowBehaviorTests::testConversionChooserFocus()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto request = conversionRequest(QDir(temporary.path()), temporary.path());
    QVERIFY(!request.isEmpty());
    MainWindow window(nullptr, { }, true);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    window.openFile(request.value("sources").toArray().first().toString());
    QTRY_VERIFY(window.canConvertImage());
    ActionManager::actionTriggered(qvApp->getActionManager().getAction("convertformat"), &window);
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();
    auto *choose = panel->findChild<QPushButton *>("conversionChooseDirectory");
    auto *directory = panel->findChild<QLineEdit *>("conversionDirectory");
    QVERIFY(choose && directory);
    const QString original = directory->text();
    choose->click();
    auto *chooser = panel->findChild<QFileDialog *>("conversionDirectoryPicker");
    QVERIFY(chooser);
    QTRY_VERIFY(chooser->isVisible());
    chooser->reject();
    QTRY_VERIFY(panel->isActiveWindow());
    QCOMPARE(directory->text(), original);
}

void WindowBehaviorTests::testConversionCustomInteraction()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    const auto request = conversionRequest(root, root.path());
    QVERIFY(!request.isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(root.filePath("first.png"), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    auto *lock = panel->findChild<QToolButton *>("conversionLockAspectRatio");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(width && height && lock && sources && convert && results);
    QCOMPARE(width->placeholderText(), QString("Auto"));
    QCOMPARE(height->placeholderText(), QString("Auto"));
    for (const auto *field : { width, height }) {
        bool labelled = false;
        for (auto *label : panel->findChildren<QLabel *>()) {
            if (label->buddy() == field && label->isVisible()) {
                QCOMPARE(label->text(), field->accessibleName());
                labelled = true;
            }
        }
        QVERIFY(labelled);
    }
    QVERIFY(width->text().isEmpty() && height->text().isEmpty() && lock->isChecked());
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("8 × 6"));

    QTest::keyClicks(width, "4");
    QCOMPARE(height->placeholderText(), QString("3"));
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("4 × 3"));
    QTest::keyClicks(height, "4");
    QVERIFY(width->text().isEmpty());
    QCOMPARE(width->placeholderText(), QString("5"));
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("5 × 4"));

    lock->click();
    QCOMPARE(width->text(), QString("5"));
    QCOMPARE(height->text(), QString("4"));
    width->setText("7");
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("7 × 4"));
    lock->click();
    QCOMPARE(width->text(), QString("7"));
    QCOMPARE(height->placeholderText(), QString("5"));
    width->selectAll();
    QTest::keyClick(width, Qt::Key_Backspace);
    QCOMPARE(height->placeholderText(), QString("Auto"));
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("8 × 6"));

    lock->click();
    width->setText("7");
    height->setText("invalid");
    QVERIFY(!convert->isEnabled());
    lock->click();
    QCOMPARE(width->text(), QString("7"));
    QVERIFY(height->text().isEmpty());
    QCOMPARE(height->placeholderText(), QString("5"));
    lock->click();
    width->clear();
    height->clear();
    QVERIFY(!lock->isChecked());
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("8 × 6"));
    lock->click();
    QTest::keyClicks(width, "4");
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_COMPARE(results->count(), 1);
    const auto *result = results->item(0);
    QVERIFY2(!result->data(Qt::UserRole).toString().isEmpty(), qPrintable(result->text()));
    QCOMPARE(QImage(result->data(Qt::UserRole).toString()).size(), QSize(4, 3));
}

void WindowBehaviorTests::testConversionLatestAxis()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QImage input(1200, 1085, QImage::Format_RGB32);
    input.fill(Qt::red);
    const QString path = temporary.filePath("reference.png");
    QVERIFY(input.save(path));
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(path, { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(width && height && convert && results);
    QTRY_VERIFY(convert->isEnabled());
    QTest::keyClicks(width, "2000");
    QCOMPARE(height->placeholderText(), QString("1808"));
    QTest::keyClicks(height, "3000");
    QCOMPARE(width->placeholderText(), QString("3318"));
    QCOMPARE(height->text(), QString("3000"));
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_COMPARE(results->count(), 1);
    const auto *result = results->item(0);
    QVERIFY2(!result->data(Qt::UserRole).toString().isEmpty(), qPrintable(result->text()));
    QCOMPARE(QImage(result->data(Qt::UserRole).toString()).size(), QSize(3318, 3000));
}

namespace {
bool dropConversionSources(QDialog *panel, const QStringList &paths)
{
    QList<QUrl> urls;
    for (const auto &path : paths)
        urls.append(QUrl::fromLocalFile(path));
    QMimeData files;
    files.setUrls(urls);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF dropPoint(5, 5);
#else
    const QPoint dropPoint(5, 5);
#endif
    QDragEnterEvent enter(dropPoint, Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(panel, &enter);
    if (!enter.isAccepted())
        return false;
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(panel, &drop);
    return drop.isAccepted();
}

class SmallConversionPlaceholderStyle final : public QProxyStyle
{
    QIcon standardIcon(StandardPixmap icon, const QStyleOption *option,
                       const QWidget *widget) const override
    {
        if (icon != SP_FileIcon)
            return QProxyStyle::standardIcon(icon, option, widget);
        QPixmap placeholder(16, 16);
        placeholder.fill(Qt::gray);
        return QIcon(placeholder);
    }
};
} // namespace

void WindowBehaviorTests::testConversionBatchThumbnailRows_data()
{
    QTest::addColumn<bool>("smallPlaceholder");
    QTest::newRow("native") << false;
    QTest::newRow("small-placeholder") << true;
}

void WindowBehaviorTests::testConversionBatchThumbnailRows()
{
    QFETCH(bool, smallPlaceholder);
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QFile broken(root.filePath("unreadable.png"));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    QCOMPARE(broken.write("invalid"), 7);
    broken.close();
    const QList<QColor> colors{ Qt::red, Qt::green, Qt::blue };
    QStringList paths{ broken.fileName() };
    for (int i = 0; i < 24; ++i) {
        QImage image(48, 48, QImage::Format_RGB32);
        image.fill(colors.at(i % colors.size()));
        paths.append(root.filePath(QString("source-%1.png").arg(i)));
        QVERIFY(image.save(paths.last()));
    }
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showBatch();
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    QVERIFY(sources);
    if (smallPlaceholder) {
        auto *style = new SmallConversionPlaceholderStyle;
        style->setParent(panel);
        panel->setStyle(style);
        auto font = sources->font();
        font.setPointSize(8);
        sources->setFont(font);
    }
    QVERIFY(dropConversionSources(panel, paths));
    QTRY_COMPARE(sources->topLevelItemCount(), paths.size());
    const int rowHeight = sources->visualItemRect(sources->topLevelItem(0)).height();
    QVERIFY2(rowHeight >= sources->iconSize().height() + 6,
             qPrintable(QString("placeholder row height %1, icon height %2")
                                .arg(rowHeight)
                                .arg(sources->iconSize().height())));

    const auto iconColor = [sources](int row) {
        const QImage image =
                sources->topLevelItem(row)->icon(0).pixmap(sources->iconSize(), 2).toImage();
        return image.isNull() ? QColor() : image.pixelColor(image.rect().center());
    };
    QTRY_COMPARE(iconColor(1), colors.first());
    QTRY_COMPARE(iconColor(24), colors.last());
    QVERIFY(sources->verticalScrollBar()->maximum() > 0);
    for (int row : { 1, 2, 23, 24 }) {
        auto *item = sources->topLevelItem(row);
        sources->scrollToItem(item, QAbstractItemView::PositionAtCenter);
        const QRect rect = sources->visualItemRect(item);
        QCOMPARE(rect.height(), rowHeight);
        QVERIFY(sources->viewport()->rect().contains(rect));
        const QPixmap frame = sources->viewport()->grab();
        const QImage pixels = frame.toImage();
        const qreal scale = frame.devicePixelRatio();
        const int x =
                qRound((sources->columnViewportPosition(0) + sources->columnWidth(0) / 2) * scale);
        const QColor color = colors.at((row - 1) % colors.size());
        int thumbnailPixels = 0;
        for (int y = qMax(0, qCeil((rect.top() - 2) * scale));
             y < qMin(pixels.height(), qCeil((rect.bottom() + 3) * scale)); ++y) {
            const QPoint point(x, y);
            if (pixels.pixelColor(point) == color) {
                QVERIFY(y >= qCeil(rect.top() * scale));
                QVERIFY(y < qCeil((rect.bottom() + 1) * scale));
                ++thumbnailPixels;
            }
        }
        QVERIFY2(thumbnailPixels >= qFloor(20 * scale),
                 qPrintable(QString("row %1 has %2 painted thumbnail pixels")
                                    .arg(row)
                                    .arg(thumbnailPixels)));
    }
}

void WindowBehaviorTests::testConversionBatchSourceIdentity()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    const auto first = root.filePath("first.png");
    const auto second = root.filePath("second.png");
    const auto symbolic = root.filePath("symbolic.png");
    const auto hard = root.filePath("hard.png");
    QVERIFY(QFile::link(first, symbolic));
    QCOMPARE(::link(QFile::encodeName(first).constData(), QFile::encodeName(hard).constData()), 0);
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showBatch();
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(sources && submit);
    QVERIFY(dropConversionSources(panel, { first, symbolic, first, second, hard }));
    QTRY_COMPARE(sources->topLevelItemCount(), 2);
    QCOMPARE(sources->topLevelItem(0)->text(1), QString("first.png"));
    QCOMPARE(sources->topLevelItem(1)->text(1), QString("second.png"));
    QTRY_VERIFY(submit->isEnabled());
    auto *selected = sources->topLevelItem(1);
    sources->setCurrentItem(selected);
    QVERIFY(dropConversionSources(panel, { hard, second, symbolic }));
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->topLevelItemCount(), 2);
    QCOMPARE(sources->currentItem(), selected);
    QCOMPARE(submit->text(), QString("Convert 2 Images"));

    const QSize updatedSize(12, 9);
    QImage updated(updatedSize, QImage::Format_RGB32);
    updated.fill(Qt::magenta);
    QVERIFY(updated.save(first));
    QVERIFY(dropConversionSources(panel, { first }));
    QCOMPARE(sources->topLevelItemCount(), 2);
    QCOMPARE(sources->currentItem(), selected);
    QTRY_COMPARE(sources->topLevelItem(0)->text(2), QString("12 × 9"));
    QTRY_VERIFY(submit->isEnabled());
    const auto updatedThumbnailColor = [sources] {
        const auto icon = sources->topLevelItem(0)->icon(0);
        const QImage thumbnail = icon.pixmap(sources->iconSize(), 2).toImage();
        return thumbnail.isNull() ? QColor() : thumbnail.pixelColor(thumbnail.rect().center());
    };
    QTRY_COMPARE(updatedThumbnailColor(), QColor(Qt::magenta));

    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(results);
    submit->click();
    QTRY_COMPARE(results->count(), 2);
    const QStringList outputNames{ "first-converted", "second-converted" };
    for (int i = 0; i < results->count(); ++i) {
        const auto path = results->item(i)->data(Qt::UserRole).toString();
        QCOMPARE(QFileInfo(path).completeBaseName(), outputNames.at(i));
        QCOMPARE(QImage(path).size(), i == 0 ? updatedSize : QSize(8, 6));
    }
}

void WindowBehaviorTests::testConversionBatchDirectoryCaption()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(root.mkdir("destination"));
    const QDir destination(root.filePath("destination"));
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    QVERIFY(!conversionRequest(destination, destination.path()).isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showBatch();
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *directory = panel->findChild<QLineEdit *>("conversionDirectory");
    auto *choose = panel->findChild<QPushButton *>("conversionChooseDirectory");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(directory && choose && sources && submit);
    QVERIFY(dropConversionSources(panel, { destination.filePath("first.png") }));
    QTRY_VERIFY(submit->isEnabled());
    choose->click();
    auto *chooser = panel->findChild<QFileDialog *>("conversionDirectoryPicker");
    QVERIFY(chooser);
    QVERIFY(QMetaObject::invokeMethod(chooser, "fileSelected", Q_ARG(QString, destination.path())));
    chooser->reject();
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(directory->text(), QString("Same as source"));
    QCOMPARE(directory->accessibleDescription(), destination.path());

    QVERIFY(dropConversionSources(panel, { root.filePath("second.png") }));
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(directory->text(), destination.dirName());
    QCOMPARE(directory->accessibleDescription(), destination.path());
    sources->setCurrentItem(sources->topLevelItem(1));
    for (auto *button : panel->findChildren<QPushButton *>()) {
        if (button->text() == "Remove Selected Files")
            button->click();
    }
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->topLevelItemCount(), 1);
    QCOMPARE(directory->text(), QString("Same as source"));
    QCOMPARE(directory->accessibleDescription(), destination.path());
}

void WindowBehaviorTests::testConversionSharedLayout()
{
    QTemporaryDir temporary;
    QTemporaryDir other;
    QVERIFY(temporary.isValid() && other.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    QVERIFY(!conversionRequest(QDir(other.path()), other.path()).isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(root.filePath("first.png"), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *directory = panel->findChild<QLineEdit *>("conversionDirectory");
    auto *name = panel->findChild<QLineEdit *>("conversionName");
    auto *saveLabel = panel->findChild<QLabel *>("conversionSaveToLabel");
    auto *nameLabel = panel->findChild<QLabel *>("conversionNameLabel");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(directory && name && saveLabel && nameLabel && sources && results && convert);
    auto *details = panel->findChild<QToolButton *>("conversionResultDetails");
    auto *headline = panel->findChild<QLabel *>("conversionResultTitle");
    auto *stats = panel->findChild<QLabel *>("conversionResultSummary");
    auto *progress = panel->findChild<QProgressBar *>("conversionProgress");
    auto *current = panel->findChild<QLabel *>("conversionProgressSource");
    QVERIFY(details && headline && stats && progress && current);
    QTRY_VERIFY(convert->isEnabled());
    QCOMPARE(directory->text(), QString("Same as source"));
    QCOMPARE(directory->accessibleDescription(), root.path());
    QCOMPARE(saveLabel->text(), QString("Save Location"));
    QCOMPARE(nameLabel->text(), QString("Output Name"));
    QCOMPARE(name->text(), QString("first-converted"));
    const QFont singleFont = directory->font();
    const QSize singleSize = panel->size();
    QVERIFY2(singleSize.width() <= 570, qPrintable(QString("single width %1, minimum %2")
                                .arg(singleSize.width()).arg(panel->minimumSizeHint().width())));
    QVERIFY(!sources->isVisible());

    ConversionDialog::showBatch();
    constexpr int BatchSize = 24;
    QStringList paths;
    for (int i = 0; i < BatchSize; ++i) {
        const QString duplicate = root.filePath(QString("source-%1.png").arg(i));
        QVERIFY(QFile::copy(root.filePath("second.png"), duplicate));
        paths.append(duplicate);
    }
    QVERIFY(dropConversionSources(panel, paths));
    QTRY_VERIFY(convert->isEnabled());
    QCOMPARE(directory->text(), QString("Same as source"));
    QCOMPARE(directory->accessibleDescription(), root.path());
    QCOMPARE(nameLabel->text(), QString("File Name Suffix"));
    QVERIFY(directory->isReadOnly() && !name->isReadOnly());
    QCOMPARE(directory->font(), singleFont);
    QVERIFY(panel->width() > singleSize.width());
    QCOMPARE(sources->headerItem()->text(2), QString("Output Dimensions"));
    QVERIFY(!sources->topLevelItem(0)->text(3).isEmpty());
    QTRY_VERIFY(sources->verticalScrollBar()->maximum() > 0);
    const int originalHeight = sources->height();
    panel->resize(panel->width(), panel->height() + 100);
    QTRY_VERIFY(sources->height() > originalHeight);

    QVERIFY(dropConversionSources(panel, { other.filePath("first.png") }));
    QTRY_VERIFY(directory->text().isEmpty() && !convert->isEnabled()
                && sources->topLevelItemCount() == BatchSize + 1);
    sources->setCurrentItem(sources->topLevelItem(sources->topLevelItemCount() - 1));
    for (auto *button : panel->findChildren<QPushButton *>()) {
        if (button->text() == "Remove Selected Files")
            button->click();
    }
    QTRY_VERIFY(convert->isEnabled());
    QCOMPARE(directory->accessibleDescription(), root.path());
    convert->click();
    QVERIFY(progress->isVisible());
    QCOMPARE(current->text(), QString("Preparing files…"));
    QCOMPARE(progress->maximum(), BatchSize);
    QVERIFY(panel->height() <= 250);
    QTRY_VERIFY(current->text().contains(".png"));
    QPushButton *hide = nullptr;
    for (auto *button : panel->findChildren<QPushButton *>()) {
        if (button->text() == "Hide")
            hide = button;
    }
    QVERIFY(hide);
    hide->click();
    QVERIFY(!panel->isVisible());
    QTRY_COMPARE_WITH_TIMEOUT(results->count(), BatchSize, 10000);
    QCOMPARE(current->text(), QString("Finishing conversion…"));
    ConversionDialog::showBatch();
    QVERIFY(panel->isVisible());
    QVERIFY(headline->isVisible());
    QCOMPARE(headline->text(), QString("All Images Converted"));
    QVERIFY(stats->text().contains(QString("Saved %1").arg(BatchSize)));
    QVERIFY(!details->isChecked() && !results->isVisible());
    QVERIFY(panel->height() <= 300);
    const int collapsedHeight = panel->height();
    auto *location = panel->findChild<QLabel *>("conversionResultLocation");
    QVERIFY(location);
    const auto upperGeometry = [=] {
        QList<QRect> geometries;
        for (const QWidget *widget : QList<QWidget *>{ headline, stats, location, details })
            geometries.append(QRect(widget->mapToGlobal(QPoint()), widget->size()));
        return geometries;
    };
    const auto collapsedUpper = upperGeometry();
    for (int cycle = 0; cycle < 2; ++cycle) {
        details->click();
        QCOMPARE(upperGeometry(), collapsedUpper);
        QTRY_VERIFY(results->isVisible() && results->verticalScrollBar()->maximum() > 0);
        QTRY_VERIFY(panel->height() >= collapsedHeight + results->minimumHeight() - 16);
        QVERIFY(!results->item(0)->text().contains("Saved"));
        auto *last = results->item(results->count() - 1);
        results->scrollToItem(last);
        QTRY_VERIFY(results->viewport()->rect().contains(results->visualItemRect(last).center()));
        QCOMPARE(upperGeometry(), collapsedUpper);
        details->click();
        QCOMPARE(upperGeometry(), collapsedUpper);
        QTRY_COMPARE(panel->height(), collapsedHeight);
        QVERIFY(!results->isVisible() && stats->isVisible());
        QCOMPARE(upperGeometry(), collapsedUpper);
    }
}

void WindowBehaviorTests::testConversionCustomContext()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    QImage portrait(6, 8, QImage::Format_RGB32);
    portrait.fill(Qt::red);
    QVERIFY(portrait.save(root.filePath("portrait.png")));
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(root.filePath("first.png"), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    auto *lock = panel->findChild<QToolButton *>("conversionLockAspectRatio");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *limit = panel->findChild<QCheckBox *>("conversionLimitEnlargement");
    QVERIFY(width && height && lock && sources && limit);
    auto *unit = panel->findChild<QComboBox *>("conversionUnit");
    QVERIFY(unit);
    width->setText("12");
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("12 × 9"));
    QCOMPARE(height->placeholderText(), QString("9"));
    width->clear();
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("8 × 6"));
    unit->setCurrentIndex(unit->findData("percent"));
    width->setText("150");
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("12 × 9"));
    unit->setCurrentIndex(unit->findData("px"));
    QCOMPARE(width->text(), QString("12"));

    ConversionDialog::showSingle(root.filePath("portrait.png"), { });
    QTRY_VERIFY(sources->topLevelItem(0) && sources->topLevelItem(0)->text(2).contains("12 × 16"));
    QCOMPARE(height->placeholderText(), QString("16"));

    QImage landscape(16, 12, QImage::Format_RGB32);
    landscape.fill(Qt::blue);
    QVERIFY(landscape.save(root.filePath("landscape.png")));
    ConversionDialog::showBatch();
    QCOMPARE(width->text(), QString("12"));
    QVERIFY(lock->isChecked() && !limit->isChecked());
    QVERIFY(dropConversionSources(panel, { root.filePath("first.png"),
                                           root.filePath("landscape.png") }));
    QTRY_COMPARE(height->placeholderText(), QString("9"));
    width->setText("16");
    QCOMPARE(height->placeholderText(), QString("12"));
    QVERIFY(dropConversionSources(panel, { root.filePath("portrait.png") }));
    QTRY_VERIFY(sources->topLevelItem(2) && sources->topLevelItem(2)->text(2).contains("16 × 21"));
    QCOMPARE(height->placeholderText(), QString("Auto"));
    height->setText("12");
    QTRY_VERIFY(sources->topLevelItem(0)->text(2).contains("16 × 12"));
    QTRY_VERIFY(sources->topLevelItem(2)->text(2).contains("9 × 12"));
    QCOMPARE(width->placeholderText(), QString("Auto"));
    unit->setCurrentIndex(unit->findData("percent"));
    height->setText("150");
    QCOMPARE(QLocale().toDouble(width->placeholderText()), 150.0);
    QTRY_VERIFY(sources->topLevelItem(2)->text(2).contains("9 × 12"));

    height->clear();
    QVERIFY(width->text().isEmpty() && height->text().isEmpty() && lock->isChecked());
    QCOMPARE(width->placeholderText(), QString("Auto"));
    QTRY_VERIFY(sources->topLevelItem(2)->text(2).contains("6 × 8"));

    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    QVERIFY(submit && format);
    format->setCurrentIndex(format->findData("png"));
    unit->setCurrentIndex(unit->findData("px"));
    width->setText("8");
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->topLevelItem(0)->text(2), QString("8 × 6"));
    QCOMPARE(sources->topLevelItem(1)->text(2), QString("8 × 6"));
    QCOMPARE(sources->topLevelItem(2)->text(2), QString("8 × 11"));
    submit->click();
    QTRY_COMPARE(panel->windowTitle(), QString("Conversion Results"));
    QCOMPARE(QImage(root.filePath("first-converted.png")).size(), QSize(8, 6));
    QCOMPARE(QImage(root.filePath("landscape-converted.png")).size(), QSize(8, 6));
    QCOMPARE(QImage(root.filePath("portrait-converted.png")).size(), QSize(8, 11));
}

void WindowBehaviorTests::testConversionCustomInvalidInput()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showBatch();
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *name = panel->findChild<QLineEdit *>("conversionName");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(width && name && sources && convert);
    width->setText("4");
    QCOMPARE(sources->topLevelItemCount(), 0);
    QVERIFY(width->isEnabled() && !convert->isEnabled());

    ConversionDialog::showSingle(root.filePath("first.png"), { });
    QTRY_VERIFY(convert->isEnabled());
    const auto hasMessage = [panel](const QString &message) {
        for (auto *label : panel->findChildren<QLabel *>()) {
            if (label->isVisible() && label->text().contains(message))
                return true;
        }
        return false;
    };
    for (const QString input : { QString("0"), QString("-1"), QString("1.5"), QString("text") }) {
        width->setText(input);
        QVERIFY(!convert->isEnabled());
        QVERIFY(hasMessage("positive whole number"));
    }
    width->setText("2147483648");
    QTRY_VERIFY(sources->topLevelItem(0)->toolTip(1).contains("cannot be represented"));
    QVERIFY(!convert->isEnabled());

    QTRY_VERIFY(panel->isActiveWindow());
    width->setFocus();
    QTRY_COMPARE(QApplication::focusWidget(), width);
    QSignalSpy editingFinished(width, &QLineEdit::editingFinished);
    width->selectAll();
    QTest::keyClicks(width, " 0004 ");
    QCOMPARE(width->text(), QString(" 0004 "));
    name->setFocus();
    QTRY_COMPARE(QApplication::focusWidget(), name);
    QCOMPARE(editingFinished.size(), 1);
    QCOMPARE(width->text(), QString("4"));
    QTRY_VERIFY(convert->isEnabled());
}

void WindowBehaviorTests::testConversionQuality()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QImage sample(128, 96, QImage::Format_RGB32);
    for (int y = 0; y < sample.height(); ++y) {
        for (int x = 0; x < sample.width(); ++x)
            sample.setPixel(x, y, qRgb((37 * x + y) % 256, (17 * x + 31 * y) % 256,
                                       (x * y) % 256));
    }
    const QString source = root.filePath("quality.png");
    QVERIFY(sample.save(source));
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(source, { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    auto *slider = panel->findChild<QSlider *>();
    auto *quality = panel->findChild<QSpinBox *>("conversionQuality");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(format && slider && quality && sources && convert && results);
    QTRY_COMPARE(format->currentData().toString(), QString("jpg"));
    QTRY_VERIFY(slider->isEnabled() && convert->isEnabled());
    const QString initial = sources->topLevelItem(0)->text(3);
    QCOMPARE(quality->value(), 90);

    QStyleOptionSlider option;
    option.initFrom(slider);
    option.orientation = Qt::Horizontal;
    option.minimum = slider->minimum();
    option.maximum = slider->maximum();
    option.sliderPosition = slider->sliderPosition();
    option.sliderValue = slider->value();
    const QPoint handle = slider->style()->subControlRect(QStyle::CC_Slider, &option,
                                                          QStyle::SC_SliderHandle, slider).center();
    const QPoint end(slider->width() / 3, handle.y());
    QTest::mousePress(slider, Qt::LeftButton, Qt::NoModifier, handle);
    const QPoint global = slider->mapToGlobal(end);
    QMouseEvent drag(QEvent::MouseMove, QPointF(end), QPointF(global), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(slider, &drag);
    QTest::mouseRelease(slider, Qt::LeftButton, Qt::NoModifier, end);
    QVERIFY(slider->value() < 90);
    QTRY_COMPARE(quality->value(), slider->value());
    QTRY_VERIFY(!sources->topLevelItem(0)->text(3).isEmpty() && sources->topLevelItem(0)->text(3) != initial);
    const int dragged = slider->value();

    format->setCurrentIndex(format->findData("webp"));
    QCOMPARE(quality->value(), 85);
    quality->setValue(73);
    QCOMPARE(slider->value(), 73);
    format->setCurrentIndex(format->findData("png"));
    QVERIFY(!slider->isEnabled() && !quality->isEnabled());
    QVERIFY(!slider->isVisible() && !quality->isVisible());
    format->setCurrentIndex(format->findData("webp"));
    QCOMPARE(slider->value(), 73);
    format->setCurrentIndex(format->findData("jpg"));
    QCOMPARE(slider->value(), dragged);
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_COMPARE(results->count(), 1);
    QFile actual(results->item(0)->data(Qt::UserRole).toString());
    QVERIFY(actual.open(QIODevice::ReadOnly));
    const std::atomic_bool cancel{ false };
    const QJsonObject request{ { "sources", QJsonArray{ source } },
                               { "directory", root.path() },
                               { "name", "reference" },
                               { "target", "jpg" },
                               { "quality", dragged },
                               { "approved", true } };
    const auto reference = ImageConversion::execute(ImageConversion::preflight(request, cancel),
                                                      cancel).value("results").toArray();
    QCOMPARE(reference.size(), 1);
    QFile expected(reference.first().toObject().value("path").toString());
    QVERIFY(expected.open(QIODevice::ReadOnly));
    QCOMPARE(actual.readAll(), expected.readAll());
}

void WindowBehaviorTests::testConversionOpenOutput()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QFile svg(root.filePath("styled.svg"));
    QVERIFY(svg.open(QIODevice::WriteOnly));
    const QByteArray markup = "<svg xmlns='http://www.w3.org/2000/svg' width='32' height='24'>"
                              "<rect width='32' height='24' style='fill:#cc4422'/>"
                              "<text x='2' y='15' style='fill:white'>ABC</text></svg>";
    QCOMPARE(svg.write(markup), markup.size());
    svg.close();
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(svg.fileName(), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    auto *open = panel->findChild<QPushButton *>("conversionOpenOutput");
    QVERIFY(convert && results && open);
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_VERIFY(open->isVisible() && open->isEnabled());
    const auto *item = results->currentItem();
    QVERIFY(item);
    const QString path = item->data(Qt::UserRole).toString();
    QVERIFY(!path.isEmpty());
    QCOMPARE(QImage(path).size(), QSize(32, 24));
    QCOMPARE(QImage(path).pixelColor(30, 22), QColor("#cc4422"));

    UrlHandlerProbe handler;
    QDesktopServices::setUrlHandler("file", &handler, "capture");
    const auto clearHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    QVERIFY(QFile::rename(path, path + ".moved"));
    open->click();
    QVERIFY(handler.receivedUrl.isEmpty());
    QVERIFY(panel->isVisible());
    QVERIFY(QFile::rename(path + ".moved", path));
    open->click();
    QCOMPARE(handler.receivedUrl, QUrl::fromLocalFile(path));
    QVERIFY(!panel->isVisible());

    MainWindow output(nullptr, { }, true);
    output.setAttribute(Qt::WA_DeleteOnClose, false);
    output.show();
    output.openFile(handler.receivedUrl.toLocalFile());
    output.activateWindow();
    QTRY_COMPARE(output.getCurrentFileDetails().fileInfo.absoluteFilePath(), path);
    QTest::keyClick(&output, Qt::Key_Escape);
    QTRY_VERIFY(!output.isVisible());
    QVERIFY(!panel->isVisible());
}

void WindowBehaviorTests::testConversionReview()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    QFile svg(root.filePath("artwork.svg"));
    QVERIFY(svg.open(QIODevice::WriteOnly));
    QVERIFY(svg.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\">"
                      "<rect width=\"16\" height=\"16\" fill=\"red\"/></svg>") > 0);
    svg.close();
    QFile broken(root.filePath("unreadable.png"));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("invalid image");
    broken.close();
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(svg.fileName(), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    auto *information = panel->findChild<QLabel *>("conversionInlineInformation");
    QVERIFY(submit && information);
    QTRY_VERIFY(submit->isEnabled());
    QVERIFY(information->isVisible());
    QVERIFY(information->text().contains("rasterized"));
    bool routineReview = false;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, panel, [&] {
        if (auto *review = panel->findChild<QDialog *>("conversionReview")) {
            routineReview = true;
            review->reject();
        }
    });
    watchdog.start(300);
    submit->click();
    QVERIFY(!routineReview);
    QTRY_VERIFY(QFileInfo::exists(root.filePath("artwork-converted.png")));
    QTRY_COMPARE(panel->windowTitle(), QString("Conversion Results"));
    watchdog.stop();

    ConversionDialog::showBatch();
    QVERIFY(dropConversionSources(panel, { root.filePath("first.png"), broken.fileName() }));
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(submit->text(), QString("Convert 1 Image"));
    bool reviewed = false;
    QTimer response;
    response.setSingleShot(true);
    connect(&response, &QTimer::timeout, panel, [&] {
        auto *review = panel->findChild<QDialog *>("conversionReview");
        if (!review)
            return;
        for (auto *button : review->findChildren<QPushButton *>()) {
            if (button->text() == "Continue Conversion") {
                reviewed = review->width() <= 380 && button->isDefault();
                button->click();
                return;
            }
        }
        review->reject();
    });
    response.start(180);
    submit->click();
    QVERIFY(reviewed);
    QTRY_COMPARE(panel->windowTitle(), QString("Conversion Results"));
    auto *stats = panel->findChild<QLabel *>("conversionResultSummary");
    QVERIFY(stats && stats->text().contains("Saved 1") && stats->text().contains("Skipped 1"));
    const auto *headline = panel->findChild<QLabel *>("conversionResultTitle");
    const auto *rows = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(headline && rows && rows->isVisible());
    QCOMPARE(headline->text(), QString("Conversion Completed with Skipped Files"));
    QVERIFY(rows->item(0)->text().contains("Excluded"));

    const auto portable = QFINDTESTDATA("data/portable-hdr/gain-map.jpg");
    const auto hdr = root.filePath("hdr.jpg");
    QVERIFY(QFile::copy(portable, hdr));
    ConversionDialog::showSingle(hdr, { });
    QTRY_VERIFY(submit->isEnabled() && information->text().contains("HDR brightness"));
    bool hdrReviewed = false;
    QTimer hdrResponse;
    hdrResponse.setSingleShot(true);
    connect(&hdrResponse, &QTimer::timeout, panel, [&] {
        if (auto *review = panel->findChild<QDialog *>("conversionReview")) {
            for (const auto *label : review->findChildren<QLabel *>())
                hdrReviewed |= label->text().contains("HDR brightness");
            review->reject();
        }
    });
    hdrResponse.start(120);
    submit->click();
    QVERIFY(hdrReviewed);
    QVERIFY(root.entryList({ "hdr-converted.*" }, QDir::Files).isEmpty());
}

void WindowBehaviorTests::testConversionFormatAndBatchOptions()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(root.filePath("first.png"), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    auto *unit = panel->findChild<QComboBox *>("conversionUnit");
    auto *quality = panel->findChild<QSpinBox *>("conversionQuality");
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *limit = panel->findChild<QCheckBox *>("conversionLimitEnlargement");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(format && unit && quality && width && limit && sources && submit);
    auto *outputName = panel->findChild<QLineEdit *>("conversionName");
    QVERIFY(outputName);
    QTRY_VERIFY(submit->isEnabled());
    for (const auto &id : { "px", "percent", "cm" }) {
        unit->setCurrentIndex(unit->findData(id));
        format->setCurrentIndex(format->findData("png"));
        QTRY_VERIFY(submit->isEnabled());
        const auto compact = panel->geometry();
        for (const auto &lossy : { "jpg", "webp" }) {
            format->setFocus();
            format->setCurrentIndex(format->findData(lossy));
            QTRY_VERIFY(submit->isEnabled());
            QVERIFY(quality->isVisible());
            QTRY_VERIFY(panel->height() > compact.height());
            QCOMPARE(panel->geometry().topLeft(), compact.topLeft());
            QCOMPARE(panel->width(), compact.width());
            QCOMPARE(unit->mapTo(panel, QPoint()).x(), format->mapTo(panel, QPoint()).x());
            QCOMPARE(panel->focusWidget(), format);
            format->setCurrentIndex(format->findData("png"));
            QTRY_VERIFY(submit->isEnabled());
            QTRY_COMPARE(panel->height(), compact.height());
            QVERIFY(!quality->isVisible());
        }
    }
    unit->setCurrentIndex(unit->findData("px"));
    for (const auto &lossless : { "bmp", "tiff", "gif" }) {
        format->setCurrentIndex(format->findData(lossless));
        QTRY_VERIFY(submit->isEnabled());
        QVERIFY(!quality->isVisible());
        QVERIFY(panel->rect().contains(QRect(submit->mapTo(panel, QPoint()), submit->size())));
    }
    format->setCurrentIndex(format->findData("png"));
    const QString longName = QStringLiteral("Conversion Detail ").repeated(10).trimmed();
    outputName->setText(longName);
    QTRY_VERIFY(submit->isEnabled());
    const auto evidence = qEnvironmentVariable("FOVELLE_UI_EVIDENCE_DIR");
    if (!evidence.isEmpty())
        QVERIFY(panel->grab().save(QDir(evidence).filePath("conversion-single.png")));
    submit->click();
    auto *title = panel->findChild<QLabel *>("conversionResultTitle");
    auto *details = panel->findChild<QToolButton *>("conversionResultDetails");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(title && details && results);
    QTRY_COMPARE(title->text(), QString("Image Converted"));
    QVERIFY(!details->isChecked() && !results->isVisible());
    const int collapsed = panel->height();
    details->click();
    QTRY_VERIFY(results->isVisible() && panel->height() > collapsed);
    QVERIFY(results->height() < 70);
    QCOMPARE(results->count(), 1);
    QVERIFY(results->item(0)->text().startsWith(longName));
    QVERIFY(results->item(0)->text().contains("8 × 6 px"));
    QVERIFY(!results->horizontalScrollBar()->isVisible());
    const auto firstRow = results->visualItemRect(results->item(0));
    QVERIFY(firstRow.isValid());
    QCOMPARE(firstRow.intersected(results->viewport()->rect()).height(), firstRow.height());
    if (!evidence.isEmpty())
        QVERIFY(panel->grab().save(QDir(evidence).filePath("conversion-result.png")));
    for (const auto *widget : panel->findChildren<QWidget *>()) {
        if (widget->isVisible())
            QVERIFY2(widget->toolTip().isEmpty(), qPrintable(widget->objectName()));
    }
    QVERIFY(results->item(0)->toolTip().isEmpty());
    QToolTip::hideText();
    const QPoint itemPoint = results->visualItemRect(results->item(0)).center();
    QHelpEvent hover(QEvent::ToolTip, itemPoint, results->viewport()->mapToGlobal(itemPoint));
    QApplication::sendEvent(results->viewport(), &hover);
    QVERIFY(!QToolTip::isVisible());
    details->click();
    QTRY_COMPARE(panel->height(), collapsed);

    ConversionDialog::showBatch();
    QVERIFY(dropConversionSources(panel, { root.filePath("first.png"), root.filePath("second.png") }));
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->headerItem()->text(1), QString("Source File"));
    QCOMPARE(sources->headerItem()->text(2), QString("Output Dimensions"));
    QCOMPARE(sources->headerItem()->text(3), QString("Est. File Size"));
    QVERIFY(!sources->alternatingRowColors());
    QVERIFY(limit->isVisible() && !limit->isChecked());
    unit->setCurrentIndex(unit->findData("percent"));
    width->setText("50");
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->topLevelItem(0)->text(2), QString("4 × 3"));
    width->setText("200");
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->topLevelItem(0)->text(2), QString("16 × 12"));
    limit->setChecked(true);
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->topLevelItem(0)->text(2), QString("8 × 6"));
    width->clear();
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->topLevelItem(0)->text(2), QString("8 × 6"));

    const auto input = root.filePath("second.png");
    ConversionDialog::showSingle(input, { });
    QTRY_VERIFY(submit->isEnabled());
    QFile changedSource(input);
    QVERIFY(changedSource.open(QIODevice::Append));
    QVERIFY(changedSource.write("changed", 7) == 7);
    changedSource.close();
    submit->click();
    QTRY_COMPARE(title->text(), QString("Conversion Failed"));
    QVERIFY(details->isChecked() && results->isVisible());
    QVERIFY(results->item(0)->text().contains("The source changed"));
    QVERIFY(results->item(0)->toolTip().isEmpty());
}

void WindowBehaviorTests::testUiCatalogsAtRuntime()
{
#ifndef FOVELLE_TRANSLATIONS_DIR
    QFAIL("UI localization acceptance requires compiled translation catalogs");
#else
    const QList<QStringList> languages{
        { "zh_Hans", "参考图", "图像", "版权所有 © 2018", "取消", "全选" },
        { "zh_Hant", "參考圖", "影像", "版權所有 © 2018", "取消", "全選" },
        { "es", "Referencia", "Imagen", "Copyright © 2018", "Cancelar", "Seleccionar todo" },
        { "ja", "基準画像", "画像", "Copyright © 2018", "キャンセル", "すべて選択" }
    };
    const QLocale previousLocale;
    const auto restoreLocale = qScopeGuard([&] { QLocale::setDefault(previousLocale); });
    {
        const ScopedOptionValues option({ { "language", "en" } });
        SettingsManager english;
        QCOMPARE(QLocale().name(), QString("en_US"));
    }
    for (const auto &language : languages) {
        const ScopedOptionValues option({ { "language", language[0] } });
        SettingsManager localizedSettings;
        QCOMPARE(QLocale().name(), QLocale(language[0]).name());
        QTranslator catalog;
        QVERIFY(catalog.load(QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(language[0])));
        QVERIFY(QCoreApplication::installTranslator(&catalog));
        const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&catalog); });
        const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
        QCOMPARE(QCoreApplication::translate("QVComparison", "Reference"), language[1]);
        QVERIFY(QCoreApplication::translate("MainWindow", "Are you sure you want to move %1 to the Trash?")
                        .arg("test.png").contains("test.png"));
        QVAboutDialog about;
        QVInfoDialog info;
        QDialogButtonBox buttons(QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
        QCOMPARE(buttons.button(QDialogButtonBox::Cancel)->text(), language[4]);
        QVERIFY(buttons.button(QDialogButtonBox::RestoreDefaults)->text() != "Restore Defaults");
        QVERIFY(QTextDocumentFragment::fromHtml(about.findChild<QLabel *>("infoLabel2")->text())
                        .toPlainText().startsWith(language[3]));
        QCOMPARE(info.findChild<QLabel *>("fileInfoImageSection")->text(), language[2]);
        info.setInfo({}, QSize(1500, 1000), 0);
        QVERIFY(info.findChild<QLabel *>("dimensionsLabel")->text().contains(
                QLocale().toString(1.5, 'f', 1)));
        const auto urlPrompt = catalog.translate("MainWindow", "URL of a supported image file:");
        QVERIFY(!urlPrompt.isEmpty());
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.pickUrl();
        auto *url = window.findChild<QInputDialog *>();
        QVERIFY(url && url->isVisible());
        QCOMPARE(url->labelText(), urlPrompt);
        QCOMPARE(url->windowTitle(), catalog.translate("MainWindow", "Open URL..."));
        const auto *prompt = url->findChild<QLabel *>();
        QVERIFY(prompt && prompt->width() >= prompt->sizeHint().width());
        url->reject();
        window.close();
        ConversionDialog::showBatch();
        auto *panel = visibleConversionPanel();
        QVERIFY(panel && panel->windowTitle() != "Batch Conversion");
        auto *name = panel->findChild<QLineEdit *>("conversionName");
        QVERIFY(name);
        const std::unique_ptr<QMenu> editMenu(name->createStandardContextMenu());
        const auto *selectAll = editMenu->findChild<QAction *>("select-all");
        QVERIFY(selectAll && selectAll->text().startsWith(language[5]));
        bool foundCancel = false;
        for (const auto *button : panel->findChildren<QPushButton *>())
            foundCancel |= button->isVisible() && button->text() == language[4];
        QVERIFY(foundCancel);
    }
#endif
}

void WindowBehaviorTests::testConversionResultDisclosureHeight()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    const QString destination = QStringList(6, QString("Long conversion destination ").repeated(3)
                                                      .trimmed()).join('/');
    QVERIFY(root.mkpath(destination));
    const QDir output(root.filePath(destination));
    QVERIFY(!conversionRequest(output, output.path()).isEmpty());
    const auto cleanup = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(output.filePath("first.png"), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(submit);
    QTRY_VERIFY(submit->isEnabled());
    submit->click();
    QTRY_COMPARE(panel->windowTitle(), QString("Conversion Results"));
    auto *details = panel->findChild<QToolButton *>("conversionResultDetails");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    auto *location = panel->findChild<QLabel *>("conversionResultLocation");
    QVERIFY(details && results && location);
    QVERIFY(location->text().contains(destination));
    QPushButton *done = nullptr;
    for (auto *button : panel->findChildren<QPushButton *>()) {
        if (button->isVisible() && button->text() == "Done")
            done = button;
    }
    QVERIFY(done);
    for (int width : { 470, 630 }) {
        panel->resize(width, panel->height());
        details->click();
        QTRY_VERIFY(results->isVisible());
        QCoreApplication::processEvents();
        const int expanded = panel->height();
        const int listHeight = results->height();
        const int titleY = location->mapTo(panel, QPoint()).y();
        details->click();
        QTRY_VERIFY(panel->height() < expanded);
        QVERIFY(expanded - panel->height() >= listHeight);
        QCOMPARE(location->mapTo(panel, QPoint()).y(), titleY);
        const int footerGap = done->mapTo(panel, QPoint()).y()
                - details->mapTo(panel, QPoint(0, details->height())).y();
        QVERIFY2(footerGap >= 0 && footerGap <= 25, qPrintable(QString::number(footerGap)));
        const QSize collapsed = panel->size();
        details->click();
        QTRY_COMPARE(panel->height(), expanded);
        details->click();
        QTRY_COMPARE(panel->size(), collapsed);
    }
}

void WindowBehaviorTests::testConversionSizeMeasurementFeedback()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QImage image(2100, 1200, QImage::Format_RGB32);
    image.fill(Qt::blue);
    const auto path = temporary.filePath("measure.png");
    QVERIFY(image.save(path));
    const auto cleanup = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(path, { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();
    auto *target = panel->findChild<QComboBox *>("conversionFormat");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    auto *summary = panel->findChild<QLabel *>("conversionSummary");
    QVERIFY(target && submit && summary);
    const int png = target->findData("png");
    target->setCurrentIndex(png);
    QMetaObject::invokeMethod(target, "activated", Q_ARG(int, png));
    QTRY_VERIFY(submit->isEnabled());
    target->setCurrentIndex(target->findData("bmp"));
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *unit = panel->findChild<QComboBox *>("conversionUnit");
    QVERIFY(unit && width);
    unit->setCurrentIndex(unit->findData("percent"));
    width->setText("50");
    const qint64 bytes = 54 + 3152 * 600;
    const QString expected = QString("Est. file size: %1").arg(QLocale().formattedDataSize(bytes, 1));
    QTRY_VERIFY(submit->isEnabled());
    QTRY_COMPARE(summary->text(), expected);
    QCOMPARE(summary->toolTip(), QLocale().toString(bytes) + " B");
    QTest::qWait(250);
    QCOMPARE(summary->text(), expected);
    QCOMPARE(QDir(temporary.path()).entryList(QDir::Files), QStringList{ "measure.png" });
}

void WindowBehaviorTests::testConversionTimelineRecovery()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QFile file(temporary.filePath("long-loop.gif"));
    const QByteArray bytes = QByteArray::fromBase64(
            "R0lGODlhCAAGAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwH//wAh+QQABAAAACwAAAAACAAGAAAIDgABCBxIsKDBgwgTDgwIACH5BAEIAAEALAAAAAAIAAYAgQAA/wAAAAAAAAAAAAgOAAEIHEiwoMGDCBMODAgAOw==");
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(bytes), bytes.size());
    file.close();
    const auto cleanup = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(file.fileName(), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();
    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    auto *information = panel->findChild<QLabel *>("conversionInlineInformation");
    QVERIFY(format && submit && information);
    QTRY_COMPARE(format->currentData().toString(), QString("webp"));
    QTRY_VERIFY(information->text().contains("Choose a still-image format to save the first frame."));
    QVERIFY(!submit->isEnabled());
    format->setCurrentIndex(format->findData("png"));
    QTRY_VERIFY(submit->isEnabled());
    QTimer confirm;
    confirm.setSingleShot(true);
    connect(&confirm, &QTimer::timeout, panel, [panel] {
        if (auto *dialog = panel->findChild<QDialog *>("conversionReview"))
            dialog->accept();
    });
    confirm.start(150);
    submit->click();
    QTRY_COMPARE(panel->windowTitle(), QString("Conversion Results"));
    QImage output(temporary.filePath("long-loop-converted.png"));
    QCOMPARE(output.size(), QSize(8, 6));
    QCOMPARE(output.pixelColor(4, 3), QColor(Qt::red));
}

void WindowBehaviorTests::testNativeWebpAnimation()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QFile file(temporary.filePath("two.webp"));
    const QByteArray bytes = QByteArray::fromBase64(
            "UklGRoQAAABXRUJQVlA4WAoAAAACAAAABwAABQAAQU5JTQYAAAAAAAAAAwBBTk1GKAAAAAAAAAAAAAcAAAUAAB4AAAJWUDhMDwAAAC8HQAEABxD9j/4HIqL/AQBBTk1GKAAAAAAAAAAAAAcAAAUAAFoAAABWUDhMDwAAAC8HQAEABxDR//4HIqL/AQA=");
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(bytes), bytes.size());
    file.close();
    auto animation = QVCocoaFunctions::createAnimatedImage(file.fileName());
    QVERIFY(animation);
    QCOMPARE(animation->frameCount(), 2);
    QCOMPARE(animation->loopCount(), 2);
    QCOMPARE(animation->frameDelay(0), 30);
    QCOMPARE(animation->frameDelay(1), 90);
    QCOMPARE(animation->frame(0).pixelColor(4, 3), QColor(Qt::red));
    QCOMPARE(animation->frame(1).pixelColor(4, 3), QColor(Qt::blue));
}

void WindowBehaviorTests::testConversionStableGeometry()
{
    QTemporaryDir temporary;
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    const auto cleanup = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showBatch();
    auto *panel = visibleConversionPanel();
    QVERIFY(panel && dropConversionSources(panel, { root.filePath("first.png"), root.filePath("second.png") }));
    auto *source = panel->findChild<QTreeWidget *>("conversionSources");
    auto *unit = panel->findChild<QComboBox *>("conversionUnit");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    auto *lock = panel->findChild<QToolButton *>("conversionLockAspectRatio");
    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    QVERIFY(source && unit && submit && lock && format);
    const auto columns = [&] {
        return qMakePair(source->width(), unit->mapTo(panel, QPoint()).x());
    };
    for (int extra : { 0, 120 }) {
        panel->resize(panel->width() + extra, panel->height());
        QTRY_VERIFY(submit->isEnabled());
        QCoreApplication::processEvents();
        const auto initial = columns();
        const int panelWidth = panel->width();
        for (const auto id : { "percent", "in", "cm", "mm", "px" }) {
            unit->setCurrentIndex(unit->findData(id));
            QTRY_VERIFY(submit->isEnabled());
            QCOMPARE(columns(), initial);
            lock->click();
            format->setCurrentIndex(format->findData(lock->isChecked() ? "jpg" : "png"));
            QTRY_VERIFY(submit->isEnabled());
            QCoreApplication::processEvents();
            QCOMPARE(columns(), initial);
            QCOMPARE(panel->width(), panelWidth);
        }
    }
}

void WindowBehaviorTests::testConversionDimensionLayout_data()
{
    QTest::addColumn<bool>("dark");
    QTest::addColumn<QString>("language");
    QStringList languages{ "en" };
#ifdef FOVELLE_TRANSLATIONS_DIR
    languages << "zh_Hans" << "zh_Hant" << "es" << "ja";
#endif
    for (const auto &language : languages) {
        QTest::newRow(qPrintable(language + "-light")) << false << language;
        QTest::newRow(qPrintable(language + "-dark")) << true << language;
    }
}

void WindowBehaviorTests::testConversionDimensionLayout()
{
    QFETCH(bool, dark);
    QFETCH(QString, language);
#ifdef FOVELLE_TRANSLATIONS_DIR
    QTranslator catalog;
    if (language != "en") {
        QVERIFY(catalog.load(QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(language)));
        QVERIFY(QCoreApplication::installTranslator(&catalog));
    }
    const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&catalog); });
#endif
    const auto translate = [](const char *text) {
        return QCoreApplication::translate("ConversionDialog", text);
    };
    ScopedOptionValues options({ { "theme", static_cast<int>(dark ? Qv::Theme::Dark
                                                                 : Qv::Theme::Light) } });
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(root.filePath("first.png"), { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();
    for (bool batch : { false, true }) {
        if (batch)
            ConversionDialog::showBatch();
        for (const char *id : { "conversionSize", "conversionPercentage", "conversionResetSize" })
            QVERIFY(!panel->findChild<QWidget *>(id));
        QVERIFY(!panel->findChild<QCheckBox *>("conversionLockAspectRatio"));
        auto *width = panel->findChild<QLineEdit *>("conversionWidth");
        auto *height = panel->findChild<QLineEdit *>("conversionHeight");
        auto *unit = panel->findChild<QComboBox *>("conversionUnit");
        auto *lock = panel->findChild<QToolButton *>("conversionLockAspectRatio");
        QVERIFY(width && height && unit && lock);
        QVERIFY(lock->isCheckable() && lock->isChecked());
        QCOMPARE(lock->accessibleName(), translate("Lock aspect ratio"));
        QCOMPARE(lock->toolTip(), translate("Unlock aspect ratio"));
        QVERIFY(language == "en" || lock->toolTip() != "Unlock aspect ratio");
        QCOMPARE(width->placeholderText(), translate("Auto"));
        QCOMPARE(height->placeholderText(), translate("Auto"));
        QCOMPARE(unit->currentData().toString(), QString("px"));
        QCOMPARE(unit->count(), 5);
        QTRY_COMPARE(panel->width(), batch ? 830 : 510);
        if (batch)
            QCOMPARE(panel->height(), 500);
        const auto bounds = [panel](QWidget *widget) {
            return QRect(widget->mapTo(panel, QPoint()), widget->size());
        };
        const auto left = bounds(width), right = bounds(height), middle = bounds(lock);
        QVERIFY(width->isVisible() && height->isVisible() && lock->isVisible());
        QVERIFY(left.width() >= 96 && right.width() >= 96);
        QVERIFY(qAbs(left.width() - right.width()) <= 1);
        QVERIFY(left.right() < middle.left() && middle.right() < right.left());
        QVERIFY(qAbs(left.center().y() - middle.center().y()) <= 1);
        QCOMPARE(left.center().y(), right.center().y());
        QVERIFY(bounds(unit).top() > middle.bottom());
        for (auto *label : panel->findChildren<QLabel *>()) {
            if (label->buddy() == width || label->buddy() == height) {
                QVERIFY(bounds(label).bottom() < bounds(label->buddy()).top());
                QVERIFY(label->width() >= label->sizeHint().width());
            }
        }
        const auto closed = lock->icon().pixmap(16).toImage();
        QVERIFY(!closed.isNull());
        const auto evidence = qEnvironmentVariable("FOVELLE_UI_EVIDENCE_DIR");
        const auto capture = [&](const QString &state) {
            if (evidence.isEmpty())
                return true;
            const auto file = QString("dimensions-%1-%2-%3-%4.png")
                                      .arg(language, batch ? "batch" : "single",
                                           dark ? "dark" : "light", state);
            return panel->grab().save(QDir(evidence).filePath(file));
        };
        QVERIFY(capture("locked"));
        lock->click();
        QCOMPARE(lock->toolTip(), translate("Lock aspect ratio"));
        QVERIFY(!lock->isChecked() && lock->icon().pixmap(16).toImage() != closed);
        QCOMPARE(bounds(lock), middle);
        QVERIFY(capture("unlocked"));
        lock->click();
        unit->setCurrentIndex(unit->findData("cm"));
        panel->layout()->activate();
        QCOMPARE(bounds(width), left);
        QCOMPARE(bounds(height), right);
        QVERIFY(unit->width() >= unit->minimumSizeHint().width());
        QCOMPARE(panel->width(), batch ? 830 : 510);
        unit->setCurrentIndex(unit->findData("px"));
    }
}

void WindowBehaviorTests::testConversionBatchSuffix()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    const QString landscape = root.filePath("landscape.png");
    const QString portrait = root.filePath("portrait.png");
    const QString square = root.filePath("square.png");
    for (const auto &imageSpec : { qMakePair(landscape, QSize(120, 80)),
                                  qMakePair(portrait, QSize(80, 120)),
                                  qMakePair(square, QSize(100, 100)) }) {
        QImage image(imageSpec.second, QImage::Format_RGBA8888);
        image.fill(Qt::transparent);
        QVERIFY(image.save(imageSpec.first));
    }
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showBatch();
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *suffix = panel->findChild<QLineEdit *>("conversionName");
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    auto *inlineInfo = panel->findChild<QLabel *>("conversionInlineInformation");
    auto *summary = panel->findChild<QLabel *>("conversionSummary");
    QVERIFY(suffix && sources && submit && inlineInfo && summary);
    QVERIFY(dropConversionSources(panel, { landscape, portrait, square }));
    suffix->setText("-first");
    QTRY_COMPARE(summary->text(), QString("Inspecting sources…"));
    QTest::qWait(190);
    suffix->setText("-second");
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(sources->columnCount(), 4);
    QCOMPARE(sources->headerItem()->text(1), QString("Source File"));
    for (int i = 0; i < sources->topLevelItemCount(); ++i) {
        const auto *row = sources->topLevelItem(i);
        QVERIFY(!row->icon(0).isNull() && row->icon(1).isNull());
        QVERIFY(row->textAlignment(1) & Qt::AlignLeft);
        QVERIFY(!row->text(2).isEmpty() && !row->text(3).isEmpty());
        QVERIFY(!row->toolTip(1).contains("-second"));
    }
    for (auto *label : panel->findChildren<QLabel *>())
        QVERIFY(!label->isVisible() || !label->text().startsWith("Output:"));

    QFile occupied(root.filePath("landscape-final.png"));
    QVERIFY(occupied.open(QIODevice::WriteOnly));
    QCOMPARE(occupied.write("occupied"), 8);
    occupied.close();

    auto *selected = sources->topLevelItem(1);
    sources->setCurrentItem(selected);
    const QString geometry = selected->text(2);
    const QString estimate = selected->text(3);
    QTest::qWait(250);
    QSignalSpy changed(sources->model(), &QAbstractItemModel::dataChanged);
    QSignalSpy removed(sources->model(), &QAbstractItemModel::rowsRemoved);
    suffix->setText("-bad/name");
    QVERIFY(!submit->isEnabled());
    QTRY_VERIFY(summary->text().contains("file name suffix"));
    QCOMPARE(sources->currentItem(), selected);
    QCOMPARE(selected->text(2), geometry);
    QCOMPARE(selected->text(3), estimate);
    suffix->setText("-transient");
    suffix->setText("-final");
    QVERIFY(!submit->isEnabled());
    QTRY_VERIFY(submit->isEnabled());
    QVERIFY(inlineInfo->text().contains("numbered suffix"));
    QCOMPARE(changed.count(), 0);
    QCOMPARE(removed.count(), 0);
    QCOMPARE(sources->currentItem(), selected);
    QCOMPARE(selected->text(2), geometry);
    QCOMPARE(selected->text(3), estimate);
    submit->click();
    QTRY_COMPARE(panel->windowTitle(), QString("Conversion Results"));
    QTRY_VERIFY(QFileInfo::exists(root.filePath("landscape-final-2.png")));
    QVERIFY(QFileInfo::exists(root.filePath("portrait-final.png")));
    QVERIFY(QFileInfo::exists(root.filePath("square-final.png")));
    QVERIFY(!QFileInfo::exists(root.filePath("portrait-transient.png")));
    QVERIFY(occupied.open(QIODevice::ReadOnly));
    QCOMPARE(occupied.readAll(), QByteArray("occupied"));
}

void WindowBehaviorTests::testConversionWindowScreenshots()
{
    const auto destination = qEnvironmentVariable("FOVELLE_CONVERSION_SCREENSHOTS");
    if (destination.isEmpty())
        QSKIP("Set FOVELLE_CONVERSION_SCREENSHOTS to a fresh capture directory.");
    QVERIFY(QDir().mkpath(destination));
    const QDir screenshots(destination);
    const auto capture = [&screenshots](QWidget *window, const QString &name) {
        if (!window->windowHandle())
            return false;
        const int number = nativeWindowNumber(window->windowHandle());
        const auto path = screenshots.filePath(name);
        if (number <= 0 || QFileInfo::exists(path))
            return false;
        const int status = QProcess::execute("/usr/sbin/screencapture",
                    { "-x", "-o", "-a", "-l", QString::number(number), path });
        QImageReader image(path);
        const auto captured = image.read();
        if (status != 0 || captured.width() < 300 || captured.height() < 120)
            return false;
        qInfo().noquote() << name << captured.size();
        return true;
    };

    ScopedOptionValues display({ { "language", "zh_Hans" }, { "theme", int(Qv::Theme::Dark) } });
    QTranslator screenshotLanguage;
    const QString catalog = QDir(QCoreApplication::applicationDirPath())
                                    .filePath("../qview_zh_Hans.qm");
    QVERIFY(screenshotLanguage.load(catalog));
    QCoreApplication::installTranslator(&screenshotLanguage);
    const auto clearLanguage =
            qScopeGuard([&] { QCoreApplication::removeTranslator(&screenshotLanguage); });
    QTemporaryDir temporary(QDir::temp().filePath("Conversions-XXXXXX"));
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(root.mkdir("Samples"));
    QImage artwork(1200, 800, QImage::Format_RGBA8888);
    artwork.fill(Qt::transparent);
    QPainter painter(&artwork);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor("#51438c"));
    painter.drawRoundedRect(QRectF(110, 106, 980, 588), 106, 106);
    painter.setBrush(QColor("#ffb777"));
    painter.drawEllipse(QRectF(400, 200, 400, 400));
    painter.end();
    const QString original = root.filePath("Transparent artwork.png");
    QVERIFY(artwork.save(original));
    QStringList batch;
    for (int row = 1; row <= 36; ++row) {
        QImage sample(1200, 800, QImage::Format_RGB32);
        sample.fill(QColor::fromHsv(190 + row, 105, 172));
        QPainter shape(&sample);
        shape.fillRect(QRect(75, 95, 370, 290), QColor("#e6b07a"));
        shape.end();
        const QString path = root.filePath(QString("Samples/Photo %1.png").arg(row, 2, 10, QChar('0')));
        QVERIFY(sample.save(path));
        batch.append(path);
    }
    QFile broken(root.filePath("Samples/Unreadable.png"));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    QVERIFY(broken.write("not an image") > 0);
    broken.close();
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });

    ConversionDialog::showSingle(original, { });
    QTRY_VERIFY(visibleConversionPanel());
    auto *panel = visibleConversionPanel();

    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    auto *progress = panel->findChild<QProgressBar *>("conversionProgress");
    auto *headline = panel->findChild<QLabel *>("conversionResultTitle");
    auto *stats = panel->findChild<QLabel *>("conversionResultSummary");
    QVERIFY(submit && progress && headline && stats);
    QTRY_VERIFY(submit->isEnabled());
    QCOMPARE(panel->windowTitle(), QString("格式转换"));
    QTest::qWait(180);
    QVERIFY(capture(panel, "01-单图转换.png"));

    ConversionDialog::showBatch();
    QVERIFY(dropConversionSources(panel, batch));
    QTRY_VERIFY_WITH_TIMEOUT(submit->isEnabled(), 10000);
    QTest::qWait(180);
    QCOMPARE(panel->windowTitle(), QString("批量转换"));
    QVERIFY(capture(panel, "02-批量转换.png"));
    submit->click();
    QTRY_VERIFY(progress->isVisible() && progress->value() >= 4 && progress->value() < progress->maximum());
    QTest::qWait(90);
    QVERIFY(progress->isVisible());
    QVERIFY(capture(panel, "03-转换进度.png"));
    QTRY_VERIFY_WITH_TIMEOUT(headline->isVisible() && stats->text().contains("36"), 12000);
    QTest::qWait(180);
    QCOMPARE(panel->windowTitle(), QString("转换结果"));
    QVERIFY(capture(panel, "04-转换结果.png"));

    ConversionDialog::showBatch();
    QVERIFY(dropConversionSources(panel, { batch.first(), broken.fileName() }));
    QTRY_VERIFY(submit->isEnabled());
    bool photographed = false;
    QTimer response;
    response.setSingleShot(true);
    connect(&response, &QTimer::timeout, panel, [&] {
        if (auto *review = panel->findChild<QDialog *>("conversionReview")) {
            photographed = review->windowTitle() == "确认格式转换"
                    && capture(review, "05-转换确认.png");
            review->reject();
        }
    });
    response.start(350);
    submit->click();
    QVERIFY(photographed);
}
