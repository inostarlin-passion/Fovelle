void WindowBehaviorTests::testThumbnailPreviewKeepsGuiResponsive()
{
    using Status = QVThumbnailStrip::PreviewStatus;
    ScopedOptionValues options({ { "thumbnailhoverenabled", false } });
    ThumbnailWindow fixture(4);
    const auto current =
            createQtRasterTestImage(fixture.dir, "00-current", Qt::magenta, QSize(1900, 1600));
    QVERIFY(!current.isEmpty());
    fixture.window.openFile(current);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), current);
    QVERIFY(!fixture.view->thumbnailImageCore().getLoadedPixmap().isNull());
    QTRY_VERIFY(fixture.strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 2000));
    QList<QString> paths;
    quint64 placeholderRasters = 0;
    {
        ThumbnailWorkerGate busy(QvAsync::Lane::ThumbnailDecode, QvAsync::thumbnailDecodeWorkers());
        QTRY_COMPARE(busy.entered->available(), QvAsync::thumbnailDecodeWorkers());
        {
            ThumbnailWorkerGate textBusy(QvAsync::Lane::Shared, 4);
            QTRY_COMPARE(textBusy.entered->available(), 4);
            fixture.strip->focusStrip();
            bool heartbeat = false;
            QTimer::singleShot(0, fixture.strip, [&] { heartbeat = true; });
            QTRY_VERIFY(heartbeat);
            QTRY_COMPARE(fixture.strip->opacity(), 1.0);
            QCOMPARE(fixture.strip->previewCount(), 0);
            QCOMPARE(thumbnailCell(fixture, current).status, Status::Queued);
            for (const auto &cell : fixture.strip->cells()) {
                if (!cell.path.isEmpty() && !cell.tile.isNull() && cell.status == Status::Queued) {
                    QCOMPARE(cell.tileSource, qint64(0));
                    paths.append(cell.path);
                }
            }
            QVERIFY(paths.size() >= 3);
        }
        // Placeholder text can finish independently of the blocked decodes.
        for (const auto &path : paths)
            QTRY_VERIFY(thumbnailCell(fixture, path).tileSource != 0);
        placeholderRasters = fixture.strip->tileRasterCount();
    }
    for (const auto &path : paths) {
        QTRY_COMPARE(thumbnailCell(fixture, path).status, Status::Ready);
        QTRY_COMPARE(thumbnailCell(fixture, path).tileSource,
                     thumbnailCell(fixture, path).preview.cacheKey());
    }
    const auto currentCell = thumbnailCell(fixture, current);
    QVERIFY(currentCell.currentProxy);
    QCOMPARE(currentCell.preview.pixelColor(currentCell.preview.rect().center()),
             QColor(Qt::magenta));
    const auto rasters = fixture.strip->tileRasterCount() - placeholderRasters;
    qInfo() << "Thumbnail ready cells and new rasters" << paths.size() << rasters;
    QVERIFY(rasters <= quint64(paths.size()));
}

void WindowBehaviorTests::testThumbnailPreviewResizeRetainsDemand()
{
    ScopedOptionValues options(
            { { "thumbnailhoverenabled", false },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(1);
    const auto path = createTestImage(fixture.dir, "02-large", Qt::magenta, QSize(1024, 768));
    QVERIFY(!path.isEmpty());
    fixture.window.setWindowState(Qt::WindowNoState);
    fixture.window.resize(900, 600);
    qvApp->invalidateFolderListings();
    QTRY_VERIFY(fixture.strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 2000));
    fixture.strip->focusStrip();
    QTRY_VERIFY(!thumbnailCell(fixture, path).preview.isNull());
    QCOMPARE(thumbnailCell(fixture, path).rect.width(), 144.0);
    const auto previous = thumbnailCell(fixture, path).preview;
    {
        ThumbnailWorkerGate busy(QvAsync::Lane::ThumbnailDecode, QvAsync::thumbnailDecodeWorkers());
        QTRY_COMPARE(busy.entered->available(), QvAsync::thumbnailDecodeWorkers());
        fixture.window.resize(440, 600);
        QTRY_COMPARE(thumbnailCell(fixture, path).rect.width(), 112.0);
        fixture.strip->refresh();
        fixture.strip->refresh();
        QCOMPARE(thumbnailCell(fixture, path).preview.cacheKey(), previous.cacheKey());
    }
    QTRY_VERIFY(thumbnailCell(fixture, path).preview.height() > 0
                && thumbnailCell(fixture, path).preview.height() < previous.height());
    const auto resized = thumbnailCell(fixture, path).preview;
    QCOMPARE(resized.pixelColor(resized.rect().center()), QColor(Qt::magenta));
}

void WindowBehaviorTests::testFileInfoKeepsGuiResponsive()
{
    QTemporaryDir directory;
    const auto first = createTestImage(directory, "info-first", Qt::red);
    const auto second = createTestImage(directory, "info-second", Qt::blue, QSize(270, 120));
    QVERIFY(!first.isEmpty() && !second.isEmpty());
    const auto size = QFileInfo(second).size();
    QVERIFY(QFileInfo(first).size() != size);
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(first);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    QLabel *sizeLabel = nullptr;
    QLabel *modified = nullptr;
    {
        ThumbnailWorkerGate busy(QvAsync::Lane::FileMetadata, 2);
        QTRY_COMPARE(busy.entered->available(), 2);
        window.showFileInfo();
        auto *info = window.findChild<QVInfoDialog *>();
        QVERIFY(info && info->isVisible());
        auto *name = info->findChild<QLabel *>("nameLabel");
        sizeLabel = info->findChild<QLabel *>("sizeLabel");
        modified = info->findChild<QLabel *>("modifiedLabel");
        QVERIFY(name && sizeLabel && modified);
        QCOMPARE(name->text(), QFileInfo(first).fileName());
        bool heartbeat = false;
        QTimer::singleShot(0, &window, [&] { heartbeat = true; });
        QTRY_VERIFY(heartbeat);
        QVERIFY(!sizeLabel->text().contains(QVInfoDialog::formatBytes(QFileInfo(first).size())));

        window.openFile(second);
        QTRY_COMPARE(name->text(), QFileInfo(second).fileName());
        QVERIFY(!sizeLabel->text().contains(QVInfoDialog::formatBytes(size)));
    }
    QTRY_VERIFY(sizeLabel->text().contains(QVInfoDialog::formatBytes(size)));
    const auto language = qvApp->getSettingsManager().getString("language");
    QCOMPARE(modified->text(),
             QVInfoDialog::formatModifiedDateTime(QFileInfo(second).lastModified(), language));
}

void WindowBehaviorTests::testConversionSourceAdmissionKeepsGuiResponsive()
{
    QTemporaryDir directory;
    const auto first = createTestImage(directory, "first", Qt::red);
    const auto second = createTestImage(directory, "second", Qt::blue);
    const auto third = createTestImage(directory, "third", Qt::green);
    QVERIFY(!first.isEmpty() && !second.isEmpty() && !third.isEmpty());
    const auto close = qScopeGuard([] { ConversionDialog::stopAndClose(); });
    ConversionDialog::showBatch();
    auto *panel = visibleConversionPanel();
    QVERIFY(panel);
    auto *sources = panel->findChild<QTreeWidget *>("conversionSources");
    auto *submit = panel->findChild<QPushButton *>("submitConversion");
    QVERIFY(sources && submit);
    {
        ThumbnailWorkerGate busy(QvAsync::Lane::FileMetadata, 2);
        QTRY_COMPARE(busy.entered->available(), 2);
        QVERIFY(dropConversionSources(panel, { third, first }));
        QVERIFY(dropConversionSources(panel, { first, second }));
        bool heartbeat = false;
        QTimer::singleShot(0, panel, [&] { heartbeat = true; });
        QTRY_VERIFY(heartbeat);
        QCOMPARE(sources->topLevelItemCount(), 0);
        QVERIFY(!submit->isEnabled());
    }
    QTRY_COMPARE(sources->topLevelItemCount(), 3);
    QCOMPARE(sources->topLevelItem(0)->text(1), QFileInfo(third).fileName());
    QCOMPARE(sources->topLevelItem(1)->text(1), QFileInfo(first).fileName());
    QCOMPARE(sources->topLevelItem(2)->text(1), QFileInfo(second).fileName());
    QTRY_VERIFY(submit->isEnabled());
}

void WindowBehaviorTests::testFrameExportKeepsGuiResponsive()
{
    const bool nativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard(
            [=] { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled); });
    QTemporaryDir directory;
    const auto target = directory.filePath("async-frame.png");
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif");
    QTRY_VERIFY(window.getIsMovieLoaded());
    auto *dialog = openFrameDialog(window);
    QVERIFY(dialog);
    const QImage expected = window.graphicsView->getLoadedMovie().currentImage();
    {
        ThumbnailWorkerGate busy(QvAsync::Lane::FrameExport, 1);
        QTRY_COMPARE(busy.entered->available(), 1);
        chooseFrameFile(dialog, target);
        bool heartbeat = false;
        QTimer::singleShot(0, &window, [&] { heartbeat = true; });
        QTRY_VERIFY(heartbeat);
        QVERIFY(!QFile::exists(target));
        QVERIFY(window.close());
    }
    QTRY_VERIFY(QFile::exists(target));
    QCOMPARE(QImage(target).convertToFormat(QImage::Format_RGBA8888),
             expected.convertToFormat(QImage::Format_RGBA8888));
}

namespace {
struct RecentFilesScope
{
    ActionManager &actions = qvApp->getActionManager();
    const QList<ActionManager::SRecent> previous = actions.getRecentsList();

    RecentFilesScope() { actions.clearRecentsList(); }
    ~RecentFilesScope()
    {
        actions.clearRecentsList();
        for (auto it = previous.crbegin(); it != previous.crend(); ++it)
            actions.addFileToRecentsList(QFileInfo(it->filePath));
    }
};
} // namespace

void WindowBehaviorTests::testRecentOpenKeepsGuiResponsive()
{
    ScopedOptionValues enabled({ { "saverecents", true } });
    RecentFilesScope recent;
    QTemporaryDir directory;
    const auto missing = directory.filePath("missing.png");
    const auto valid = createTestImage(directory, "present", Qt::red);
    QVERIFY(!valid.isEmpty());
    recent.actions.addFileToRecentsList(QFileInfo(missing));
    recent.actions.addFileToRecentsList(QFileInfo(valid));
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    {
        ThumbnailWorkerGate busy(QvAsync::Lane::FileMetadata, 2);
        QTRY_COMPARE(busy.entered->available(), 2);
        window.openRecent(0);
        QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), valid);
        QVERIFY(window.getIsPixmapLoaded());
        window.openRecent(1);
        bool heartbeat = false;
        QTimer::singleShot(0, &window, [&] { heartbeat = true; });
        QTRY_VERIFY(heartbeat);
        QTRY_VERIFY(window.getCurrentFileDetails().errorData.has_value());
        QCOMPARE(recent.actions.getRecentsList().size(), 2);
    }
    QTRY_COMPARE(recent.actions.getRecentsList().size(), 1);
    QCOMPARE(recent.actions.getRecentsList().first().filePath, valid);
}

void WindowBehaviorTests::testRecentAuditIgnoresSupersededList()
{
    ScopedOptionValues enabled({ { "saverecents", true } });
    RecentFilesScope recent;
    QTemporaryDir directory;
    const auto path = directory.filePath("readded.png");
    recent.actions.addFileToRecentsList(QFileInfo(path));
    ThumbnailWorkerGate busy(QvAsync::Lane::FileMetadata, 2);
    QTRY_COMPARE(busy.entered->available(), 2);
    recent.actions.auditMissingRecents();
    recent.actions.clearRecentsList();
    recent.actions.addFileToRecentsList(QFileInfo(path));

    auto fence = std::make_shared<QSemaphore>();
    QVERIFY(QvAsync::schedule([fence] { fence->release(); }, -1, QvAsync::Lane::FileMetadata));
    busy.gate->release();
    QTRY_COMPARE(fence->available(), 1);
    QCoreApplication::sendPostedEvents(&recent.actions, QEvent::MetaCall);
    QCOMPARE(recent.actions.getRecentsList().size(), 1);
    QCOMPARE(recent.actions.getRecentsList().first().filePath, path);
}
