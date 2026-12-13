#include "qvrenamedialog.h"
#include <fcntl.h>
#include <sys/stat.h>

namespace {
bool writeIoFixture(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && file.write(bytes) == bytes.size() && file.flush();
}

QByteArray ioImageBytes(const QColor &color, const char *format)
{
    QImage image(12, 9, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, format))
        return { };
    return bytes;
}

QByteArray ioEpsBytes(const char *rgb)
{
    return QByteArray("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 32 32\n") + rgb
            + " setrgbcolor\n0 0 32 32 rectfill\nshowpage\n%%EOF\n";
}

bool replaceIoFixture(const QString &path, const QByteArray &replacement)
{
    struct stat info;
    const auto source = QFile::encodeName(path);
    const QString swap = path + ".replacement";
    const auto temporary = QFile::encodeName(swap);
    if (::stat(source.constData(), &info) != 0 || info.st_size != replacement.size()
        || !writeIoFixture(swap, replacement))
        return false;
    const timespec times[]{ info.st_atimespec, info.st_mtimespec };
    return ::utimensat(AT_FDCWD, temporary.constData(), times, 0) == 0
            && ::rename(temporary.constData(), source.constData()) == 0
            && QFileInfo(path).lastModified().toMSecsSinceEpoch()
            == info.st_mtimespec.tv_sec * 1000 + info.st_mtimespec.tv_nsec / 1000000;
}

QColor ioCenter(const QImage &image)
{
    return image.isNull() ? QColor() : image.pixelColor(image.width() / 2, image.height() / 2);
}

struct ForegroundIoGate
{
    struct State
    {
        QSemaphore entered;
        QSemaphore release;
    };
    const std::shared_ptr<State> state = std::make_shared<State>();
    ForegroundIoGate()
    {
        for (int i = 0; i < 2; ++i) {
            QvAsync::schedule(
                    [shared = state] {
                        shared->entered.release();
                        shared->release.acquire();
                    },
                    0, QvAsync::Lane::Foreground);
        }
    }
    ~ForegroundIoGate() { unblock(); }
    bool entered() const { return state->entered.tryAcquire(2, 3000); }
    void unblock() { state->release.release(2); }
};
} // namespace

void WindowBehaviorTests::testRenameKeepsConfirmedIdentity_data()
{
    QTest::addColumn<bool>("replaceAfterOpening");
    QTest::newRow("replacement") << true;
    QTest::newRow("unchanged") << false;
}

void WindowBehaviorTests::testRenameKeepsConfirmedIdentity()
{
    QFETCH(bool, replaceAfterOpening);
    QTemporaryDir directory;
    const auto source = createTestImage(directory, "original", Qt::red);
    const auto moved = directory.filePath("moved.png");
    const auto target = directory.filePath("renamed.png");
    QVERIFY(!source.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(source);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    window.rename();
    auto *dialog = window.findChild<QVRenameDialog *>();
    QVERIFY(dialog);
    QSignalSpy opened(dialog, &QVRenameDialog::newFileToOpen);
    dialog->setTextValue("renamed.png");
    if (replaceAfterOpening) {
        QVERIFY(QFile::rename(source, moved));
        QVERIFY(writeIoFixture(source, ioImageBytes(Qt::blue, "PNG")));
    }
    dialog->done(QDialog::Accepted);
    if (replaceAfterOpening) {
        QCOMPARE(opened.size(), 0);
        QCOMPARE(ioCenter(QImage(source)), QColor(Qt::blue));
        QCOMPARE(ioCenter(QImage(moved)), QColor(Qt::red));
        QVERIFY(!QFile::exists(target));
        QTRY_VERIFY_WITH_TIMEOUT(fixAlertVisible(window), 2000);
    } else {
        QCOMPARE(opened.size(), 1);
        QVERIFY(!QFile::exists(source));
        QCOMPARE(ioCenter(QImage(target)), QColor(Qt::red));
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                  target, 5000);
        QVERIFY(window.getIsPixmapLoaded());
    }
}

void WindowBehaviorTests::testClipboardImageWithoutFile()
{
    QTemporaryDir dir;
    const auto path = createTestImage(dir, "source", Qt::red);
    QVERIFY(!path.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());

    QImage image(QSize(30, 20), QImage::Format_RGB32);
    image.setDevicePixelRatio(2.0);
    image.fill(Qt::green);
    QMimeData data;
    data.setImageData(image);
    auto *view = window.graphicsView;
    QVERIFY(view->loadMimeData(&data));
    const auto &details = view->getCurrentFileDetails();
    QVERIFY(details.isPixmapLoaded);
    QVERIFY(details.fileInfo.filePath().isEmpty());
    QVERIFY(details.folderFileInfoList.isEmpty());
    QCOMPARE(details.baseImageSize, image.size());
    std::unique_ptr<QMimeData> copied(view->getMimeData());
    QVERIFY(!copied->hasUrls());
    const auto copiedImage = qvariant_cast<QImage>(copied->imageData());
    QCOMPARE(copiedImage.devicePixelRatio(), 1.0);
    const auto rgb = copiedImage.colorSpace().isValid()
            ? copiedImage.convertedToColorSpace(QColorSpace::SRgb)
            : copiedImage;
    const auto color = ioCenter(rgb);
    QVERIFY(color.isValid() && color.green() >= 250 && color.red() <= 5 && color.blue() <= 5);

    const auto reloadActions = qvApp->getActionManager().getAllClonesOfAction("reloadfile", &window);
    QVERIFY(!reloadActions.isEmpty());
    QVERIFY(!reloadActions.first()->isEnabled());
    QVERIFY(QFile::exists(path));
}

void WindowBehaviorTests::testRenameRejectsDirectoryChange()
{
    QTemporaryDir dir;
    QVERIFY(QDir(dir.path()).mkdir("inner"));
    const auto source = dir.filePath("inner/original.png");
    QVERIFY(writeIoFixture(source, ioImageBytes(Qt::red, "PNG")));
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(source);
    QTRY_VERIFY(window.getIsPixmapLoaded());

    window.rename();
    auto *dialog = window.findChild<QVRenameDialog *>();
    QVERIFY(dialog);
    dialog->setTextValue("../moved.png");
    dialog->accept();
    QVERIFY(fixAlertVisible(window));
    QVERIFY(QFile::exists(source));
    QVERIFY(!QFile::exists(dir.filePath("moved.png")));
}

void WindowBehaviorTests::testTrashAcceptsReadOnlyFile()
{
    ScopedOptionValues options({ { "askdelete", true } });
    QTemporaryDir dir;
    const auto source = createTestImage(dir, "read-only", Qt::red);
    QVERIFY(!source.isEmpty());
    QCOMPARE(::chmod(QFile::encodeName(source).constData(), 0444), 0);
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(source);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    const auto cleanup = qScopeGuard([&] {
        for (const auto &entry : std::as_const(window.lastDeletedFiles))
            QFile::remove(entry.pathInTrash);
    });

    window.askDeleteFile();
    auto *dialog = window.findChild<QMessageBox *>();
    QVERIFY(dialog);
    auto *confirm = dialog->button(QMessageBox::Yes);
    QVERIFY(confirm);
    confirm->click();
    QTRY_VERIFY(!QFile::exists(source));
    QVERIFY(!window.lastDeletedFiles.isEmpty());
    window.undoDelete();
    QTRY_VERIFY(QFile::exists(source));
    QVERIFY(window.lastDeletedFiles.isEmpty());
}

void WindowBehaviorTests::testReloadAfterMissingFile()
{
    QTemporaryDir dir;
    const auto source = createTestImage(dir, "reload", Qt::red);
    QVERIFY(!source.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(source);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    auto reload = qvApp->getActionManager().getAllClonesOfAction("reloadfile", &window);
    QVERIFY(!reload.isEmpty());
    QVERIFY(reload.first()->isEnabled());

    QVERIFY(QFile::remove(source));
    ActionManager::actionTriggered(reload.first(), &window);
    QTRY_VERIFY(window.getCurrentFileDetails().errorData.has_value());
    QVERIFY(reload.first()->isEnabled());
    QVERIFY(writeIoFixture(source, ioImageBytes(Qt::green, "PNG")));
    ActionManager::actionTriggered(reload.first(), &window);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    QCOMPARE(ioCenter(window.graphicsView->thumbnailImageCore().clipboardImage()), QColor(Qt::green));
}

void ImageLoaderTests::testCacheDetectsSameMetadataReplacement_data()
{
    QTest::addColumn<bool>("eps");
    QTest::newRow("bitmap") << false;
    QTest::newRow("eps-reload") << true;
}

void ImageLoaderTests::testCacheDetectsSameMetadataReplacement()
{
    QFETCH(bool, eps);
    QTemporaryDir directory;
    const auto path = directory.filePath(eps ? "sample.eps" : "sample.bmp");
    const auto original = eps ? ioEpsBytes("1 0 0") : ioImageBytes(Qt::red, "BMP");
    const auto replacement = eps ? ioEpsBytes("0 0 1") : ioImageBytes(Qt::blue, "BMP");
    QVERIFY(!original.isEmpty());
    QVERIFY(writeIoFixture(path, original));
    const auto originalVersion = QVImageLoader::fileVersion(path);
    QVERIFY(!originalVersion.isEmpty());
    QVImageLoader loader;
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestImage(path);
    loader.setDesiredImages({ { path, 0 } });
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
    const auto first = qvariant_cast<QVImageLoader::Result>(ready.first().last());
    QVERIFY2(!first.errorData, first.errorData ? qPrintable(first.errorData->errorString) : "");
    const auto red = ioCenter(first.image);
    QVERIFY(red.isValid() && red.red() > red.blue());
    QVERIFY(replaceIoFixture(path, replacement));
    const auto newVersion = QVImageLoader::fileVersion(path);
    QVERIFY(newVersion != originalVersion);
    loader.requestImage(path, eps);
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 5000);
    const auto second = qvariant_cast<QVImageLoader::Result>(ready.last().last());
    QVERIFY(!second.errorData);
    QCOMPARE(second.fileVersionStamp, newVersion);
    QCOMPARE(second.vectorImage.isValid(), eps);
    const auto blue = ioCenter(second.image);
    QVERIFY(blue.isValid() && blue.blue() > blue.red());
}

void ImageLoaderTests::testCacheRetriesReplacementDuringRead()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("sample.bmp");
    QVERIFY(writeIoFixture(path, ioImageBytes(Qt::red, "BMP")));
    auto entered = std::make_shared<QSemaphore>();
    auto release = std::make_shared<QSemaphore>();
    auto calls = std::make_shared<std::atomic<int>>(0);
    const auto unblock = qScopeGuard([release] { release->release(); });
    QVImageLoader loader(nullptr, [entered, release, calls](const QString &file, int, bool) {
        QFileInfo info(file);
        QVImageLoader::Result result;
        result.absoluteFilePath = file;
        result.fileSize = info.size();
        result.lastModified = info.lastModified();
        result.image = QImage(file);
        if (++*calls == 1) {
            entered->release();
            release->tryAcquire(1, 4000);
        }
        return result;
    });
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    const auto request = loader.requestImage(path);
    QVERIFY(entered->tryAcquire(1, 2000));
    QVERIFY(replaceIoFixture(path, ioImageBytes(Qt::blue, "BMP")));
    release->release();
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
    QCOMPARE(calls->load(), 2);
    QCOMPARE(ready.first().first().toULongLong(), request);
    const auto result = qvariant_cast<QVImageLoader::Result>(ready.first().last());
    QCOMPARE(ioCenter(result.image), QColor(Qt::blue));
    QCOMPARE(result.fileVersionStamp, QVImageLoader::fileVersion(path));
}

void WindowBehaviorTests::testDownloadUsesFinalImageFormat_data()
{
    QTest::addColumn<bool>("redirect");
    QTest::addColumn<bool>("eps");
    QTest::newRow("redirect-to-png") << true << false;
    QTest::newRow("png-at-eps-url") << false << false;
    QTest::newRow("genuine-eps") << false << true;
}

void WindowBehaviorTests::testDownloadUsesFinalImageFormat()
{
    QFETCH(bool, redirect);
    QFETCH(bool, eps);
    RemediationHttpServer endpoint;
    endpoint.body = eps ? ioEpsBytes("1 0 0") : ioImageBytes(Qt::red, "PNG");
    endpoint.headers =
            eps ? "Content-Type: application/postscript\r\n" : "Content-Type: image/png\r\n";
    RemediationHttpServer alias;
    alias.status = "302 Found";
    alias.headers = "Location: " + endpoint.url("png").toEncoded() + "\r\n";
    if (eps) {
        UrlDownload download;
        QSignalSpy failed(&download, &UrlDownload::failed);
        QSignalSpy delivered(&download, &UrlDownload::succeeded);
        download.start(endpoint.url("eps"));
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(delivered.isEmpty());
        return;
    }

    QString path;
    {
        MainWindow window;
        ReviewWindowScope scope(window);
        window.show();
        window.openUrl(redirect ? alias.url("eps") : endpoint.url("eps"));
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded()
                                         || window.getCurrentFileDetails().errorData.has_value(),
                                 5000);
        const auto &details = window.getCurrentFileDetails();
        QVERIFY2(!details.errorData,
                 details.errorData ? qPrintable(details.errorData->errorString) : "");
        QVERIFY(!details.isVectorLoaded);
        QCOMPARE(details.fileInfo.suffix(), QString("png"));
        path = details.fileInfo.absoluteFilePath();
        QFile source(path);
        QVERIFY(source.open(QIODevice::ReadOnly));
        QCOMPARE(source.readAll(), endpoint.body);
        source.close();
        window.close();
    }
    QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(path), 5000);
}

void WindowBehaviorTests::testOpenAndNavigationYieldForFileProbe_data()
{
    QTest::addColumn<bool>("navigate");
    QTest::newRow("superseded-open") << false;
    QTest::newRow("missing-neighbor") << true;
}

void WindowBehaviorTests::testOpenAndNavigationYieldForFileProbe()
{
    QFETCH(bool, navigate);
    QTemporaryDir directory;
    const auto a = createTestImage(directory, "1-a", Qt::red);
    const auto b = createTestImage(directory, "2-b", Qt::green);
    const auto c = createTestImage(directory, "3-c", Qt::blue);
    QVERIFY(!a.isEmpty() && !b.isEmpty() && !c.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(a);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *loader = window.findChild<QVImageLoader *>();
    QVERIFY(loader);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().folderFileInfoList.size(), 3, 5000);
    ForegroundIoGate gate;
    QVERIFY(gate.entered());
    QSignalSpy started(loader, &QVImageLoader::loadStarted);
    QSignalSpy delivered(loader, &QVImageLoader::imageReady);
    if (navigate) {
        QVERIFY(QFile::remove(b));
        window.nextFile();
    } else {
        window.openFile(b);
        window.openFile(c);
    }
    bool heartbeat = false;
    QTimer::singleShot(0, &window, [&] { heartbeat = true; });
    QTRY_VERIFY_WITH_TIMEOUT(heartbeat, 1000);
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), a);
    QCOMPARE(started.size(), 0);
    gate.unblock();
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), c, 5000);
    QCOMPARE(delivered.size(), 1);
}

void WindowBehaviorTests::testAsyncDirectoryOpen()
{
    QTemporaryDir directory;
    const auto first = createTestImage(directory, "1-first", Qt::red);
    QVERIFY(!first.isEmpty());
    QVERIFY(!createTestImage(directory, "2-last", Qt::blue).isEmpty());
    QVERIFY(writeIoFixture(directory.filePath("0-note.txt"), "note"));
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(directory.path());
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), first);
}

void WindowBehaviorTests::testZoomCustomDialogPreservesSubOnePercentFit()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "onetoonepixelsizing", false },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) } });
    QTemporaryDir dir;
    const auto path = createTestImage(dir, "long", Qt::red, QSize(64, 60000));
    QVERIFY(!path.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.resize(640, 480);
    window.show();
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    const double originalZoom = window.graphicsView->getZoomLevel();
    QVERIFY(originalZoom < Qv::MinimumZoomLevel);
    window.showFileInfo();
    auto *zoomLabel = window.findChild<QLabel *>("zoomLevelLabel");
    QVERIFY(zoomLabel && zoomLabel->isVisible());

    double dialogValue = -1.0;
    QString inputText;
    QTimer::singleShot(0, &window, [&] {
        if (auto *dialog = window.findChild<QInputDialog *>()) {
            dialogValue = dialog->doubleValue();
            if (auto *spinBox = dialog->findChild<QDoubleSpinBox *>())
                inputText = spinBox->text();
            dialog->accept();
        }
    });
    window.zoomCustom();
    QVERIFY(dialogValue > 0.0 && dialogValue < 1.0);
    QCOMPARE(zoomLabel->text(), inputText + window.locale().percent());
    QCOMPARE(window.graphicsView->getZoomLevel(), originalZoom);
    QCOMPARE(window.graphicsView->getCalculatedZoomMode(), Qv::CalculatedZoomMode::ZoomToFit);
}
