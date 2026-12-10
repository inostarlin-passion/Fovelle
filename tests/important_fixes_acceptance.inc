namespace {
void closeFixAlerts(MainWindow &window)
{
    for (auto *message : window.findChildren<QMessageBox *>())
        message->done(QMessageBox::Ok);
}
bool fixAlertVisible(MainWindow &window)
{
    for (auto *message : window.findChildren<QMessageBox *>())
        if (message->isVisible() && !message->text().isEmpty())
            return true;
    return false;
}
QFileDialog *openFrameDialog(MainWindow &window)
{
    window.saveFrameAs();
    return window.findChild<QFileDialog *>();
}
void chooseFrameFile(QFileDialog *dialog, const QString &path)
{
    dialog->hide();
    QMetaObject::invokeMethod(dialog, "fileSelected", Qt::DirectConnection, Q_ARG(QString, path));
}
} // namespace

void WindowBehaviorTests::testUndoDeleteRetry()
{
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closeWindow = qScopeGuard([&] {
        closeFixAlerts(window);
        window.close();
    });
    QTemporaryDir dir;
    const QString source = createTestImage(dir, "trash", Qt::red);
    const QString target = createTestImage(dir, "original", Qt::blue);
    const QImage original(target), trashed(source);
    window.lastDeletedFiles.push({ source, target });
    window.undoDelete();
    QCOMPARE(window.lastDeletedFiles.size(), 1);
    QCOMPARE(QImage(target), original);
    QCOMPARE(QImage(source), trashed);
    QVERIFY(fixAlertVisible(window));
    closeFixAlerts(window);
    QVERIFY(QFile::remove(target));
    window.undoDelete();
    QCOMPARE(window.lastDeletedFiles.size(), 0);
    QVERIFY(!QFile::exists(source));
    QCOMPARE(QImage(target), trashed);
}

void WindowBehaviorTests::testUndoDeleteHistory()
{
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closeWindow = qScopeGuard([&] {
        closeFixAlerts(window);
        window.close();
    });
    QTemporaryDir dir;
    const QString first = createTestImage(dir, "first", Qt::red);
    const QString second = createTestImage(dir, "second", Qt::green);
    const QString firstTarget = dir.filePath("restored.png");
    const QString secondTarget = dir.filePath("missing/restored.png");
    window.lastDeletedFiles.push({ first, firstTarget });
    window.lastDeletedFiles.push({ second, secondTarget });
    window.undoDelete();
    QCOMPARE(window.lastDeletedFiles.size(), 2);
    QVERIFY(QFile::exists(first));
    QVERIFY(QFile::exists(second));
    closeFixAlerts(window);
    QVERIFY(QDir().mkpath(QFileInfo(secondTarget).absolutePath()));
    QVERIFY(QFile::setPermissions(second, QFileDevice::ReadOwner | QFileDevice::ReadUser));
    window.undoDelete();
    QCOMPARE(window.lastDeletedFiles.size(), 1);
    QVERIFY(QFile::exists(secondTarget));
    QVERIFY(!QFile::exists(second));
    QVERIFY(QFile::exists(first));
    QVERIFY(!QFile::exists(firstTarget));
    window.undoDelete();
    QCOMPARE(window.lastDeletedFiles.size(), 0);
    QVERIFY(QFile::exists(firstTarget));
    QVERIFY(!QFile::exists(first));
    window.undoDelete();
    QCOMPARE(window.lastDeletedFiles.size(), 0);
}

void WindowBehaviorTests::testFrameExportFormats()
{
    const bool nativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard(
            [=] { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled); });
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closeWindow = qScopeGuard([&] {
        closeFixAlerts(window);
        window.close();
    });
    window.openFile(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif");
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsMovieLoaded(), 3000);
    auto *dialog = openFrameDialog(window);
    QVERIFY(dialog);
    const auto &movie = window.graphicsView->getLoadedMovie();
    QCOMPARE(movie.state(), QVMovie::Paused);
    const QByteArray writers = QImageWriter::supportedImageFormats().join(' ').toLower();
    const QRegularExpression extension("\\*\\.([a-zA-Z0-9]+)");
    bool png = false;
    for (const auto &filter : dialog->nameFilters()) {
        auto matches = extension.globalMatch(filter);
        while (matches.hasNext()) {
            const auto ext = matches.next().captured(1).toLatin1().toLower();
            QVERIFY2(writers.split(' ').contains(ext), ext.constData());
            png |= ext == "png";
        }
    }
    QVERIFY(png);
    QCOMPARE(dialog->defaultSuffix(), QString("png"));
    const QPointer<QFileDialog> cancelled = dialog;
    dialog->reject();
    QCOMPARE(movie.state(), QVMovie::Running);
    QTRY_VERIFY(cancelled.isNull());
    window.pause();
    QCOMPARE(movie.state(), QVMovie::Paused);
    dialog = openFrameDialog(window);
    QVERIFY(dialog);
    dialog->reject();
    QCOMPARE(movie.state(), QVMovie::Paused);
}

void WindowBehaviorTests::testFrameExportRejected()
{
    const bool nativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard(
            [=] { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled); });
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closeWindow = qScopeGuard([&] {
        closeFixAlerts(window);
        window.close();
    });
    QTemporaryDir dir;
    const QString path = dir.filePath("existing.svg");
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("sentinel");
    }
    window.openFile(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif");
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsMovieLoaded(), 3000);
    auto *dialog = openFrameDialog(window);
    QVERIFY(dialog);
    chooseFrameFile(dialog, path);
    QTRY_VERIFY(fixAlertVisible(window));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("sentinel"));
    file.close();
    closeFixAlerts(window);
    const QString emptyTarget = dir.filePath("empty.png");
    {
        QFile sentinel(emptyTarget);
        QVERIFY(sentinel.open(QIODevice::WriteOnly));
        sentinel.write("sentinel");
    }
    qvApp->saveAnimationFrame(QImage(), emptyTarget, &window);
    QTRY_VERIFY(fixAlertVisible(window));
    QFile sentinel(emptyTarget);
    QVERIFY(sentinel.open(QIODevice::ReadOnly));
    QCOMPARE(sentinel.readAll(), QByteArray("sentinel"));
}

void WindowBehaviorTests::testFrameExportWrite()
{
    const bool nativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard(
            [=] { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled); });
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closeWindow = qScopeGuard([&] {
        closeFixAlerts(window);
        window.close();
    });
    QTemporaryDir dir;
    const QString targetDir = dir.filePath("directory.png");
    QVERIFY(QDir().mkpath(targetDir));
    {
        QFile file(targetDir + "/sentinel");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("unchanged");
    }
    window.openFile(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif");
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsMovieLoaded(), 3000);
    auto *dialog = openFrameDialog(window);
    QVERIFY(dialog);
    chooseFrameFile(dialog, targetDir);
    QTRY_VERIFY(fixAlertVisible(window));
    QFile sentinel(targetDir + "/sentinel");
    QVERIFY(sentinel.open(QIODevice::ReadOnly));
    QCOMPARE(sentinel.readAll(), QByteArray("unchanged"));
    closeFixAlerts(window);
    delete dialog;
    dialog = openFrameDialog(window);
    QVERIFY(dialog);
    const QImage expected = window.graphicsView->getLoadedMovie().currentImage();
    const QString target = dir.filePath("frame.PNG");
    chooseFrameFile(dialog, target);
    QTRY_VERIFY(QFile::exists(target));
    QVERIFY(!fixAlertVisible(window));
    QCOMPARE(QImage(target).convertToFormat(QImage::Format_RGBA8888),
             expected.convertToFormat(QImage::Format_RGBA8888));
}

void WindowBehaviorTests::testFrameExportSnapshot()
{
    const bool nativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard(
            [=] { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled); });
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    const auto closeWindow = qScopeGuard([&] {
        closeFixAlerts(window);
        window.close();
    });
    QTemporaryDir dir;
    window.openFile(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif");
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsMovieLoaded(), 3000);
    auto *dialog = openFrameDialog(window);
    QVERIFY(dialog);
    const QImage expected = window.graphicsView->getLoadedMovie().currentImage();
    window.nextFrame();
    QTRY_VERIFY(window.graphicsView->getLoadedMovie().currentImage() != expected);
    const QString target = dir.filePath("snapshot.png");
    chooseFrameFile(dialog, target);
    QTRY_VERIFY(QFile::exists(target));
    QCOMPARE(QImage(target).convertToFormat(QImage::Format_RGBA8888),
             expected.convertToFormat(QImage::Format_RGBA8888));
}
