// Exercise the same window actions and worker delivery paths used by Cocoa.
void WindowBehaviorTests::testComparisonInfoTracksPane()
{
    CompareFixture fixture;
    ReviewWindowScope scope(fixture.window);
    auto &window = fixture.window;
    window.openFile(fixture.first);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    window.toggleComparison();
    QVERIFY(fixture.select(fixture.second));
    QTRY_VERIFY(fixture.ready(fixture.second));
    window.comparison->activate(fixture.candidate());
    window.showFileInfo();
    auto *name = window.findChild<QVInfoDialog *>()->findChild<QLabel *>("nameLabel");
    QVERIFY(name);
    QTRY_COMPARE_WITH_TIMEOUT(name->text(), QStringLiteral("b.bmp"), 1000);
    window.comparison->activate(fixture.reference());
    QTRY_COMPARE(name->text(), QStringLiteral("a.bmp"));
    window.comparison->activate(fixture.candidate());
    QTRY_COMPARE(name->text(), QStringLiteral("b.bmp"));
    const auto other = fixture.writeImage("other/c.bmp", { 23, 35 }, Qt::cyan);
    QVERIFY(fixture.select(other));
    QTRY_COMPARE(name->text(), QStringLiteral("c.bmp"));
    window.leaveComparison();
    QTRY_COMPARE(name->text(), QStringLiteral("a.bmp"));
}

void WindowBehaviorTests::testComparisonOpenWithTracksPane()
{
    CompareFixture fixture;
    ReviewWindowScope scope(fixture.window);
    auto &window = fixture.window;
    window.openWithItemProvider = [](const QString &path) {
        OpenWith::OpenWithItem item;
        item.name = path;
        return QList<OpenWith::OpenWithItem>{ item };
    };
    window.openFile(fixture.first);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    window.toggleComparison();
    QVERIFY(fixture.select(fixture.second));
    QTRY_VERIFY(fixture.ready(fixture.second));
    window.comparison->activate(fixture.candidate());
    window.requestPopulateOpenWithMenu();
    auto *action = fixture.action("openwith0");
    QVERIFY(action);
    QTRY_VERIFY(!window.openWithTicket);
    QCOMPARE(action->text(), fixture.second);
    window.comparison->activate(fixture.reference());
    QVERIFY(!action->isVisible());
    window.requestPopulateOpenWithMenu();
    QTRY_COMPARE(action->text(), fixture.first);
}

void WindowBehaviorTests::testRecentExitsComparison()
{
    ScopedOptionValues enabled({ { "saverecents", true } });
    RecentFilesScope recent;
    CompareFixture fixture;
    ReviewWindowScope scope(fixture.window);
    auto &window = fixture.window;
    window.openFile(fixture.first);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    window.toggleComparison();
    QVERIFY(window.isComparing());
    recent.actions.addFileToRecentsList(QFileInfo(fixture.second));
    window.openRecent(0);
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.second);
    QVERIFY(!window.isComparing());
}

void WindowBehaviorTests::testDownloadDocumentState_data()
{
    QTest::addColumn<QString>("operation");
    for (const auto *name : { "history", "session", "paste", "rename", "undo" })
        QTest::newRow(name) << QString::fromLatin1(name);
}

void WindowBehaviorTests::testDownloadDocumentState()
{
    QFETCH(QString, operation);
    ScopedOptionValues enabled({ { "saverecents", true } });
    RecentFilesScope recent;
    RemediationHttpServer server;
    server.body = ioImageBytes(Qt::blue, "PNG");
    MainWindow window;
    ReviewWindowScope scope(window);
    QTemporaryDir dir;
    const auto local = createTestImage(dir, "local", Qt::red);
    window.openFile(local);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    QCOMPARE(window.getSessionState().value("path").toString(), local);
    QCOMPARE(recent.actions.getRecentsList().size(), 1);
    window.openUrl(server.url());
    auto *view = window.graphicsView;
    QTRY_VERIFY(view->getSourceLifetime());
    const auto path = window.getCurrentFileDetails().fileInfo.absoluteFilePath();
    QVERIFY(QFile::exists(path));
    if (operation == "history") {
        QCOMPARE(recent.actions.getRecentsList().size(), 1);
        QCOMPARE(recent.actions.getRecentsList().first().filePath, local);
    } else if (operation == "session") {
        QVERIFY(!window.getSessionState().contains("path"));
    } else if (operation == "paste") {
        MainWindow receiver;
        ReviewWindowScope receiverScope(receiver);
        std::unique_ptr<QMimeData> mime(view->getMimeData());
        QVERIFY(receiver.graphicsView->loadMimeData(mime.get()));
        QTRY_VERIFY(receiver.getIsPixmapLoaded());
        mime.reset();
        window.openFile(local);
        QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), local);
        QVERIFY(receiver.graphicsView->getSourceLifetime());
        QVERIFY(QFile::exists(path));
        receiver.reloadFile();
        QTRY_VERIFY(!receiver.graphicsView->thumbnailImageCore().thumbnailNavigationBusy());
        QVERIFY(receiver.getIsPixmapLoaded());
        receiver.graphicsView->closeImage();
        QTRY_VERIFY(!QFile::exists(path));
    } else if (operation == "rename") {
        window.rename();
        auto *dialog = window.findChild<QVRenameDialog *>();
        QVERIFY(dialog);
        dialog->setTextValue("new.png");
        dialog->done(QDialog::Accepted);
        QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.fileName(), QStringLiteral("new.png"));
        QVERIFY(view->getSourceLifetime());
        QVERIFY(window.getCurrentFileDetails().fileInfo.exists());
    } else {
        const auto cleanup = qScopeGuard([&] {
            for (const auto &entry : std::as_const(window.lastDeletedFiles))
                QFile::remove(entry.pathInTrash);
        });
        window.deleteFile(false);
        QCOMPARE(window.lastDeletedFiles.size(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(path), 2000);
        QVERIFY(QvAsync::drain(5000));
        QVERIFY(QFileInfo(path).absoluteDir().exists());
        window.undoDelete();
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 2000);
        QVERIFY(view->getSourceLifetime());
        QVERIFY(QFile::exists(path));
    }
}

void WindowBehaviorTests::testImageDropAcceptance()
{
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    auto *viewport = window.graphicsView->viewport();
    QImage image(13, 17, QImage::Format_RGB32);
    image.fill(Qt::cyan);
    QMimeData mime;
    mime.setImageData(image);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF point(10, 10);
#else
    const QPoint point(10, 10);
#endif
    QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &drop);
    QVERIFY(drop.isAccepted());
    QCOMPARE(window.getCurrentFileDetails().baseImageSize, image.size());
    QMimeData unsupported;
    unsupported.setUrls({ QUrl("ftp://example.invalid/image.png") });
    QDragEnterEvent reject(point, Qt::CopyAction, &unsupported, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &reject);
    QVERIFY(!reject.isAccepted());
}

void WindowBehaviorTests::testDropNeverMovesSource()
{
    CompareFixture fixture;
    ReviewWindowScope scope(fixture.window);
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY(fixture.window.getIsPixmapLoaded());
    QMimeData mime;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF point(10, 10);
#else
    const QPoint point(10, 10);
#endif
    for (bool comparing : { false, true }) {
        if (comparing)
            fixture.window.toggleComparison();
        auto *view = comparing ? fixture.candidate() : fixture.reference();
        QVERIFY(view);
        const auto &target = comparing ? fixture.first : fixture.second;
        mime.setUrls({ QUrl::fromLocalFile(target) });
        QDragEnterEvent move(point, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &move);
        QVERIFY(!move.isAccepted());
        const auto allowed = Qt::MoveAction | Qt::CopyAction;
        QDragEnterEvent enter(point, allowed, &mime, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(view->viewport(), &enter);
        QVERIFY(enter.isAccepted());
        QCOMPARE(enter.dropAction(), Qt::CopyAction);
        QDropEvent drop(point, allowed, &mime, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(view->viewport(), &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(drop.dropAction(), Qt::CopyAction);
        QTRY_COMPARE(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), target);
    }
}

void WindowBehaviorTests::testPageColorSettings()
{
    QTemporaryDir dir;
    const auto path = createColorMultiImage(dir.path(), "tiff");
    QVERIFY(!path.isEmpty());
    ImageCoreSettings settings = ImageCoreSettings::forInstalledDecoders();
    QVImageCore core(settings);
    core.loadFile(path);
    const auto &details = core.getCurrentFileDetails();
    QTRY_COMPARE(details.imageCount, 2);
    core.seekFrame(1);
    QTRY_COMPARE(details.imageIndex, 1);
    settings.colorSpaceConversion = Qv::ColorSpaceConversion::DisplayP3;
    core.applySettings(settings);
    QTRY_VERIFY(!core.thumbnailNavigationBusy());
    QCOMPARE(details.imageIndex, 1);
    QCOMPARE(details.targetColorSpace, QColorSpace(QColorSpace::DisplayP3));
    QVERIFY(core.clipboardImage().pixelColor(2, 2).greenF() > .95);
}
