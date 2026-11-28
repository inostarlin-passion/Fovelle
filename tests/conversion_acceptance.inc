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
                                          [&](int done, int total) {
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
                                           [&](int done, int total) {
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
} // namespace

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
    auto *sources = panel->findChild<QListWidget *>("conversionSources");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(name && limit && sources && results);
    QTRY_COMPARE(name->accessibleName(), QString("File Name"));
    QCOMPARE(panel->windowTitle(), QString("Format Conversion"));
    QVERIFY(!limit->isVisible());
    for (auto *button : panel->findChildren<QPushButton *>())
        QVERIFY(!button->isVisible() || !button->text().contains("batch", Qt::CaseInsensitive));
    for (auto *group : panel->findChildren<QGroupBox *>())
        QVERIFY(group->title() != "Advanced Options");
    QTRY_VERIFY(sources->item(0)->text().contains("Estimated"));
    QVERIFY(!sources->item(0)->text().contains("output(s)"));

    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    QVERIFY(format);
    format->setCurrentIndex(format->findData("bmp"));
    QTRY_VERIFY(sources->item(0)->text().contains(QLocale().formattedDataSize(198, 1)));

    auto *size = panel->findChild<QComboBox *>("conversionSize");
    auto *unit = panel->findChild<QComboBox *>("conversionUnit");
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    QVERIFY(size && unit && width && height);
    size->setCurrentIndex(size->findData("custom"));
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
    QTRY_VERIFY(sources->item(0)->text().contains(QLocale().formattedDataSize(5238, 1)));

    ActionManager::actionTriggered(manager.getAction("batchconvert"), &window);
    QTRY_COMPARE(name->accessibleName(), QString("File Name Suffix"));
    QVERIFY(limit->isVisible());
    for (auto *list : { sources, results }) {
        QCOMPARE(list->minimumHeight(), 200);
        QCOMPARE(list->maximumHeight(), 200);
    }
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
    ConversionDialog::showSingle(root.filePath("first.png"), { }, -1);
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *size = panel->findChild<QComboBox *>("conversionSize");
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    auto *lock = panel->findChild<QCheckBox *>("conversionLockAspectRatio");
    auto *sources = panel->findChild<QListWidget *>("conversionSources");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(size && width && height && lock && sources && convert && results);
    size->setCurrentIndex(size->findData("custom"));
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
    QTRY_VERIFY(sources->item(0)->text().contains("8 × 6"));

    QTest::keyClicks(width, "4");
    QCOMPARE(height->placeholderText(), QString("3"));
    QTRY_VERIFY(sources->item(0)->text().contains("4 × 3"));
    QTest::keyClicks(height, "4");
    QVERIFY(width->text().isEmpty());
    QCOMPARE(width->placeholderText(), QString("5"));
    QTRY_VERIFY(sources->item(0)->text().contains("5 × 4"));

    lock->click();
    QCOMPARE(width->text(), QString("5"));
    QCOMPARE(height->text(), QString("4"));
    width->setText("7");
    QTRY_VERIFY(sources->item(0)->text().contains("7 × 4"));
    lock->click();
    QCOMPARE(width->text(), QString("7"));
    QCOMPARE(height->placeholderText(), QString("5"));
    width->selectAll();
    QTest::keyClick(width, Qt::Key_Backspace);
    QCOMPARE(height->placeholderText(), QString("Auto"));
    QTRY_VERIFY(sources->item(0)->text().contains("8 × 6"));

    QTest::keyClicks(width, "4");
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_VERIFY(results->isVisible() && results->count() == 1);
    const auto *result = results->item(0);
    QVERIFY2(result->text().contains("Saved"), qPrintable(result->text()));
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
    ConversionDialog::showSingle(path, { }, -1);
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *size = panel->findChild<QComboBox *>("conversionSize");
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(size && width && height && convert && results);
    QTRY_VERIFY(convert->isEnabled());
    size->setCurrentIndex(size->findData("custom"));
    QTest::keyClicks(width, "2000");
    QCOMPARE(height->placeholderText(), QString("1808"));
    QTest::keyClicks(height, "3000");
    QCOMPARE(width->placeholderText(), QString("3318"));
    QCOMPARE(height->text(), QString("3000"));
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_VERIFY(results->isVisible() && results->count() == 1);
    const auto *result = results->item(0);
    QVERIFY2(result->text().contains("Saved"), qPrintable(result->text()));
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
    QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(panel, &enter);
    if (!enter.isAccepted())
        return false;
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(panel, &drop);
    return drop.isAccepted();
}
} // namespace

void WindowBehaviorTests::testConversionSharedLayout()
{
    QTemporaryDir temporary;
    QTemporaryDir other;
    QVERIFY(temporary.isValid() && other.isValid());
    const QDir root(temporary.path());
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    QVERIFY(!conversionRequest(QDir(other.path()), other.path()).isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(root.filePath("first.png"), { }, -1);
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *directory = panel->findChild<QLineEdit *>("conversionDirectory");
    auto *name = panel->findChild<QLineEdit *>("conversionName");
    auto *saveLabel = panel->findChild<QLabel *>("conversionSaveToLabel");
    auto *nameLabel = panel->findChild<QLabel *>("conversionNameLabel");
    auto *sources = panel->findChild<QListWidget *>("conversionSources");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(directory && name && saveLabel && nameLabel && sources && results && convert);
    panel->resize(720, 620);
    QTRY_VERIFY(convert->isEnabled());
    QCOMPARE(directory->text(), root.path());
    QCOMPARE(saveLabel->text(), QString("Save to"));
    QCOMPARE(nameLabel->text(), QString("File Name"));
    const auto fieldGeometry = [](const QWidget *widget) {
        return QRect(widget->x(), 0, widget->width(), widget->height());
    };
    const QRect singleDirectory = fieldGeometry(directory);
    const QRect singleName = fieldGeometry(name);
    const QRect singleSaveLabel = fieldGeometry(saveLabel);
    const QRect singleNameLabel = fieldGeometry(nameLabel);
    const QFont singleFont = directory->font();
    panel->resize(720, 730);
    QTRY_COMPARE(sources->height(), 200);
    convert->click();
    QTRY_VERIFY(results->isVisible());
    QCOMPARE(results->height(), 200);

    ConversionDialog::showBatch();
    panel->resize(720, 620);
    QStringList paths;
    for (int i = 0; i < 16; ++i) {
        const QString duplicate = root.filePath(QString("source-%1.png").arg(i));
        QVERIFY(QFile::copy(root.filePath("second.png"), duplicate));
        paths.append(duplicate);
    }
    QVERIFY(dropConversionSources(panel, paths));
    QTRY_VERIFY(convert->isEnabled());
    QCOMPARE(directory->text(), root.path());
    QCOMPARE(nameLabel->text(), QString("File Name Suffix"));
    QVERIFY(directory->isReadOnly() && !name->isReadOnly());
    QCOMPARE(fieldGeometry(directory), singleDirectory);
    QCOMPARE(fieldGeometry(name), singleName);
    QCOMPARE(fieldGeometry(saveLabel), singleSaveLabel);
    QCOMPARE(fieldGeometry(nameLabel), singleNameLabel);
    QCOMPARE(directory->font(), singleFont);
    QTRY_VERIFY(sources->verticalScrollBar()->maximum() > 0);
    QTRY_COMPARE(sources->height(), 200);
    panel->resize(720, 730);
    QTRY_COMPARE(sources->height(), 200);

    QVERIFY(dropConversionSources(panel, { other.filePath("first.png") }));
    QTRY_VERIFY(directory->text().isEmpty() && !convert->isEnabled());
    sources->setCurrentRow(sources->count() - 1);
    for (auto *button : panel->findChildren<QPushButton *>()) {
        if (button->text() == "Remove Selected")
            button->click();
    }
    QTRY_VERIFY(convert->isEnabled());
    QCOMPARE(directory->text(), root.path());
    convert->click();
    QTRY_VERIFY_WITH_TIMEOUT(results->isVisible() && results->count() == 16, 10000);
    QCOMPARE(results->height(), 200);
    QVERIFY(results->verticalScrollBar()->maximum() > 0);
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
    ConversionDialog::showSingle(root.filePath("first.png"), { }, -1);
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *size = panel->findChild<QComboBox *>("conversionSize");
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *height = panel->findChild<QLineEdit *>("conversionHeight");
    auto *lock = panel->findChild<QCheckBox *>("conversionLockAspectRatio");
    auto *reset = panel->findChild<QPushButton *>("conversionResetSize");
    auto *sources = panel->findChild<QListWidget *>("conversionSources");
    auto *limit = panel->findChild<QCheckBox *>("conversionLimitEnlargement");
    QVERIFY(size && width && height && lock && reset && sources && limit);
    auto *unit = panel->findChild<QComboBox *>("conversionUnit");
    QVERIFY(unit);
    size->setCurrentIndex(size->findData("custom"));
    width->setText("12");
    QTRY_VERIFY(sources->item(0)->text().contains("12 × 9"));
    QCOMPARE(height->placeholderText(), QString("9"));
    size->setCurrentIndex(size->findData("original"));
    QTRY_VERIFY(sources->item(0)->text().contains("8 × 6"));
    size->setCurrentIndex(size->findData("percent"));
    QTRY_VERIFY(sources->item(0)->text().contains("8 × 6"));
    size->setCurrentIndex(size->findData("custom"));
    QTRY_VERIFY(sources->item(0)->text().contains("12 × 9"));

    ConversionDialog::showSingle(root.filePath("portrait.png"), { }, -1);
    QTRY_VERIFY(sources->item(0)->text().contains("12 × 16"));
    QCOMPARE(height->placeholderText(), QString("16"));

    QImage landscape(16, 12, QImage::Format_RGB32);
    landscape.fill(Qt::blue);
    QVERIFY(landscape.save(root.filePath("landscape.png")));
    ConversionDialog::showBatch();
    QCOMPARE(size->currentData().toString(), QString("custom"));
    QCOMPARE(width->text(), QString("12"));
    QVERIFY(lock->isChecked() && !limit->isChecked());
    QVERIFY(dropConversionSources(panel, { root.filePath("first.png"),
                                           root.filePath("landscape.png") }));
    QTRY_COMPARE(height->placeholderText(), QString("9"));
    width->setText("16");
    QCOMPARE(height->placeholderText(), QString("12"));
    QVERIFY(dropConversionSources(panel, { root.filePath("portrait.png") }));
    QTRY_VERIFY(sources->item(2)->text().contains("16 × 21"));
    QCOMPARE(height->placeholderText(), QString("Auto"));
    height->setText("12");
    QTRY_VERIFY(sources->item(0)->text().contains("16 × 12"));
    QTRY_VERIFY(sources->item(2)->text().contains("9 × 12"));
    QCOMPARE(width->placeholderText(), QString("Auto"));
    unit->setCurrentIndex(unit->findData("percent"));
    height->setText("150");
    QCOMPARE(QLocale().toDouble(width->placeholderText()), 150.0);
    QTRY_VERIFY(sources->item(2)->text().contains("9 × 12"));

    reset->click();
    QVERIFY(width->text().isEmpty() && height->text().isEmpty() && lock->isChecked());
    QCOMPARE(width->placeholderText(), QString("Auto"));
    QTRY_VERIFY(sources->item(2)->text().contains("6 × 8"));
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
    auto *size = panel->findChild<QComboBox *>("conversionSize");
    auto *width = panel->findChild<QLineEdit *>("conversionWidth");
    auto *name = panel->findChild<QLineEdit *>("conversionName");
    auto *sources = panel->findChild<QListWidget *>("conversionSources");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(size && width && name && sources && convert);
    size->setCurrentIndex(size->findData("custom"));
    width->setText("4");
    QCOMPARE(sources->count(), 0);
    QVERIFY(width->isEnabled() && !convert->isEnabled());

    ConversionDialog::showSingle(root.filePath("first.png"), { }, -1);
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
    width->setText("40000");
    QTRY_VERIFY(sources->item(0)->text().contains("limit"));
    QVERIFY(!convert->isEnabled());

    width->setFocus();
    width->setText(" 0004 ");
    name->setFocus();
    QTRY_COMPARE(width->text(), QString("4"));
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
    ConversionDialog::showSingle(source, { }, -1);
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *format = panel->findChild<QComboBox *>("conversionFormat");
    auto *slider = panel->findChild<QSlider *>();
    auto *quality = panel->findChild<QSpinBox *>("conversionQuality");
    auto *sources = panel->findChild<QListWidget *>("conversionSources");
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QVERIFY(format && slider && quality && sources && convert && results);
    QTRY_COMPARE(format->currentData().toString(), QString("jpg"));
    QTRY_VERIFY(slider->isEnabled() && convert->isEnabled());
    const QString initial = sources->item(0)->text();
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
    QTRY_VERIFY(sources->item(0)->text() != initial);
    const int dragged = slider->value();

    format->setCurrentIndex(format->findData("webp"));
    QCOMPARE(quality->value(), 85);
    quality->setValue(73);
    QCOMPARE(slider->value(), 73);
    format->setCurrentIndex(format->findData("png"));
    QVERIFY(!slider->isEnabled() && !quality->isEnabled());
    format->setCurrentIndex(format->findData("webp"));
    QCOMPARE(slider->value(), 73);
    format->setCurrentIndex(format->findData("jpg"));
    QCOMPARE(slider->value(), dragged);
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_VERIFY(results->isVisible() && results->count() == 1);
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
    QVERIFY(!conversionRequest(root, root.path()).isEmpty());
    const auto closePanel = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showSingle(root.filePath("first.png"), { }, -1);
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *convert = panel->findChild<QPushButton *>("submitConversion");
    auto *results = panel->findChild<QListWidget *>("conversionResults");
    QPushButton *open = nullptr;
    for (auto *button : panel->findChildren<QPushButton *>()) {
        if (button->text() == "Open Output")
            open = button;
    }
    QVERIFY(convert && results && open);
    QTRY_VERIFY(convert->isEnabled());
    convert->click();
    QTRY_VERIFY(open->isVisible() && open->isEnabled());
    const auto *item = results->currentItem();
    QVERIFY(item);
    const QString path = item->data(Qt::UserRole).toString();
    QVERIFY(!path.isEmpty());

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
