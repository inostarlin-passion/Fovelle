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

void WindowBehaviorTests::testConversionRename()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QDir root(temporary.path());
    QVERIFY(root.mkdir("out"));
    const QDir destination(root.filePath("out"));
    auto request = conversionRequest(root, destination.path());
    request.insert("sources", QJsonArray{ root.filePath("first.png") });
    request.insert("conflict", "ask");
    QFile existing(destination.filePath("first-converted.png"));
    QVERIFY(existing.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    QCOMPARE(existing.write("existing"), 8);
    existing.close();
    const std::atomic_bool cancel{ false };
    auto plan = ImageConversion::preflight(request, cancel);
    const auto first = ImageConversion::execute(plan, cancel).value("results").toArray();
    QCOMPARE(first.size(), 1);
    QCOMPARE(first.first().toObject().value("error").toString(), QString("name-conflict"));
    QVERIFY(!ImageConversion::renameOutput(plan, 0, 0, "../parent.png"));
    QVERIFY(ImageConversion::renameOutput(plan, 0, 0, "selected.jpeg"));
    const auto retry = ImageConversion::execute(plan, cancel).value("results").toArray();
    QCOMPARE(retry.size(), 1);
    QCOMPARE(retry.first().toObject().value("name").toString(), QString("selected.png"));
    QCOMPARE(retry.first().toObject().value("status").toString(), QString("published"));
    QVERIFY(existing.open(QIODevice::ReadOnly));
    QCOMPARE(existing.readAll(), QByteArray("existing"));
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
    auto *width = panel->findChild<QDoubleSpinBox *>("conversionWidth");
    auto *height = panel->findChild<QDoubleSpinBox *>("conversionHeight");
    QVERIFY(size && unit && width && height);
    size->setCurrentIndex(size->findData("custom"));
    unit->setCurrentIndex(unit->findData("px"));
    height->setValue(15);
    QTRY_COMPARE(width->value(), 20.0);
    width->setValue(16);
    QTRY_COMPARE(height->value(), 12.0);
    unit->setCurrentIndex(unit->findData("in"));
    QTRY_VERIFY(qAbs(width->value() - 16.0 / 96) < 0.0001);
    width->setValue(0.001);
    unit->setCurrentIndex(unit->findData("px"));
    QTRY_COMPARE(width->value(), 1.0);
    QTRY_COMPARE(height->value(), 1.0);
    width->setValue(48);
    QTRY_VERIFY(sources->item(0)->text().contains(QLocale().formattedDataSize(5238, 1)));

    ActionManager::actionTriggered(manager.getAction("batchconvert"), &window);
    QTRY_COMPARE(name->accessibleName(), QString("File Name Suffix"));
    QVERIFY(limit->isVisible());
    for (auto *list : { sources, results }) {
        QCOMPARE(list->minimumHeight(), 140);
        QCOMPARE(list->maximumHeight(), 280);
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
