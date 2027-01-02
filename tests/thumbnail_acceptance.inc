#include "qvthumbnailstrip.h"
#include "gifpreview.h"
#include "performance_display_probe.h"

#include <QSaveFile>
#include <QCryptographicHash>
#include <QColorSpace>
#include <QtMath>
#include <QtEndian>
#include <cerrno>
#include <csignal>
#include <cstring>

namespace {
struct ThumbnailWindow
{
    QTemporaryDir dir;
    MainWindow window;
    QVGraphicsView *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVThumbnailStrip *strip = nullptr;
    bool originalQuit = qvApp->quitOnLastWindowClosed();
    QString first;
    QString next;

    explicit ThumbnailWindow(int count = 3, const QSize &firstSize = QSize(120, 80))
    {
        qvApp->setQuitOnLastWindowClosed(false);
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.resize(1000, 600);
        window.show();
        nativeActivateTestWindow(window.windowHandle());
        first = createTestImage(dir, "01", Qt::red, firstSize);
        if (count > 1)
            next = createTestImage(dir, "02", Qt::green, QSize(120, 80));
        if (count > 2)
            createTestImage(dir, "03", Qt::blue, QSize(120, 80));
        for (int i = 4; i <= count; ++i)
            createTestImage(dir, QStringLiteral("%1").arg(i, 2, 10, QLatin1Char('0')), Qt::yellow,
                            QSize(120, 80));
        window.openFile(first);
        strip = window.findChild<QVThumbnailStrip *>();
        Q_ASSERT(strip);
    }

    ~ThumbnailWindow()
    {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuit);
    }

    void hover(const bool settle = true)
    {
        if (!window.isActiveWindow())
            nativeActivateTestWindow(window.windowHandle());
        QVERIFY(QTest::qWaitForWindowActive(&window, 1000));
        if (settle)
            QTest::qWait(100);
        sendMouseMove(view->viewport(),
                      QPoint(view->viewport()->width() / 2, view->viewport()->height() - 3));
    }

    QPoint nextCenter() const { return cellCenter(1); }

    QPoint cellCenter(const int index) const
    {
        for (const auto &cell : strip->cells()) {
            if (cell.index == index)
                return cell.rect.center().toPoint();
        }
        return { -1, -1 };
    }
};
bool sendThumbnailWheel(ThumbnailWindow &fixture, const QPoint &pos, const QPoint &pixel,
                        const QPoint &angle, const Qt::ScrollPhase phase = Qt::NoScrollPhase,
                        const QPointingDevice *device = QPointingDevice::primaryPointingDevice())
{
    auto *viewport = fixture.view->viewport();
    QWheelEvent event(pos, viewport->mapToGlobal(pos), pixel, angle, Qt::NoButton, Qt::NoModifier,
                      phase, false, Qt::MouseEventNotSynthesized, device);
    event.ignore();
    QCoreApplication::sendEvent(viewport, &event);
    return event.isAccepted();
}
} // namespace

void WindowBehaviorTests::testThumbnailCenter()
{
    const QRectF viewport(0, 0, 1600, 500);
    for (int center : { 0, 8 }) {
        const auto cells = QVThumbnailStrip::layout(viewport, 9, center, false);
        QCOMPARE(cells.size(), 9);
        QCOMPARE(cells.at(4).rect.size(), QSizeF(144, 104));
        QCOMPARE(cells.at(4).rect.center().x(), viewport.center().x());
        QCOMPARE(cells.at(4).index, center);
        QCOMPARE(cells.at(center == 0 ? 3 : 5).index, -1);
    }
}

void WindowBehaviorTests::testThumbnailCompact()
{
    for (int width : { 391, 392, 487, 488 }) {
        const auto cells = QVThumbnailStrip::layout(QRectF(0, 0, width, 160), 2, 0, false);
        QCOMPARE(cells.size(), width == 391 ? 0 : 3);
        if (!cells.isEmpty())
            QCOMPARE(cells.at(1).rect.size(), width < 488 ? QSizeF(112, 80) : QSizeF(144, 104));
    }
}

void WindowBehaviorTests::testThumbnailLoop()
{
    const auto cells = QVThumbnailStrip::layout(QRectF(0, 0, 800, 500), 2, 0, true);
    QCOMPARE(cells.size(), 3);
    QCOMPARE(cells.at(0).index, -1);
    QCOMPARE(cells.at(1).index, 0);
    QCOMPARE(cells.at(2).index, 1);
}

void WindowBehaviorTests::testThumbnailHover()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    // Let the main image finish its deferred fit before measuring the overlay.
    QTest::qWait(350);
    const QSize before = fixture.view->viewport()->size();
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QCOMPARE(fixture.view->viewport()->size(), before);
    QCOMPARE(fixture.strip->cells().at(fixture.strip->cells().size() / 2).index, 0);
}

void WindowBehaviorTests::testThumbnailHide()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    sendMouseMove(fixture.view->viewport(), QPoint(400, 220));
    QTRY_COMPARE(fixture.strip->opacity(), 0.0);
    QVERIFY(!fixture.strip->hitTest(fixture.nextCenter()));
}

void WindowBehaviorTests::testThumbnailHideAcrossWindowBoundary_data()
{
    QTest::addColumn<QString>("receiver");
    QTest::newRow("horizontal-scrollbar") << QStringLiteral("scrollbar");
    QTest::newRow("window-widget") << QStringLiteral("widget");
    QTest::newRow("native-window") << QStringLiteral("handle");
}

void WindowBehaviorTests::testThumbnailHideAcrossWindowBoundary()
{
    QFETCH(QString, receiver);
    ThumbnailWindow fixture(3, QSize(3000, 180));
    QTRY_VERIFY(fixture.strip->available());
    fixture.view->setCalculatedZoomMode(Qv::CalculatedZoomMode::OriginalSize);
    auto *scrollbar = fixture.view->horizontalScrollBar();
    QTRY_VERIFY(scrollbar->isVisible() && scrollbar->maximum() > scrollbar->minimum());

    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const auto oldHit = fixture.nextCenter();
    QVERIFY(fixture.strip->hitTest(oldHit));
    sendMouseMove(fixture.view->viewport(), oldHit);
    QTest::qWait(220);
    QCOMPARE(fixture.strip->opacity(), 1.0);

    // Deliver each boundary event independently of a viewport Leave.
    if (receiver == QStringLiteral("scrollbar")) {
        const QPoint position = scrollbar->rect().center();
        QEnterEvent enter(position, scrollbar->mapTo(&fixture.window, position),
                          scrollbar->mapToGlobal(position));
        QCoreApplication::sendEvent(scrollbar, &enter);
    } else {
        QEvent leave(QEvent::Leave);
        QObject *target = receiver == QStringLiteral("handle")
                ? static_cast<QObject *>(fixture.window.windowHandle())
                : static_cast<QObject *>(&fixture.window);
        QCoreApplication::sendEvent(target, &leave);
    }

    QTRY_COMPARE_WITH_TIMEOUT(fixture.strip->opacity(), 0.0, 1500);
    QVERIFY(!fixture.strip->hitTest(oldHit));
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
}

void WindowBehaviorTests::testThumbnailClick()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QVERIFY(fixture.nextCenter().x() >= 0);
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, Qt::NoModifier,
                      fixture.nextCenter());
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.next);
    QTRY_COMPARE(fixture.strip->cells().at(fixture.strip->cells().size() / 2).index, 1);
}

void WindowBehaviorTests::testThumbnailInvalidPress()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint pos = fixture.nextCenter();
    QTest::mousePress(fixture.view->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
    qvApp->invalidateFolderListings();
    QTest::mouseRelease(fixture.view->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
    QTRY_VERIFY(fixture.strip->available());
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailVersion()
{
    QTemporaryDir dir;
    const QString path = createTestImage(dir, "changed", Qt::red, QSize(120, 80));
    const auto version = QVImageLoader::fileVersion(path);
    QVERIFY(!version.isEmpty());
    QFile file(path);
    QVERIFY(file.open(QIODevice::Append));
    QCOMPARE(file.write("changed"), qint64(7));
    file.close();
    QVImageLoader loader;
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestVersionedImage(path, version);
    QTRY_COMPARE(ready.size(), 1);
    QVERIFY(qvariant_cast<QVImageLoader::Result>(ready.first().at(1)).versionMismatch);
}

void WindowBehaviorTests::testThumbnailKeyboard()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTest::keyClick(fixture.view->viewport(), Qt::Key_Right);
    QTest::keyClick(fixture.view->viewport(), Qt::Key_Return);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.next);
    QTest::keyClick(fixture.view->viewport(), Qt::Key_Escape);
    QTRY_COMPARE(fixture.strip->opacity(), 0.0);
    QVERIFY(fixture.window.isVisible());
}

void WindowBehaviorTests::testThumbnailKeyboardScroll_data()
{
    QTest::addColumn<int>("key");
    QTest::addColumn<int>("step");
    QTest::newRow("left") << int(Qt::Key_Left) << -1;
    QTest::newRow("right") << int(Qt::Key_Right) << 1;
}

void WindowBehaviorTests::testThumbnailKeyboardScroll()
{
    QFETCH(int, key);
    QFETCH(int, step);
    ScopedOptionValues options({ { "loopfoldersenabled", false } });
    ThumbnailWindow fixture(17);
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 1000));
    auto &core = fixture.view->thumbnailImageCore();
    QTRY_COMPARE(core.getCurrentFileDetails().folderFileInfoList.size(), 17);
    const auto pathAt = [&](int index) {
        return core.getCurrentFileDetails().folderFileInfoList.at(index).absoluteFilePath;
    };
    const auto original = pathAt(8);
    fixture.window.openFile(original);
    QTRY_COMPARE(core.getCurrentFileDetails().loadedIndexInFolder, 8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QCOMPARE(fixture.strip->browseIndex(), 8.0);

    auto *viewport = fixture.view->viewport();
    bool crossedEdge = false;
    for (int distance = 1; distance <= 7; ++distance) {
        const int target = 8 + distance * step;
        const bool visible = fixture.strip->panelRect().contains(fixture.cellCenter(target));
        const qreal before = fixture.strip->browseIndex();
        QTest::keyClick(viewport, Qt::Key(key));
        QCOMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), original);
        QVERIFY(!core.thumbnailNavigationBusy());
        if (visible) {
            QCOMPARE(fixture.strip->browseIndex(), before);
        } else {
            crossedEdge = true;
            QCOMPARE(fixture.strip->browseIndex(), qreal(target));
            QVERIFY(qAbs(fixture.cellCenter(target).x() - fixture.strip->panelRect().center().x())
                    <= 1);
        }
    }
    QVERIFY(crossedEdge);
    const auto target = pathAt(8 + 7 * step);
    QTest::keyClick(viewport, Qt::Key_Return);
    QTRY_COMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), target);
}

void WindowBehaviorTests::testThumbnailKeyboardBounds_data()
{
    QTest::addColumn<bool>("loop");
    QTest::addColumn<int>("key");
    QTest::addColumn<int>("start");
    QTest::addColumn<int>("target");
    QTest::newRow("first-legacy-disabled") << false << int(Qt::Key_Left) << 1 << 16;
    QTest::newRow("last-legacy-disabled") << false << int(Qt::Key_Right) << 15 << 0;
    QTest::newRow("first-wraps") << true << int(Qt::Key_Left) << 1 << 16;
    QTest::newRow("last-wraps") << true << int(Qt::Key_Right) << 15 << 0;
}

void WindowBehaviorTests::testThumbnailKeyboardBounds()
{
    QFETCH(bool, loop);
    QFETCH(int, key);
    QFETCH(int, start);
    QFETCH(int, target);
    ScopedOptionValues options({ { "loopfoldersenabled", loop } });
    ThumbnailWindow fixture(17);
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 1000));
    auto &core = fixture.view->thumbnailImageCore();
    QTRY_COMPARE(core.getCurrentFileDetails().folderFileInfoList.size(), 17);
    const auto &listing = core.getCurrentFileDetails().folderFileInfoList;
    const auto original = listing.at(start).absoluteFilePath;
    const auto destination = listing.at(target).absoluteFilePath;
    fixture.window.openFile(original);
    QTRY_COMPARE(core.getCurrentFileDetails().loadedIndexInFolder, start);
    QTRY_VERIFY(fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);

    auto *viewport = fixture.view->viewport();
    QTest::keyClick(viewport, Qt::Key(key));
    const qreal before = fixture.strip->browseIndex();
    QTest::keyClick(viewport, Qt::Key(key));
    QCOMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), original);
    QVERIFY(!core.thumbnailNavigationBusy());
    QCOMPARE(fixture.strip->browseIndex(), before);
    QVERIFY(fixture.strip->panelRect().contains(fixture.cellCenter(target)));
    QTest::keyClick(viewport, Qt::Key_Return);
    QTRY_COMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), destination);
}

void WindowBehaviorTests::testThumbnailKeyboardAfterWheel()
{
    ScopedOptionValues options({ { "loopfoldersenabled", false } });
    ThumbnailWindow fixture(17);
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 1000));
    QTRY_VERIFY(fixture.strip->available());
    QCOMPARE(fixture.window.getCurrentFileDetails().folderFileInfoList.size(), 17);
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QVERIFY(sendThumbnailWheel(fixture, fixture.strip->panelRect().center(), { }, QPoint(-720, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 6.0);
    QCOMPARE(fixture.cellCenter(0), QPoint(-1, -1));
    const auto target =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(7).absoluteFilePath;
    QTest::keyClick(fixture.view->viewport(), Qt::Key_Right);
    QTest::keyClick(fixture.view->viewport(), Qt::Key_Return);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), target);
}

void WindowBehaviorTests::testThumbnailPreview()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_VERIFY(fixture.strip->previewCount() == 3);
    for (const auto &cell : fixture.strip->cells()) {
        if (cell.index < 0 || cell.currentProxy)
            continue;
        const qreal dpr = fixture.view->viewport()->devicePixelRatioF();
        QVERIFY(cell.preview.width() <= std::ceil(cell.rect.width() * dpr));
        QVERIFY(cell.preview.height() <= std::ceil(cell.rect.height() * dpr));
    }
}

void WindowBehaviorTests::testThumbnailSingle()
{
    ThumbnailWindow fixture(1);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().folderFileInfoList.size(), 1);
    fixture.hover();
    QTest::qWait(260);
    QCOMPARE(fixture.strip->opacity(), 0.0);
}

void WindowBehaviorTests::testThumbnailPreference()
{
    ScopedOptionValues options({ { "thumbnailhoverenabled", false } });
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTest::qWait(260);
    QCOMPARE(fixture.strip->opacity(), 0.0);
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
}

void WindowBehaviorTests::testThumbnailBackendHandoff()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    if (!fixture.view->nativePresentation().usesNativeHDRNavigationOverlay())
        QSKIP("Native Metal presentation is unavailable.");
    const QString vectorPath = fixture.dir.filePath("04.svg");
    QFile vector(vectorPath);
    QVERIFY(vector.open(QIODevice::WriteOnly));
    QVERIFY(vector.write("<svg xmlns='http://www.w3.org/2000/svg' width='200' height='120'>"
                         "<rect width='200' height='120' fill='blue'/></svg>")
            > 0);
    vector.close();
    qvApp->invalidateFolderListings();

    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTRY_VERIFY(fixture.view->nativePresentation().nativeMetalRendererDiagnostics().nativeThumbnailVisible);
    QVERIFY(fixture.view->nativePresentation().nativeMetalRendererDiagnostics().thumbnailUploadCount > 0);
    fixture.strip->focusStrip();
    fixture.window.openFile(vectorPath);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), vectorPath);
    QTRY_VERIFY(!fixture.view->nativePresentation().usesNativeHDRNavigationOverlay());
    QTRY_VERIFY(!fixture.view->nativePresentation().nativeMetalRendererDiagnostics().nativeThumbnailVisible);
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QVERIFY(!fixture.strip->grab().isNull());
}

void WindowBehaviorTests::testThumbnailSupersededValidation()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    const QString last =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(2).absoluteFilePath;
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, Qt::NoModifier,
                      fixture.nextCenter());
    fixture.window.openFile(last);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
    QTest::qWait(120);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
}

void WindowBehaviorTests::testThumbnailVersionChangesDuringRead()
{
    QTemporaryDir dir;
    const QString path = createTestImage(dir, "changes-during-read", Qt::red, QSize(120, 80));
    const auto version = QVImageLoader::fileVersion(path);
    QVERIFY(!version.isEmpty());
    std::atomic<bool> wrote = false;
    QVImageLoader loader(nullptr, [&wrote](const QString &target, int, bool) {
        QFile file(target);
        wrote.store(file.open(QIODevice::Append) && file.write("modified") == 8);
        QVImageLoader::Result result;
        result.absoluteFilePath = target;
        result.image = QImage(16, 16, QImage::Format_RGB32);
        return result;
    });
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestVersionedImage(path, version);
    QTRY_COMPARE(ready.size(), 1);
    QVERIFY(wrote.load());
    const auto result = qvariant_cast<QVImageLoader::Result>(ready.first().at(1));
    QVERIFY(result.versionMismatch);
    QVERIFY(result.image.isNull());
}

void WindowBehaviorTests::testThumbnailPreferenceDoesNotRescan()
{
    ScopedOptionValues options({ { "thumbnailhoverenabled", true } });
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    const auto revision = fixture.view->thumbnailImageCore().thumbnailListVersion();
    auto &actions = qvApp->getActionManager();
    auto *action = actions.getAction("thumbnailhover");
    QVERIFY(action);
    ActionManager::actionTriggered(action, &fixture.window);
    QVERIFY(!qvApp->getSettingsManager().getBoolean("thumbnailhoverenabled"));
    QCOMPARE(fixture.view->thumbnailImageCore().thumbnailListVersion(), revision);
    ActionManager::actionTriggered(action, &fixture.window);
    QVERIFY(qvApp->getSettingsManager().getBoolean("thumbnailhoverenabled"));
    QCOMPARE(fixture.view->thumbnailImageCore().thumbnailListVersion(), revision);
}

void WindowBehaviorTests::testThumbnailFadeReversal()
{
    if (QVCocoaFunctions::reduceThumbnailMotion())
        QSKIP("The host has Reduce Motion enabled.");
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    sendMouseMove(fixture.view->viewport(), QPoint(400, 220));
    QTRY_VERIFY(fixture.strip->opacity() < 1.0 && fixture.strip->opacity() > 0.0);
    fixture.hover(false);
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
}

void WindowBehaviorTests::testThumbnailFullscreenTransition()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint oldHit = fixture.nextCenter();
    fixture.window.beginNativeFullScreenTransition();
    fixture.hover();
    QTest::qWait(100);
    QCOMPARE(fixture.strip->opacity(), 0.0);
    QVERIFY(!fixture.strip->hitTest(oldHit));
    fixture.window.endNativeFullScreenTransition();
}

void WindowBehaviorTests::testThumbnailVersionedCacheReuse()
{
    QTemporaryDir dir;
    const QString path = createTestImage(dir, "cache", Qt::red, QSize(120, 80));
    const auto version = QVImageLoader::fileVersion(path);
    QVERIFY(!version.isEmpty());
    std::atomic<int> reads = 0;
    QVImageLoader loader(nullptr, [&reads](const QString &target, int, bool) {
        ++reads;
        QVImageLoader::Result result;
        result.absoluteFilePath = target;
        result.fileSize = QFileInfo(target).size();
        result.lastModified = QFileInfo(target).lastModified();
        result.image = QImage(16, 16, QImage::Format_RGB32);
        return result;
    });
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestImage(path);
    loader.setDesiredImages({ { path, 0 } });
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.first().at(1)).fileVersionStamp, version);
    loader.requestVersionedImage(path, version);
    QTRY_COMPARE(ready.size(), 2);
    QVERIFY(!qvariant_cast<QVImageLoader::Result>(ready.last().at(1)).versionMismatch);
    QCOMPARE(reads.load(), 1);
}

void WindowBehaviorTests::testThumbnailFocusRefreshesDirtyListing()
{
    ScopedOptionValues options({ { "thumbnailhoverenabled", false } });
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    qvApp->invalidateFolderListings();
    QVERIFY(!fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QCOMPARE(fixture.strip->cells().at(fixture.strip->cells().size() / 2).index, 0);
}

void WindowBehaviorTests::testThumbnailNativeHDR()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    const QString hdrPath = fixture.dir.filePath("04-hdr.jpg");
    QVERIFY(QFile::copy(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg"),
                        hdrPath));
    qvApp->invalidateFolderListings();
    fixture.window.openFile(hdrPath);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), hdrPath);
    QTRY_VERIFY(fixture.strip->available());
    QVERIFY(fixture.window.getCurrentFileDetails().isNativeHDRLoaded);
    QVERIFY(fixture.view->nativePresentation().usesNativeHDRNavigationOverlay());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QVERIFY(fixture.view->nativePresentation().nativeMetalRendererDiagnostics().nativeThumbnailVisible);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), hdrPath);
}

void WindowBehaviorTests::testThumbnailDragOwnership()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    auto *viewport = fixture.view->viewport();
    const QPoint bottom(viewport->width() / 2, viewport->height() - 3);
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
    sendMouseMove(viewport, bottom, Qt::LeftButton);
    QTest::qWait(260);
    QCOMPARE(fixture.strip->opacity(), 0.0);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, bottom);
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailContent_data()
{
    QTest::addColumn<QString>("fixtureKind");
    for (const auto *name : { "jpeg", "png", "raw", "eps", "svg", "ppm", "corrupt" })
        QTest::newRow(name) << QString::fromLatin1(name);
}

void WindowBehaviorTests::testThumbnailContent()
{
    QFETCH(QString, fixtureKind);
    ThumbnailWindow fixture(1);
    QString path;
    QColor expected;
    if (fixtureKind == "jpeg" || fixtureKind == "png") {
        path = fixture.dir.filePath("02." + fixtureKind);
        const QSize dimensions = fixtureKind == "jpeg" ? QSize(6000, 4000) : QSize(2500, 2000);
        expected = fixtureKind == "jpeg" ? QColor(Qt::green) : QColor(Qt::red);
        QImage input(dimensions, QImage::Format_RGB32);
        input.fill(expected);
        QVERIFY(input.save(path));
    } else if (fixtureKind == "raw") {
        path = fixture.dir.filePath("02.dng");
        QVERIFY(QFile::copy(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/bayer.dng"),
                            path));
    } else if (fixtureKind == "eps") {
        path = createEPSVectorImage(fixture.dir, QStringLiteral("02"));
        QVERIFY(!path.isEmpty());
    } else {
        path = fixture.dir.filePath(fixtureKind == "corrupt" ? "02.png" : "02." + fixtureKind);
        QByteArray bytes;
        if (fixtureKind == "svg") {
            expected = Qt::blue;
            bytes = "<svg xmlns='http://www.w3.org/2000/svg' width='6000' height='4000'>"
                    "<rect width='6000' height='4000' fill='blue'/></svg>";
        } else if (fixtureKind == "ppm") {
            expected = Qt::green;
            bytes = "P6\n2 2\n255\n" + QByteArray::fromHex("00ff0000ff0000ff0000ff00");
        } else {
            bytes = "Not a PNG image";
        }
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
    }

    qvApp->invalidateFolderListings();
    fixture.view->thumbnailImageCore().refreshThumbnailListing();
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    const auto target = [&] {
        for (const auto &cell : fixture.strip->cells()) {
            if (cell.path == path)
                return cell;
        }
        return QVThumbnailStrip::Cell{ };
    };
    QTRY_VERIFY_WITH_TIMEOUT(!target().version.isEmpty(), 10000);
    const auto cell = target();
    const auto &preview = cell.preview;
    if (fixtureKind == "corrupt") {
        QVERIFY(preview.isNull());
        QVERIFY(cell.rect.isValid());
        return;
    }

    QVERIFY2(!preview.isNull(), qPrintable(path));
    const qreal dpr = fixture.view->viewport()->devicePixelRatioF();
    QVERIFY(preview.width() <= std::ceil(cell.rect.width() * dpr));
    QVERIFY(preview.height() <= std::ceil(cell.rect.height() * dpr));
    const QColor center = preview.pixelColor(preview.rect().center());
    QVERIFY(center.alpha() > 0);
    if (expected.isValid()) {
        QVERIFY(std::abs(center.red() - expected.red()) <= 12);
        QVERIFY(std::abs(center.green() - expected.green()) <= 12);
        QVERIFY(std::abs(center.blue() - expected.blue()) <= 12);
    }
    if (fixtureKind == "eps") {
        QVERIFY(center.lightness() < 32);
        const QColor square = preview.pixelColor(preview.width() / 4, preview.height() / 2);
        QVERIFY(square.lightness() > 224);
    }
}

void WindowBehaviorTests::testThumbnailTransition()
{
    if (QVCocoaFunctions::reduceThumbnailMotion())
        QSKIP("Reduce Motion is enabled on the test host.");
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    fixture.window.nextFile();
    QTRY_VERIFY(fixture.strip->transitionProgress() > 0 && fixture.strip->transitionProgress() < 1);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.next);
    QVERIFY(fixture.strip->hitTest(fixture.nextCenter()));
    QTRY_COMPARE(fixture.strip->transitionProgress(), 1.0);
    QVERIFY(qAbs(fixture.cellCenter(1).x() - fixture.strip->panelRect().center().x()) <= 1);
}

void WindowBehaviorTests::testThumbnailWheelBrowse()
{
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const qreal zoom = fixture.view->getZoomLevel();
    const int horizontal = fixture.view->horizontalScrollBar()->value();
    const int vertical = fixture.view->verticalScrollBar()->value();
    const QPoint pos = fixture.strip->panelRect().center();
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, QPoint(0, -120)));
    QCOMPARE(fixture.strip->browseIndex(), 1.0);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
    QCOMPARE(fixture.view->getZoomLevel(), zoom);
    QCOMPARE(fixture.view->horizontalScrollBar()->value(), horizontal);
    QCOMPARE(fixture.view->verticalScrollBar()->value(), vertical);
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, QPoint(100, -120)));
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, QPoint(121, -120)));
    QCOMPARE(fixture.strip->browseIndex(), 3.0);
}

void WindowBehaviorTests::testThumbnailScrollMomentum()
{
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint pos = fixture.strip->panelRect().center();
    const QPoint outside(fixture.view->viewport()->width() / 2, 160);
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, { }, Qt::ScrollBegin));
    QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(-76, 0), { }, Qt::ScrollUpdate));
    QCOMPARE(fixture.strip->browseIndex(), 0.5);
    QVERIFY(sendThumbnailWheel(fixture, outside, { }, { }, Qt::ScrollEnd));
    QVERIFY(sendThumbnailWheel(fixture, outside, QPoint(-76, 0), { }, Qt::ScrollMomentum));
    QCOMPARE(fixture.strip->browseIndex(), 1.0);
    QVERIFY(sendThumbnailWheel(fixture, outside, QPoint(0, 3), { }, Qt::ScrollMomentum));
    QCOMPARE(fixture.strip->browseIndex(), 1.0);
    const auto settled = fixture.nextCenter();
    QTest::qWait(400);
    QCOMPARE(fixture.nextCenter(), settled);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailPhasedScrollDirection_data()
{
    QTest::addColumn<QPoint>("forward");
    QTest::addColumn<int>("direction");
    QTest::newRow("horizontal-forward") << QPoint(-1, 0) << 1;
    QTest::newRow("vertical-backward") << QPoint(0, 1) << -1;
}

void WindowBehaviorTests::testThumbnailPhasedScrollDirection()
{
    QFETCH(QPoint, forward);
    QFETCH(int, direction);
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint pos = fixture.strip->panelRect().center();
    const QPoint outside(fixture.view->viewport()->width() / 2, 160);
    const QPoint cross(-forward.y(), forward.x());
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, QPoint(0, -360)));
    qreal expected = 3.0;
    QCOMPARE(fixture.strip->browseIndex(), expected);

    QVERIFY(sendThumbnailWheel(fixture, pos, { }, { }, Qt::ScrollBegin));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * 76, { }, Qt::ScrollUpdate));
    expected += direction * 0.5;
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * -3, { }, Qt::ScrollUpdate));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * 76, { }, Qt::ScrollUpdate));
    expected += direction * 0.5;
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * -76, { }, Qt::ScrollUpdate));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * 38, { }, Qt::ScrollUpdate));
    expected += direction * 0.25;
    QCOMPARE(fixture.strip->browseIndex(), expected);

    // Deliberate reversal needs multiple samples and enough cumulative distance.
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * -4, { }, Qt::ScrollUpdate));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, cross * 90, { }, Qt::ScrollUpdate));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * -4, { }, Qt::ScrollUpdate));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * -8, { }, Qt::ScrollUpdate));
    expected -= direction * (8.0 / 152.0);
    QCOMPARE(fixture.strip->browseIndex(), expected);

    QVERIFY(sendThumbnailWheel(fixture, outside, forward * 76, { }, Qt::ScrollEnd));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, outside, forward * -76, { }, Qt::ScrollMomentum));
    expected -= direction * 0.5;
    QCOMPARE(fixture.strip->browseIndex(), expected);
    for (int i = 0; i < 2; ++i) {
        QVERIFY(sendThumbnailWheel(fixture, outside, forward * 76, { }, Qt::ScrollMomentum));
        QCOMPARE(fixture.strip->browseIndex(), expected);
    }

    QVERIFY(sendThumbnailWheel(fixture, pos, { }, { }, Qt::ScrollBegin));
    QVERIFY(sendThumbnailWheel(fixture, pos, forward * 76, { }, Qt::ScrollUpdate));
    expected += direction * 0.5;
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, { }, Qt::ScrollEnd));
    QCOMPARE(fixture.strip->browseIndex(), expected);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailUnphasedScrollDirection()
{
    const QPointingDevice touchpad(
            QStringLiteral("unphased touchpad"), 3, QInputDevice::DeviceType::TouchPad,
            QPointingDevice::PointerType::Finger, QInputDevice::Capability::PixelScroll, 5, 0);
    const QPointingDevice mouse(QStringLiteral("wheel mouse"), 4, QInputDevice::DeviceType::Mouse,
                                QPointingDevice::PointerType::Generic,
                                QInputDevice::Capability::Scroll, 1, 3);
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint pos = fixture.strip->panelRect().center();
    const auto sendPad = [&](const QPoint &pixel) {
        return sendThumbnailWheel(fixture, pos, pixel, { }, Qt::NoScrollPhase, &touchpad);
    };
    const auto sendMouse = [&](const QPoint &pixel, const QPoint &angle) {
        return sendThumbnailWheel(fixture, pos, pixel, angle, Qt::NoScrollPhase, &mouse);
    };

    QVERIFY(sendMouse({ }, QPoint(-360, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 3.0);
    QVERIFY(sendPad(QPoint(-76, 30)));
    QCOMPARE(fixture.strip->browseIndex(), 3.5);
    QVERIFY(sendPad(QPoint(0, 19)));
    QCOMPARE(fixture.strip->browseIndex(), 3.5);
    QVERIFY(sendPad(QPoint(-38, 76)));
    QCOMPARE(fixture.strip->browseIndex(), 3.75);
    QVERIFY(sendPad(QPoint(3, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 3.75);
    QVERIFY(sendPad(QPoint(-38, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 4.0);

    QTest::qWait(180);
    QVERIFY(sendPad(QPoint(30, 76)));
    QCOMPARE(fixture.strip->browseIndex(), 3.5);
    // Cocoa can attach estimated pixel deltas to ordinary wheel input.
    QVERIFY(sendMouse(QPoint(-76, 30), QPoint(-120, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 4.0);
    QVERIFY(sendMouse(QPoint(76, 0), QPoint(120, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 3.5);
    QVERIFY(sendMouse(QPoint(0, -76), QPoint(0, -120)));
    QCOMPARE(fixture.strip->browseIndex(), 4.0);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailWheelOutside()
{
    ScopedOptionValues options(
            { { "viewporthorizontalscrollaction", int(Qv::ViewportScrollAction::Navigate) } });
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    sendThumbnailWheel(fixture, QPoint(400, 140), { }, QPoint(-120, 0));
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.next);
}

void WindowBehaviorTests::testThumbnailScrollBounds()
{
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint pos = fixture.strip->panelRect().center();
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, QPoint(-12000, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 4.0);
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, QPoint(-120, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 5.0);
    QVERIFY(sendThumbnailWheel(fixture, pos, { }, QPoint(12000, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 1.0);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailClickAfterScroll()
{
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const auto target =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(5).absoluteFilePath;
    QCOMPARE(fixture.cellCenter(5), QPoint(-1, -1));
    QVERIFY(sendThumbnailWheel(fixture, fixture.strip->panelRect().center(), { }, QPoint(-600, 0)));
    const QPoint pos = fixture.cellCenter(5);
    QVERIFY(fixture.strip->panelRect().contains(pos));
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), target);
    QTRY_COMPARE(fixture.strip->transitionProgress(), 1.0);
    QCOMPARE(fixture.strip->browseIndex(), 5.0);
}

void WindowBehaviorTests::testThumbnailNativeBrowse()
{
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint pos = fixture.strip->panelRect().center();
    QVERIFY(sendNativeGesture(fixture.view, Qt::BeginNativeGesture, pos));
    QVERIFY(sendNativeGesture(fixture.view, Qt::PanNativeGesture, pos, 0, QPointF(-76, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 0.5);
    QVERIFY(sendNativeGesture(fixture.view, Qt::SwipeNativeGesture, pos, 180));
    QCOMPARE(fixture.strip->browseIndex(), 1.5);
    QVERIFY(sendNativeGesture(fixture.view, Qt::EndNativeGesture, pos));
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);

    const QPoint imagePoint = fixture.view->viewport()->rect().center();
    QVERIFY(sendNativeGesture(fixture.view, Qt::BeginNativeGesture, imagePoint));
    QVERIFY(sendNativeGesture(fixture.view, Qt::ZoomNativeGesture, imagePoint, 0.15));
    QVERIFY(sendNativeGesture(fixture.view, Qt::EndNativeGesture, imagePoint));
    QCOMPARE(fixture.strip->opacity(), 0.0);
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
}

void WindowBehaviorTests::testThumbnailReopenRecenters()
{
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QVERIFY(sendThumbnailWheel(fixture, fixture.strip->panelRect().center(), { }, QPoint(-240, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 2.0);
    sendMouseMove(fixture.view->viewport(), QPoint(400, 140));
    QTRY_COMPARE(fixture.strip->opacity(), 0.0);
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QCOMPARE(fixture.strip->browseIndex(), 0.0);
}

void WindowBehaviorTests::testThumbnailTransitionResize()
{
    if (QVCocoaFunctions::reduceThumbnailMotion())
        QSKIP("Reduce Motion is enabled on the test host.");
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const int initialWidth = fixture.strip->panelRect().width();
    fixture.window.nextFile();
    QTRY_VERIFY(fixture.strip->transitionProgress() < 1);
    fixture.window.resize(680, 600);
    QTRY_VERIFY(fixture.strip->panelRect().width() < initialWidth);
    QVERIFY(fixture.strip->transitionProgress() < 1);
    QTRY_COMPARE(fixture.strip->transitionProgress(), 1.0);
}

void WindowBehaviorTests::testThumbnailTransitionRetarget()
{
    if (QVCocoaFunctions::reduceThumbnailMotion())
        QSKIP("Reduce Motion is enabled on the test host.");
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const auto third =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(2).absoluteFilePath;
    fixture.window.nextFile();
    QTRY_VERIFY(fixture.strip->transitionProgress() < 1);
    fixture.window.nextFile();
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), third);
    QVERIFY(fixture.strip->transitionProgress() < 1);
    QTRY_COMPARE(fixture.strip->transitionProgress(), 1.0);
    QCOMPARE(fixture.strip->browseIndex(), 2.0);
}

namespace {
QVThumbnailStrip::Cell thumbnailCell(const ThumbnailWindow &fixture, const QString &path)
{
    for (const auto &cell : fixture.strip->cells()) {
        if (cell.path == path)
            return cell;
    }
    return { };
}

void revealNewThumbnail(ThumbnailWindow &fixture)
{
    qvApp->invalidateFolderListings();
    fixture.view->thumbnailImageCore().refreshThumbnailListing();
    QTRY_VERIFY(fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
}

QImage orientationLuma(const QImage &input)
{
    QImage image = input.scaled(32, 32, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (image.colorSpace().isValid())
        image = image.convertedToColorSpace(QColorSpace::SRgb);
    return image.convertToFormat(QImage::Format_Grayscale8);
}

double orientationCorrelation(const QImage &a, const QImage &b)
{
    if (a.isNull() || b.isNull())
        return -1;
    double sumA = 0, sumB = 0, sumAA = 0, sumBB = 0, sumAB = 0;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const double pa = a.constScanLine(y)[x];
            const double pb = b.constScanLine(y)[x];
            sumA += pa;
            sumB += pb;
            sumAA += pa * pa;
            sumBB += pb * pb;
            sumAB += pa * pb;
        }
    }
    const int count = a.width() * a.height();
    const double scale = std::sqrt((count * sumAA - sumA * sumA) * (count * sumBB - sumB * sumB));
    return scale > 0 ? (count * sumAB - sumA * sumB) / scale : -1;
}

void verifyRawThumbnailOrientation(ThumbnailWindow &fixture, const QString &path,
                                   const QImage &preview)
{
    QVERIFY(!preview.isNull());
    fixture.window.openFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              path, 15000);
    const auto main = fixture.view->thumbnailImageCore().getLoadedPixmap().toImage();
    QVERIFY(!main.isNull());
    const qreal ratio = qreal(main.width()) / main.height();
    QVERIFY(qAbs(ratio - qreal(preview.width()) / preview.height()) < 0.04);
    const auto mainLuma = orientationLuma(main);
    const auto previewLuma = orientationLuma(preview);
    const double aligned = orientationCorrelation(mainLuma, previewLuma);
    double alternative = -1;
    for (int angle : { 0, 90, 180, 270 }) {
        const auto rotated = previewLuma.transformed(QTransform().rotate(angle));
        if (angle != 0)
            alternative = qMax(alternative, orientationCorrelation(mainLuma, rotated));
        alternative = qMax(alternative,
                           orientationCorrelation(
                                   mainLuma, rotated.transformed(QTransform::fromScale(-1, 1))));
    }
    QVERIFY2(aligned > 0.80 && aligned - alternative > 0.10,
             qPrintable(QString("aligned=%1 best_alternative=%2").arg(aligned).arg(alternative)));
}

bool writeOrientedFixtureDng(const QString &path, quint16 orientation)
{
    QFile source(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/bayer.dng"));
    if (!source.open(QIODevice::ReadOnly))
        return false;
    auto bytes = source.readAll();
    if (bytes.size() < 10 || bytes.left(4) != QByteArray("II*\0", 4))
        return false;
    const qsizetype directory = qFromLittleEndian<quint32>(bytes.constData() + 4);
    if (directory > bytes.size() - 2)
        return false;
    const int count = qFromLittleEndian<quint16>(bytes.constData() + directory);
    if (bytes.size() - directory - 2 < count * 12)
        return false;
    for (int i = 0; i < count; ++i) {
        const qsizetype field = directory + 2 + i * 12;
        if (qFromLittleEndian<quint16>(bytes.constData() + field) == 274
            && qFromLittleEndian<quint16>(bytes.constData() + field + 2) == 3
            && qFromLittleEndian<quint32>(bytes.constData() + field + 4) == 1) {
            qToLittleEndian(orientation, bytes.data() + field + 8);
            QFile output(path);
            return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size();
        }
    }
    return false;
}
} // namespace

void WindowBehaviorTests::testThumbnailLongPng()
{
    ThumbnailWindow fixture(1);
    const QString path = fixture.dir.filePath("02-long.png");
    const QSize dimensions(3000, 24000);
    {
        QImage original(dimensions, QImage::Format_Grayscale8);
        QVERIFY(!original.isNull());
        for (int y = 0; y < original.height(); ++y)
            std::memset(original.scanLine(y), y < original.height() / 2 ? 32 : 224,
                        original.width());
        QVERIFY(original.save(path));
    }
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 15000);
    const auto cell = thumbnailCell(fixture, path);
    const auto &image = cell.preview;
    QVERIFY(!image.isNull());
    const qreal dpr = fixture.view->viewport()->devicePixelRatioF();
    QVERIFY(image.height() <= std::ceil(cell.rect.height() * dpr));
    QVERIFY(image.width() <= std::ceil(cell.rect.width() * dpr));
    QVERIFY(qAbs(qreal(image.width()) / image.height()
                 - qreal(dimensions.width()) / dimensions.height())
            < 0.012);
    QVERIFY(image.pixelColor(image.width() / 2, image.height() / 4).lightness() < 64);
    QVERIFY(image.pixelColor(image.width() / 2, 3 * image.height() / 4).lightness() > 192);
}

void WindowBehaviorTests::testThumbnailRawOrientation_data()
{
    QTest::addColumn<int>("orientation");
    QTest::newRow("exif6") << 6;
    QTest::newRow("exif8") << 8;
}

void WindowBehaviorTests::testThumbnailRawOrientation()
{
    QFETCH(int, orientation);
    ThumbnailWindow fixture(1);
    const QString path = fixture.dir.filePath("02-rotated.dng");
    QVERIFY(writeOrientedFixtureDng(path, quint16(orientation)));
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 15000);
    verifyRawThumbnailOrientation(fixture, path, thumbnailCell(fixture, path).preview);
}

void WindowBehaviorTests::testSampleRawThumbnails_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QSize>("openedSize");
    QTest::addColumn<qreal>("thumbnailRatio");
    QTest::newRow("axr") << QString("Sony-ILCE-9M3-7360_ExNR.AXR") << QSize(6000, 4000) << 1.5;
    QTest::newRow("crw") << QString("canon-powershot-g1.crw") << QSize() << 640.0 / 480;
    QTest::newRow("raf") << QString("fujifilm-finepix-s5000.raf") << QSize() << 1280.0 / 960;
    QTest::newRow("dcr") << QString("kodak-dcs760c.dcr") << QSize(3040, 2016) << 3040.0 / 2016;
    QTest::newRow("orf") << QString("olympus-c5060wz.orf") << QSize() << 160.0 / 120;
    QTest::newRow("iiq") << QString("phase-one-p40-plus.iiq") << QSize() << 304.0 / 220;
    QTest::newRow("srw") << QString("samsung-nx500.srw") << QSize() << 6480.0 / 4320;
    QTest::newRow("nefx") << QString("nikon-z8-monitor.nefx") << QSize() << 160.0 / 120;
}

void WindowBehaviorTests::testSampleRawThumbnails()
{
    QFETCH(QString, name);
    QFETCH(QSize, openedSize);
    QFETCH(qreal, thumbnailRatio);
    const auto samples = qEnvironmentVariable("FOVELLE_RAW_SAMPLES");
    if (samples.isEmpty())
        QSKIP("Set FOVELLE_RAW_SAMPLES to the samples directory.");
    const QString original = QDir(samples).filePath(name);
    if (QFileInfo(original).size() < 1024)
        QSKIP("The binary sample is unavailable.");

    ThumbnailWindow fixture(1);
    const auto path = fixture.dir.filePath("02." + QFileInfo(name).suffix());
    QVERIFY(QFile::link(original, path));
    revealNewThumbnail(fixture);
    QTRY_COMPARE(thumbnailCell(fixture, path).status, QVThumbnailStrip::PreviewStatus::Ready);
    const auto preview = thumbnailCell(fixture, path).preview;
    QVERIFY(!preview.isNull());
    QVERIFY(qAbs(qreal(preview.width()) / preview.height() - thumbnailRatio) < 0.03);

    if (openedSize.isValid()) {
        fixture.window.openFile(path);
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), path);
        QTRY_VERIFY(fixture.window.getIsPixmapLoaded());
        QCOMPARE(fixture.window.getCurrentFileDetails().baseImageSize, openedSize);
        QVERIFY(fixture.window.getCurrentFileDetails().sourceColor.isRaw);
    }

    // A thumbnail can be ready while the adjacent RAW is still being preloaded.
    // Retain the fixture's symlink until the decoder has finished with it.
    fixture.window.close();
    QVERIFY(QvAsync::drain(10000));
}

void WindowBehaviorTests::testThumbnailReportedSample_data()
{
    QTest::addColumn<QByteArray>("variable");
    QTest::addColumn<QSize>("expectedSize");
    QTest::newRow("jaguar-tiff") << QByteArray("FOVELLE_REPORTED_THUMBNAIL_TIFF")
                                 << QSize(11409, 8705);
    QTest::newRow("fireshot-png") << QByteArray("FOVELLE_REPORTED_THUMBNAIL_PNG")
                                  << QSize(3352, 24126);
    QTest::newRow("sony-arw") << QByteArray("FOVELLE_REPORTED_THUMBNAIL_ARW") << QSize(4672, 7008);
    QTest::newRow("nikon-nef") << QByteArray("FOVELLE_REPORTED_THUMBNAIL_NEF") << QSize(4256, 2832);
}

void WindowBehaviorTests::testThumbnailReportedSample()
{
    QFETCH(QByteArray, variable);
    QFETCH(QSize, expectedSize);
    const QString original = qEnvironmentVariable(variable.constData());
    if (original.isEmpty())
        QSKIP("Set the reported-sample path to run this local regression.");
    QVERIFY2(QVCocoaFunctions::thumbnailMayReadContent(original), qPrintable(original));
    ThumbnailWindow fixture(1);
    const QString path = fixture.dir.filePath("02." + QFileInfo(original).suffix());
    const bool tiff = variable.endsWith("_TIFF");
    const auto version = QVImageLoader::fileVersion(original);
    QVERIFY(!version.isEmpty());
    if (tiff)
        QVERIFY(QFile::link(original, path));
    else
        QVERIFY(QFile::copy(original, path));
    QElapsedTimer timer;
    timer.start();
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), tiff ? 60000 : 15000);
    const auto cell = thumbnailCell(fixture, path);
    qInfo() << "Reported thumbnail ms" << timer.elapsed();
    const QImage preview = cell.preview;
    QVERIFY(!preview.isNull());
    QVERIFY(qAbs(qreal(preview.width()) / preview.height()
                 - qreal(expectedSize.width()) / expectedSize.height())
            < 0.025);
    if (variable.endsWith("_PNG")) {
        const auto luma = orientationLuma(preview);
        int darkest = 255, brightest = 0;
        for (int y = 0; y < luma.height(); ++y) {
            for (int x = 0; x < luma.width(); ++x) {
                darkest = qMin(darkest, int(luma.constScanLine(y)[x]));
                brightest = qMax(brightest, int(luma.constScanLine(y)[x]));
            }
        }
        QVERIFY(brightest - darkest > 32);
    } else if (tiff) {
        // Downsampled from an independent sips export, with ICC converted to sRGB.
        const auto bytes = QByteArray::fromHex(
                "969bbac29b8a564d807889b68f52343884838167603e313b7171666b48434148"
                "5f6b6066484742404f515072886b572e4f4848596f68593a6b4c5453513e5f5d");
        QCOMPARE(bytes.size(), 64);
        const QImage reference(reinterpret_cast<const uchar *>(bytes.constData()), 8, 8, 8,
                               QImage::Format_Grayscale8);
        const auto observed = preview.scaled(8, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                      .convertToFormat(QImage::Format_Grayscale8);
        const auto correlation = orientationCorrelation(reference, observed);
        qInfo() << "Jaguar thumbnail" << preview.size() << "luma correlation" << correlation;
        QVERIFY(correlation > 0.90);
        QCOMPARE(preview.colorSpace(), QColorSpace(QColorSpace::SRgb));
        const qreal dpr = fixture.view->viewport()->devicePixelRatioF();
        QVERIFY(preview.width() <= qCeil(cell.rect.width() * dpr));
        QVERIFY(preview.height() <= qCeil(cell.rect.height() * dpr));
        QVERIFY(!cell.currentProxy);
        QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
        QCOMPARE(QVImageLoader::fileVersion(original), version);
    } else {
        verifyRawThumbnailOrientation(fixture, path, preview);
        if (variable.endsWith("_NEF")) {
            // The slow lane may have only its visible allowance left.
            bool allowQt = true, limited = false;
            const auto embedded = QVCocoaFunctions::readThumbnail(
                    path, 288, QFileInfo(path).size(), allowQt, limited, 128 * 1024 * 1024);
            QVERIFY(!limited && !allowQt);
            verifyRawThumbnailOrientation(fixture, path, embedded);
        }
    }
}

namespace {
QByteArray pngFixtureChunk(const QByteArray &type, const QByteArray &payload)
{
    QByteArray chunk(4, '\0');
    qToBigEndian(quint32(payload.size()), chunk.data());
    chunk.append(type);
    chunk.append(payload);
    const auto crc = crc32(0, reinterpret_cast<const Bytef *>(chunk.constData() + 4),
                           uInt(chunk.size() - 4));
    char checksum[4];
    qToBigEndian(quint32(crc), checksum);
    chunk.append(checksum, sizeof(checksum));
    return chunk;
}

bool writeThumbnailPng(const QString &path, const QSize &size, bool adam7,
                       const QByteArray &variant)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const auto write = [&file](const QByteArray &bytes) {
        return file.write(bytes) == bytes.size();
    };
    QByteArray header(13, '\0');
    qToBigEndian(quint32(size.width()), header.data());
    qToBigEndian(quint32(size.height()), header.data() + 4);
    header[8] = adam7 ? 16 : 8;
    header[9] = adam7 ? 6 : 2;
    header[12] = adam7 ? 1 : 0;
    if (!write(QByteArray::fromHex("89504e470d0a1a0a")) || !write(pngFixtureChunk("IHDR", header)))
        return false;
    if (variant == "file-limit")
        return file.resize(2LL * 1024 * 1024 * 1024 + 1);
    if (variant == "pixel-limit" || variant == "edge-limit")
        return write(pngFixtureChunk("IEND", { }));
    if (adam7
        && (!write(pngFixtureChunk(
                    "eXIf",
                    QByteArray::fromHex("49492a0008000000010012010300010000000600000000000000")))
            || !write(pngFixtureChunk("cICP", QByteArray::fromHex("0c0d0001")))))
        return false;

    z_stream stream{ };
    if (deflateInit(&stream, Z_BEST_SPEED) != Z_OK)
        return false;
    const auto cleanup = qScopeGuard([&stream] { deflateEnd(&stream); });
    QByteArray compressed(64 * 1024, '\0');
    const auto feed = [&](QByteArray &row, const int flush) {
        stream.next_in = reinterpret_cast<Bytef *>(row.data());
        stream.avail_in = uInt(row.size());
        do {
            stream.next_out = reinterpret_cast<Bytef *>(compressed.data());
            stream.avail_out = uInt(compressed.size());
            const int status = deflate(&stream, flush);
            if (status != Z_OK && status != Z_STREAM_END)
                return false;
            const int written = int(compressed.size()) - int(stream.avail_out);
            if (written > 0 && !write(pngFixtureChunk("IDAT", compressed.left(written))))
                return false;
            if (status == Z_STREAM_END)
                return true;
        } while (stream.avail_in != 0 || stream.avail_out == 0);
        return flush != Z_FINISH;
    };
    constexpr int starts[7][2] = { { 0, 0 }, { 4, 0 }, { 0, 4 }, { 2, 0 },
                                   { 0, 2 }, { 1, 0 }, { 0, 1 } };
    constexpr int strides[7][2] = { { 8, 8 }, { 8, 8 }, { 4, 8 }, { 4, 4 },
                                    { 2, 4 }, { 2, 2 }, { 1, 2 } };
    for (int pass = 0; pass < (adam7 ? 7 : 1); ++pass) {
        const int startX = adam7 ? starts[pass][0] : 0;
        const int startY = adam7 ? starts[pass][1] : 0;
        const int stepX = adam7 ? strides[pass][0] : 1;
        const int stepY = adam7 ? strides[pass][1] : 1;
        QByteArray upper(1, '\0'), lower(1, '\0');
        for (int x = startX; x < size.width(); x += stepX) {
            upper.append(adam7 ? QByteArray::fromHex("a00040002000ffff")
                               : QByteArray::fromHex("ff0000"));
            lower.append(adam7 ? QByteArray::fromHex("20004000a0008080")
                               : QByteArray::fromHex("0000ff"));
        }
        for (int y = startY; y < size.height(); y += stepY) {
            if (!feed(y < size.height() / 2 ? upper : lower, Z_NO_FLUSH))
                return false;
        }
    }
    QByteArray end;
    return feed(end, Z_FINISH) && (variant == "truncated" || write(pngFixtureChunk("IEND", { })));
}

void verifyThumbnailBounds(const ThumbnailWindow &fixture, const QVThumbnailStrip::Cell &cell,
                           const QSize &source)
{
    const QImage &image = cell.preview;
    QVERIFY(!image.isNull());
    QVERIFY(!cell.currentProxy);
    const qreal dpr = fixture.view->viewport()->devicePixelRatioF();
    const QSize limits(qCeil(cell.rect.width() * dpr), qCeil(cell.rect.height() * dpr));
    QVERIFY(image.width() <= limits.width());
    QVERIFY(image.height() <= limits.height());
    if (source.isValid()) {
        const QSize ideal = source.scaled(limits, Qt::KeepAspectRatio);
        QVERIFY(qAbs(image.width() - ideal.width()) <= 2);
        QVERIFY(qAbs(image.height() - ideal.height()) <= 2);
    }
    QCOMPARE(image.colorSpace(), QColorSpace(QColorSpace::SRgb));
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}
} // namespace

void WindowBehaviorTests::testThumbnailLargeWebp_data()
{
    QTest::addColumn<QString>("fixtureName");
    QTest::newRow("lossless-vp8l") << QStringLiteral("thumbnail-large-alpha.webp");
    QTest::newRow("lossy-vp8x") << QStringLiteral("thumbnail-large-lossy-alpha.webp");
}

void WindowBehaviorTests::testThumbnailLargeWebp()
{
    QFETCH(QString, fixtureName);
    ThumbnailWindow fixture(1);
    const QString path = fixture.dir.filePath("02-large.webp");
    QVERIFY(QFile::copy(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/") + fixtureName, path));
    revealNewThumbnail(fixture);
    QTRY_VERIFY(!thumbnailCell(fixture, path).version.isEmpty());
    const auto cell = thumbnailCell(fixture, path);
    QVERIFY(!cell.preview.isNull());
    verifyThumbnailBounds(fixture, cell, QSize(4200, 2400));
    const int x = cell.preview.width() / 2;
    const QColor upper = cell.preview.pixelColor(x, cell.preview.height() / 4);
    QVERIFY(upper.red() > 240 && upper.green() < 15 && upper.blue() < 15);
    QCOMPARE(upper.alpha(), 255);
    QCOMPARE(cell.preview.pixelColor(x, cell.preview.height() * 3 / 4).alpha(), 0);
}

void WindowBehaviorTests::testThumbnailStreamingPng_data()
{
    QTest::addColumn<bool>("adam7");
    QTest::newRow("rgb8") << false;
    QTest::newRow("oriented-adam7-rgba16") << true;
}

void WindowBehaviorTests::testThumbnailStreamingPng()
{
    QFETCH(bool, adam7);
    ThumbnailWindow fixture(1);
    const QString path = fixture.dir.filePath("02-large.png");
    const QSize source(8201, 12201);
    QVERIFY(writeThumbnailPng(path, source, adam7, { }));
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 30000);
    const auto cell = thumbnailCell(fixture, path);
    const auto &image = cell.preview;
    QVERIFY(!image.isNull());
    verifyThumbnailBounds(fixture, cell, adam7 ? source.transposed() : source);
    if (adam7) {
        const int y = image.height() / 2;
        const QColor left = image.pixelColor(image.width() / 4, y);
        const QColor right = image.pixelColor(image.width() * 3 / 4, y);
        QVERIFY(left.blue() > 145 && left.red() < 35);
        QVERIFY(right.red() > 170 && right.blue() < 35);
        QVERIFY(qAbs(left.alpha() - 128) <= 1);
        QCOMPARE(right.alpha(), 255);
    } else {
        const int x = image.width() / 2;
        QCOMPARE(image.pixelColor(x, image.height() / 4), QColor(Qt::red));
        QCOMPARE(image.pixelColor(x, image.height() * 3 / 4), QColor(Qt::blue));
    }
}

void WindowBehaviorTests::testThumbnailStreamingPngRejected_data()
{
    QTest::addColumn<QByteArray>("variant");
    QTest::addColumn<QSize>("source");
    QTest::newRow("file-limit") << QByteArray("file-limit") << QSize(8201, 12201);
    QTest::newRow("pixel-limit") << QByteArray("pixel-limit") << QSize(40000, 40000);
    QTest::newRow("edge-limit") << QByteArray("edge-limit") << QSize(65537, 1000);
    QTest::newRow("truncated") << QByteArray("truncated") << QSize(8201, 12201);
}

void WindowBehaviorTests::testThumbnailStreamingPngRejected()
{
    QFETCH(QByteArray, variant);
    QFETCH(QSize, source);
    ThumbnailWindow fixture(2);
    const QString path = fixture.dir.filePath("03-rejected.png");
    QVERIFY(writeThumbnailPng(path, source, false, variant));
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 30000);
    QVERIFY(thumbnailCell(fixture, path).preview.isNull());
    QTRY_VERIFY(!thumbnailCell(fixture, fixture.next).preview.isNull());
}

void WindowBehaviorTests::testThumbnailCorpus_data()
{
    QTest::addColumn<QString>("original");
    const QString base = qEnvironmentVariable("FOVELLE_THUMBNAIL_CORPUS");
    if (base.isEmpty()) {
        QTest::newRow("unconfigured") << QString();
        return;
    }
    for (const QString &name :
         { QStringLiteral("sdr_test"), QStringLiteral("hdr_test"), QStringLiteral("mix_test"),
           QStringLiteral("用于UI截图的示例图片") }) {
        const QDir dir(QDir(base).filePath(name));
        const auto files = dir.entryList(QDir::Files);
        if (files.isEmpty())
            QTest::newRow(qPrintable(name)) << dir.absolutePath();
        for (const QString &file : files) {
            QTest::newRow(qPrintable(name + '/' + file)) << dir.absoluteFilePath(file);
        }
    }
}

void WindowBehaviorTests::testThumbnailCorpus()
{
    QFETCH(QString, original);
    if (original.isEmpty())
        QSKIP("Set FOVELLE_THUMBNAIL_CORPUS to the mounted sample directory.");
    const QByteArray originalVersion = QVImageLoader::fileVersion(original);
    QVERIFY(!originalVersion.isEmpty());
    ThumbnailWindow fixture(1);
    const QString name = QFileInfo(original).fileName();
    const QString path = fixture.dir.filePath("02-" + name);
    QVERIFY(QFile::link(original, path));
    qvApp->invalidateFolderListings();
    fixture.view->thumbnailImageCore().refreshThumbnailListing();
    QTRY_VERIFY(fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 60000);
    const auto cell = thumbnailCell(fixture, path);
    qInfo() << name << cell.preview.size();
    QVERIFY(!cell.preview.isNull());

    QSize expected;
    QByteArray lumaHex;
    if (name == "5.webp") {
        expected = QSize(4275, 2451);
        lumaHex = "33251b44534c473d3b2d1c48675d574f5c21202650743f3e38103e1727871a29"
                  "292c65313e592e505e755f5995957d835267706f7d8d6a350e1c1a1a2c251a08";
    } else if (name == "9.png") {
        expected = QSize(23094, 31390);
        lumaHex = "a2a09d9b97979a95aea8a5aba7a39e97adbcaaa7aeada8a39fabb3a0afacab949"
                  "d9bac8e72a69e8d9492966849739382778893846d5e786660626d81706d635e";
    } else if (name == "macOS 2.webp") {
        expected = QSize(6016, 6016);
        lumaHex = "ceb4a1b1aa9c91bebabaa87876a8b7bd96985161654e887a2f2c318a8b2a32a03"
                  "46fb9c4c3a666a1b2a1d4b9b4e1be79cf8ac5a9a1ddcfc5ba84a5998fc0bc7b";
    }
    verifyThumbnailBounds(fixture, cell, expected);
    if (!lumaHex.isEmpty()) {
        // ImageIO reference exported independently from the preview queue.
        const auto bytes = QByteArray::fromHex(lumaHex);
        QCOMPARE(bytes.size(), 64);
        const QImage reference(reinterpret_cast<const uchar *>(bytes.constData()), 8, 8, 8,
                               QImage::Format_Grayscale8);
        const QImage actual =
                cell.preview.scaled(8, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_Grayscale8);
        const double correlation = orientationCorrelation(actual, reference);
        QVERIFY2(correlation > 0.9, qPrintable(QString::number(correlation)));
    }
    QCOMPARE(QVImageLoader::fileVersion(original), originalVersion);
}

void WindowBehaviorTests::testThumbnailOpenReportedFiles_data()
{
    QTest::addColumn<QString>("initial");
    QTest::addColumn<QString>("clickTarget");
    QTest::newRow("psd-to-large-png") << QStringLiteral("sdr_test/8.psd")
                                     << QStringLiteral("sdr_test/9.png");
    QTest::newRow("large-png") << QStringLiteral("sdr_test/9.png") << QString();
    QTest::newRow("hdr-jpeg") << QStringLiteral("hdr_test/1.JPG") << QString();
}

void WindowBehaviorTests::testThumbnailOpenReportedFiles()
{
    QFETCH(QString, initial);
    QFETCH(QString, clickTarget);
    const auto corpus = qEnvironmentVariable("FOVELLE_THUMBNAIL_CORPUS");
    if (corpus.isEmpty())
        QSKIP("Set FOVELLE_THUMBNAIL_CORPUS to the mounted sample directory.");
    const QDir root(corpus);
    const auto path = root.filePath(initial);
    QVERIFY(QFileInfo(path).isFile());
    ThumbnailWindow fixture(1);
    fixture.window.openFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              path, 120000);
    QTRY_VERIFY(fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const auto ready = [&] {
        const auto cells = fixture.strip->cells();
        int visible = 0;
        for (const auto &cell : cells) {
            if (cell.path.isEmpty() || !fixture.strip->panelRect().intersects(cell.rect.toRect()))
                continue;
            if (cell.preview.isNull())
                return false;
            ++visible;
        }
        return visible > 1;
    };
    QElapsedTimer thumbnails;
    thumbnails.start();
    QTRY_VERIFY_WITH_TIMEOUT(ready(), 60000);
    qInfo() << "VISIBLE_THUMBNAILS" << initial << thumbnails.elapsed() << "ms";

    if (!clickTarget.isEmpty()) {
        const auto target = root.filePath(clickTarget);
        const auto cell = thumbnailCell(fixture, target);
        QVERIFY(!cell.preview.isNull());
        QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, { }, cell.rect.center().toPoint());
        QTRY_COMPARE_WITH_TIMEOUT(
                fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), target, 120000);
        const auto &details = fixture.window.getCurrentFileDetails();
        QVERIFY(details.isNativeSDRLoaded);
        QCOMPARE(details.dimensions.decoded, QImageReader(target).size());
        const auto renderState = [&] {
            return fixture.view->nativePresentation().nativeMetalRendererDiagnostics();
        };
        QTRY_VERIFY_WITH_TIMEOUT(renderState().firstFramePresented, 10000);
        const auto first = renderState();
        QCOMPARE(first.sdrAuthoritativePresentedFrameCount, first.presentedFrameCount);
        fixture.view->zoomAbsolute(2, Qv::CalculateViewportCenterPos);
        QTRY_VERIFY_WITH_TIMEOUT(renderState().presentedRenderGeneration
                                         > first.presentedRenderGeneration,
                                 3000);
    }
}

namespace {
constexpr qint64 MiB = 1024 * 1024;

bool writeStripedTiff(const QString &path, const QSize &size, const int bits, const int channels,
                      const int orientation, const bool little, const qint64 fileBytes,
                      const QByteArray &resources = { })
{
    QByteArray header(little ? "II" : "MM");
    const auto appendNumber = [little, &header](auto value) {
        char bytes[sizeof(value)];
        if (little)
            qToLittleEndian(value, bytes);
        else
            qToBigEndian(value, bytes);
        header.append(bytes, sizeof(value));
    };
    constexpr quint16 TagCount = 12;
    constexpr quint32 DataOffset = 8 + 2 + TagCount * 12 + 4;
    const quint32 countsOffset = DataOffset + size.height() * 4;
    const quint32 bitsOffset = countsOffset + size.height() * 4;
    const quint32 stripeOffset = bitsOffset + channels * 2;
    const quint32 rowBytes = size.width() * channels * (bits / 8);
    const auto entry = [&appendNumber](quint16 tag, quint16 type, quint32 count, quint32 value) {
        appendNumber(tag);
        appendNumber(type);
        appendNumber(count);
        if (type == 3 && count == 1) {
            appendNumber(quint16(value));
            appendNumber(quint16(0));
        } else {
            appendNumber(value);
        }
    };

    appendNumber(quint16(42));
    appendNumber(quint32(8));
    appendNumber(TagCount);
    entry(256, 4, 1, size.width());
    entry(257, 4, 1, size.height());
    entry(258, 3, channels, channels == 1 ? bits : bitsOffset);
    entry(259, 3, 1, 1); // Uncompressed.
    entry(262, 3, 1, channels == 4 ? 5 : channels == 3 ? 2 : 1); // CMYK, RGB, gray.
    entry(273, 4, size.height(), DataOffset);
    entry(274, 3, 1, orientation);
    entry(277, 3, 1, channels);
    entry(278, 4, 1, 1); // One scanline per strip.
    entry(279, 4, size.height(), countsOffset);
    entry(284, 3, 1, 1); // Interleaved samples.
    if (resources.isEmpty())
        entry(339, 3, 1, 1); // Unsigned samples.
    else
        entry(34377, 1, resources.size(), stripeOffset + rowBytes * 2);
    appendNumber(quint32(0)); // No next IFD.
    // All strips in each half share one scanline. Trailing padding exercises the
    // encoded-file limit without writing hundreds of MiB into the test directory.
    for (int y = 0; y < size.height(); ++y)
        appendNumber(stripeOffset + (y < size.height() / 2 ? 0 : rowBytes));
    for (int y = 0; y < size.height(); ++y)
        appendNumber(rowBytes);
    for (int c = 0; c < channels; ++c)
        appendNumber(quint16(bits));
    if (channels == 4) {
        QByteArray dark(rowBytes, char(0));
        for (int x = 0; x < dark.size(); x += channels)
            dark[x + 3] = char(220);
        header += dark;
        header += QByteArray(rowBytes, char(0));
    } else {
        header += QByteArray(rowBytes, char(32));
        header += QByteArray(rowBytes, char(224));
    }
    header += resources;
    QFile file(path);
    // ImageIO also checks the nominal extent of uncompressed strips against
    // the file length, even when the strip table reuses the same scanline.
    const qint64 nominalBytes = stripeOffset + qint64(rowBytes) * size.height();
    return file.open(QIODevice::WriteOnly) && file.write(header) == header.size()
            && file.resize(qMax(fileBytes, qMax(nominalBytes, qint64(header.size()))));
}
} // namespace

void WindowBehaviorTests::testThumbnailLargeTiff_data()
{
    QTest::addColumn<QSize>("source");
    QTest::addColumn<int>("channels");
    QTest::addColumn<int>("bits");
    QTest::addColumn<int>("orientation");
    QTest::addColumn<bool>("little");
    QTest::addColumn<qint64>("bytes");
    QTest::newRow("ordinary") << QSize(128, 88) << 3 << 8 << 1 << true << qint64(0);
    QTest::newRow("file-only") << QSize(640, 480) << 3 << 8 << 1 << true << (256 * MiB + 1);
    QTest::newRow("pixels-only-rotated") << QSize(10000, 6401) << 1 << 8 << 6 << true << qint64(0);
    QTest::newRow("both-cmyk-big-endian")
            << QSize(12000, 7500) << 4 << 8 << 1 << false << (512 * MiB);
    QTest::newRow("integer-16-bit-file")
            << QSize(640, 480) << 1 << 16 << 6 << true << (256 * MiB + 1);
    QTest::newRow("integer-16-bit-pixels")
            << QSize(10000, 6401) << 1 << 16 << 1 << true << qint64(0);
}

void WindowBehaviorTests::testThumbnailLargeTiff()
{
    QFETCH(QSize, source);
    QFETCH(int, channels);
    QFETCH(int, bits);
    QFETCH(int, orientation);
    QFETCH(bool, little);
    QFETCH(qint64, bytes);
    ThumbnailWindow fixture(1);
    const auto path = fixture.dir.filePath("02.tiff");
    QVERIFY(writeStripedTiff(path, source, bits, channels, orientation, little, bytes));
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).preview.isNull(), 30000);
    const auto cell = thumbnailCell(fixture, path);
    QVERIFY(!cell.preview.isNull());
    const QSize oriented = orientation == 6 ? source.transposed() : source;
    verifyThumbnailBounds(fixture, cell, source.width() >= 640 ? oriented : QSize());
    const QImage luma = orientationLuma(cell.preview);
    const auto dark = orientation == 6 ? luma.constScanLine(16)[24] : luma.constScanLine(8)[16];
    const auto light = orientation == 6 ? luma.constScanLine(16)[8] : luma.constScanLine(24)[16];
    QVERIFY(light - dark > 50);
}

void WindowBehaviorTests::testThumbnailLargeTiffRejected_data()
{
    QTest::addColumn<QSize>("source");
    QTest::addColumn<int>("bits");
    QTest::addColumn<qint64>("bytes");
    QTest::newRow("file-limit") << QSize(640, 480) << 8 << (512 * MiB + 1);
    QTest::newRow("pixel-limit") << QSize(10001, 10000) << 8 << qint64(0);
    QTest::newRow("edge-limit") << QSize(32769, 10) << 8 << (256 * MiB + 1);
    QTest::newRow("high-depth-memory-limit") << QSize(10000, 8193) << 16 << qint64(0);
    QTest::newRow("jpeg-with-tiff-extension") << QSize() << 0 << (256 * MiB + 1);
    QTest::newRow("broken-directory") << QSize() << 0 << (256 * MiB + 2);
}

void WindowBehaviorTests::testThumbnailLargeTiffRejected()
{
    QFETCH(QSize, source);
    QFETCH(int, bits);
    QFETCH(qint64, bytes);
    ThumbnailWindow fixture(2);
    const auto path = fixture.dir.filePath("03.tiff");
    if (source.isValid()) {
        QVERIFY(writeStripedTiff(path, source, bits, 1, 1, true, bytes));
    } else {
        QImage jpeg(640, 480, QImage::Format_RGB32);
        jpeg.fill(Qt::yellow);
        if (bytes == 256 * MiB + 1)
            QVERIFY(jpeg.save(path, "JPEG"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Append));
        if (bytes == 256 * MiB + 2)
            QCOMPARE(file.write(QByteArray::fromHex("49492a00ffffffff")), 8);
        QVERIFY(file.resize(bytes));
    }
    bool allowQtFallback = true, limited = false;
    QVERIFY(QVCocoaFunctions::readThumbnail(path, 96, QFileInfo(path).size(), allowQtFallback,
                                            limited)
                    .isNull());

    revealNewThumbnail(fixture);
    QTRY_VERIFY(!thumbnailCell(fixture, fixture.next).preview.isNull());
    // A bound of the native thumbnail path is not a permanent failure.
    // The ordinary JPEG has a cheap subsampled path despite its padded file.
    if (bytes == 256 * MiB + 1 && !source.isValid()) {
        QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).preview.isNull(), 10000);
        const auto preview = thumbnailCell(fixture, path).preview;
        QCOMPARE(preview.pixelColor(preview.rect().center()), QColor(Qt::yellow));
    }
}

void WindowBehaviorTests::testThumbnailGalleryLargePng_data()
{
    QTest::addColumn<QString>("name");
    QTest::newRow("largest-file") << QStringLiteral("014 Muse on Pegasus - Odilon Redon 1907.png");
    QTest::newRow("largest-area") << QStringLiteral("032 Nativity - Athos Bulcao 1999.png");
}

void WindowBehaviorTests::testThumbnailGalleryLargePng()
{
    QFETCH(QString, name);
    const auto gallery = qEnvironmentVariable("FOVELLE_THUMBNAIL_GALLERY");
    if (gallery.isEmpty())
        QSKIP("Set FOVELLE_THUMBNAIL_GALLERY to the mounted gallery directory.");
    const auto original = QDir(gallery).filePath(name);
    const auto version = QVImageLoader::fileVersion(original);
    QVERIFY(!version.isEmpty());
    ThumbnailWindow fixture(1);
    const auto path = fixture.dir.filePath("02.png");
    QVERIFY(QFile::link(original, path));
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 120000);
    verifyThumbnailBounds(fixture, thumbnailCell(fixture, path), QImageReader(path).size());
    QCOMPARE(QVImageLoader::fileVersion(original), version);
}

void WindowBehaviorTests::testThumbnailLiveListing_data()
{
    QTest::addColumn<QString>("operation");
    QTest::newRow("add") << QStringLiteral("add");
    QTest::newRow("add-while-browsing") << QStringLiteral("browse");
    QTest::newRow("remove") << QStringLiteral("remove");
    QTest::newRow("nested-add") << QStringLiteral("nested");
}

void WindowBehaviorTests::testThumbnailLiveListing()
{
    QFETCH(QString, operation);
    ScopedOptionValues options({ { "loopfoldersenabled", false } });
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    if (operation == "add") {
        const auto added = createTestImage(fixture.dir, "00", Qt::cyan, QSize(120, 80));
        QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, added).preview.isNull(), 4000);
    } else if (operation == "browse") {
        const auto pos = fixture.strip->panelRect().center();
        QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(-190, 0), { }));
        const auto before = thumbnailCell(fixture, fixture.next).rect;
        QVERIFY(!before.isEmpty());
        const auto added = createTestImage(fixture.dir, "00", Qt::cyan);
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().folderFileInfoList.indexOfPath(
                             QFileInfo(added)), 0);
        QCOMPARE(thumbnailCell(fixture, fixture.next).rect, before);
    } else if (operation == "remove") {
        QVERIFY(!thumbnailCell(fixture, fixture.next).path.isEmpty());
        QVERIFY(QFile::remove(fixture.next));
        QTRY_VERIFY_WITH_TIMEOUT(thumbnailCell(fixture, fixture.next).path.isEmpty(), 4000);
    } else {
        // Recursive listings must also see a file in a directory with no images yet.
        QVERIFY(QDir(fixture.dir.path()).mkdir("sub"));
        QFile enable(fixture.dir.filePath("qv-recurse.txt"));
        QVERIFY(enable.open(QIODevice::WriteOnly));
        enable.close();
        QTRY_VERIFY(fixture.window.getCurrentFileDetails().folderFileInfoList.getIsRecursive());
        QImage cyan(120, 80, QImage::Format_RGB32);
        cyan.fill(Qt::cyan);
        const auto child = fixture.dir.filePath("sub/00.png");
        QVERIFY(cyan.save(child));
        QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, child).preview.isNull(), 4000);
    }
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailLiveReplacement_data()
{
    QTest::addColumn<bool>("atomic");
    QTest::newRow("in-place") << false;
    QTest::newRow("atomic-replace") << true;
}

void WindowBehaviorTests::testThumbnailLiveReplacement()
{
    QFETCH(bool, atomic);
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_VERIFY(!thumbnailCell(fixture, fixture.next).preview.isNull());
    const auto old = thumbnailCell(fixture, fixture.next).version;
    QImage replacement(120, 80, QImage::Format_RGB32);
    replacement.fill(Qt::magenta);
    if (atomic) {
        QSaveFile output(fixture.next);
        QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(replacement.save(&output, "PNG"));
        QVERIFY(output.commit());
    } else {
        QVERIFY(replacement.save(fixture.next));
    }
    QTRY_VERIFY_WITH_TIMEOUT(thumbnailCell(fixture, fixture.next).version != old
                                     && !thumbnailCell(fixture, fixture.next).preview.isNull(),
                             4000);
    QCOMPARE(thumbnailCell(fixture, fixture.next).preview.pixelColor(5, 5), QColor(Qt::magenta));
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailOffscreenDecode()
{
    ScopedOptionValues options({ { "loopfoldersenabled", false } });
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    const auto oldThird =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(2).absoluteFilePath;
    const auto target =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(6).absoluteFilePath;
    QVERIFY(QFile::remove(oldThird));
    const auto slow = fixture.dir.filePath("03-slow.eps");
    QFile eps(slow);
    QVERIFY(eps.open(QIODevice::WriteOnly));
    QVERIFY(eps.write("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 20 20\nshowpage\n") > 0);
    eps.close();

    const auto started = fixture.dir.filePath("started");
    const auto worker = fixture.dir.filePath("fake-gs");
    QFile script(worker);
    QVERIFY(script.open(QIODevice::WriteOnly));
    // exec makes the observed PID the renderer itself and avoids orphan children.
    QVERIFY(script.write("#!/bin/sh\nprintf '%s' \"$$\" > \"$FOVELLE_THUMBNAIL_TEST_START\"\nexec "
                         "/bin/sleep 8\n")
            > 0);
    script.close();
    QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                  | QFileDevice::ExeOwner));
    const auto old = qgetenv("FOVELLE_GHOSTSCRIPT");
    const auto reset = qScopeGuard([old] {
        if (old.isNull())
            qunsetenv("FOVELLE_GHOSTSCRIPT");
        else
            qputenv("FOVELLE_GHOSTSCRIPT", old);
        qunsetenv("FOVELLE_THUMBNAIL_TEST_START");
    });
    qputenv("FOVELLE_GHOSTSCRIPT", QFile::encodeName(worker));
    qputenv("FOVELLE_THUMBNAIL_TEST_START", QFile::encodeName(started));

    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(started), 2500);
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QFile pidFile(started);
    QVERIFY(pidFile.open(QIODevice::ReadOnly));
    const int pid = pidFile.readAll().toInt();
    QVERIFY(pid > 1);
    auto cleanup = qScopeGuard([pid] { ::kill(pid, SIGTERM); });
    QVERIFY(sendThumbnailWheel(fixture, fixture.strip->panelRect().center(), { }, QPoint(-720, 0)));
    QCOMPARE(fixture.strip->browseIndex(), 6.0);
    QVERIFY(thumbnailCell(fixture, slow).path.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, target).preview.isNull(), 1200);
    QTRY_VERIFY_WITH_TIMEOUT(::kill(pid, 0) == -1 && errno == ESRCH, 1200);
    cleanup.dismiss();
}

namespace {
struct ThumbnailWorkerGate
{
    std::shared_ptr<QSemaphore> entered = std::make_shared<QSemaphore>();
    std::shared_ptr<QSemaphore> gate = std::make_shared<QSemaphore>();
    int count;

    ThumbnailWorkerGate(QvAsync::Lane lane, int workers) : count(workers)
    {
        for (int i = 0; i < count; ++i)
            QvAsync::schedule(
                    [entered = entered, gate = gate] {
                        entered->release();
                        gate->acquire();
                    },
                    10, lane);
    }

    ~ThumbnailWorkerGate() { gate->release(count); }
};
} // namespace

void WindowBehaviorTests::testThumbnailClickWithBusySharedPool()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTRY_VERIFY(!thumbnailCell(fixture, fixture.next).preview.isNull());
    ThumbnailWorkerGate busy(QvAsync::Lane::Shared, 4);
    QTRY_COMPARE(busy.entered->available(), 4);
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, { }, fixture.nextCenter());
    QTRY_COMPARE_WITH_TIMEOUT(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              fixture.next, 1500);
}

void WindowBehaviorTests::testThumbnailValidationRetry()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    const auto third =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(2).absoluteFilePath;
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTRY_VERIFY(!thumbnailCell(fixture, third).preview.isNull());
    ThumbnailWorkerGate busy(QvAsync::Lane::ThumbnailActivation, 2);
    QTRY_COMPARE(busy.entered->available(), 2);
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, { }, fixture.nextCenter());
    QTest::qWait(950);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, { }, fixture.cellCenter(2));
    QTest::qWait(80);
    busy.gate->release();
    QTRY_COMPARE_WITH_TIMEOUT(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              third, 1500);
}

void WindowBehaviorTests::testThumbnailLateValidation()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    const auto third =
            fixture.window.getCurrentFileDetails().folderFileInfoList.at(2).absoluteFilePath;
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTRY_VERIFY(!thumbnailCell(fixture, third).preview.isNull());

    auto entered = std::make_shared<QSemaphore>();
    auto release = std::make_shared<QSemaphore>();
    auto finished = std::make_shared<QSemaphore>();
    const auto cleanup = qScopeGuard([release] { release->release(); });
    fixture.strip->setValidationReader(
            [entered, release, finished, old = fixture.next](const auto &path) {
                if (path != old)
                    return QVImageLoader::fileVersion(path);
                entered->release();
                release->acquire();
                const auto version = QVImageLoader::fileVersion(path);
                finished->release();
                return version;
            });
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, { }, fixture.nextCenter());
    QTRY_COMPARE(entered->available(), 1);
    QTest::qWait(900);
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, { }, fixture.cellCenter(2));
    QTRY_COMPARE_WITH_TIMEOUT(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              third, 1500);
    QVERIFY(!finished->available());
    release->release();
    QTRY_COMPARE(finished->available(), 1);
    QTest::qWait(80);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), third);
}

void WindowBehaviorTests::testThumbnailExpandedWebp()
{
    ThumbnailWindow fixture(1);
    const auto path = fixture.dir.filePath("02-wide.webp");
    QVERIFY(QFile::copy(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/thumbnail-42mp.webp"), path));
    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 15000);
    const auto cell = thumbnailCell(fixture, path);
    verifyThumbnailBounds(fixture, cell, QSize(7000, 6000));
    const auto &image = cell.preview;
    QVERIFY(!image.isNull());
    QVERIFY(image.pixelColor(image.width() / 4, image.height() / 2).red() > 200);
    QVERIFY(image.pixelColor(image.width() * 3 / 4, image.height() / 2).blue() > 170);
}

void WindowBehaviorTests::testThumbnailEmbeddedRaw()
{
    ThumbnailWindow fixture(1);
    const auto path = fixture.dir.filePath("02-large.dng");
    QVERIFY(QFile::copy(
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/thumbnail-embedded-raw-prefix.bin"), path));
    QFile dng(path);
    QVERIFY(dng.open(QIODevice::ReadWrite));
    QVERIFY(dng.resize(dng.size() + 10000LL * 6800 * 2));
    dng.close();
    QCOMPARE(QVCocoaFunctions::imagePixelSize(path), QSize(6800, 10000));

    revealNewThumbnail(fixture);
    QTRY_VERIFY_WITH_TIMEOUT(!thumbnailCell(fixture, path).version.isEmpty(), 10000);
    const auto cell = thumbnailCell(fixture, path);
    verifyThumbnailBounds(fixture, cell, QSize());
    const auto &image = cell.preview;
    QVERIFY(!image.isNull());
    QVERIFY(image.height() <= 128);
    QVERIFY(qAbs(image.width() * 2 - image.height()) <= 1);
    QVERIFY(image.pixelColor(image.width() / 4, image.height() / 2).blue() > 180);
    QVERIFY(image.pixelColor(image.width() * 3 / 4, image.height() / 2).red() > 190);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailPreviewStates()
{
    using Status = QVThumbnailStrip::PreviewStatus;
    ThumbnailWindow fixture(1);
    fixture.window.resize(1200, 600);
    const auto broken = fixture.dir.filePath("02.jpg");
    QFile jpg(broken);
    QVERIFY(jpg.open(QIODevice::WriteOnly));
    QVERIFY(jpg.write("unreadable jpg") > 0);
    jpg.close();
    const auto styled = fixture.dir.filePath("04.svg");
    QFile vector(styled);
    QVERIFY(vector.open(QIODevice::WriteOnly));
    QVERIFY(vector.write(
                    "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='80' "
                    "style='--bg:#e0f0ff;--fg:#ca382a;background:var(--bg)'>"
                    "<style>.node { fill:var(--fg); }</style>"
                    "<rect class='node' x='20' y='20' width='60' height='40'/></svg>")
            > 0);
    vector.close();
    const auto oversized = fixture.dir.filePath("03.svg");
    QFile svg(oversized);
    QVERIFY(svg.open(QIODevice::WriteOnly));
    QVERIFY(svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'>"
                      "<rect width='20' height='20' fill='red'/><!--")
            > 0);
    QCOMPARE(svg.write(QByteArray(MiB, ' ')), MiB);
    QVERIFY(svg.write("--></svg>") > 0);
    svg.close();
    qvApp->invalidateFolderListings();
    fixture.view->thumbnailImageCore().refreshThumbnailListing();
    QTRY_VERIFY(fixture.strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 1000));
    {
        ThumbnailWorkerGate busy(QvAsync::Lane::ThumbnailDecode, QvAsync::thumbnailDecodeWorkers());
        QTRY_COMPARE(busy.entered->available(), QvAsync::thumbnailDecodeWorkers());
        fixture.strip->focusStrip();
        QCOMPARE(thumbnailCell(fixture, broken).status, Status::Queued);
    }
    QTRY_COMPARE(thumbnailCell(fixture, broken).status, Status::Unavailable);
    QTRY_COMPARE(thumbnailCell(fixture, oversized).status, Status::Ready);
    QVERIFY(!thumbnailCell(fixture, oversized).preview.isNull());
    QTRY_COMPARE(thumbnailCell(fixture, styled).status, Status::Ready);
    const auto cssPreview = thumbnailCell(fixture, styled).preview;
    QCOMPARE(cssPreview.pixelColor(2, 2), QColor("#e0f0ff"));
    QCOMPARE(cssPreview.pixelColor(cssPreview.rect().center()), QColor("#ca382a"));
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTest::mouseClick(fixture.view->viewport(), Qt::LeftButton, { }, fixture.cellCenter(2));
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), oversized);
}

void WindowBehaviorTests::testThumbnailUnderSpeculativeBudgetExhaustion()
{
    using Status = QVThumbnailStrip::PreviewStatus;
    ThumbnailWindow fixture(1);
    const auto path = createTestImage(fixture.dir, "02-retry", Qt::blue);
    QVERIFY(!path.isEmpty());
    QFile svg(fixture.dir.filePath("03-vector.svg"));
    QVERIFY(svg.open(QIODevice::WriteOnly));
    QVERIFY(svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='120' height='40'>"
                      "<rect width='120' height='40' fill='red'/></svg>")
            > 0);
    svg.close();
    // A lease reserves accounting space without allocating image pixels.
    auto occupied = QvImage::reserveResources(QvImage::speculativeHeadroom(), true);
    QVERIFY(occupied);
    revealNewThumbnail(fixture);
    QTRY_COMPARE(thumbnailCell(fixture, path).status, Status::Ready);
    QTRY_COMPARE(thumbnailCell(fixture, svg.fileName()).status, Status::Ready);
    const auto vector = thumbnailCell(fixture, svg.fileName()).preview;
    QVERIFY(!vector.isNull());
    QCOMPARE(vector.pixelColor(vector.rect().center()), QColor(Qt::red));
    QCOMPARE(QvImage::speculativeHeadroom(), quint64(0));
    const auto cell = thumbnailCell(fixture, path);
    QVERIFY(!cell.preview.isNull());
    QCOMPARE(cell.preview.pixelColor(cell.preview.rect().center()), QColor(Qt::blue));
}

void WindowBehaviorTests::testThumbnailLoopContinuity()
{
    ScopedOptionValues options({ { "loopfoldersenabled", true } });
    ThumbnailWindow fixture(8);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint pos = fixture.strip->panelRect().center();
    const QPoint last = fixture.cellCenter(7);
    QVERIFY(last.x() >= 0);
    QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(-1, 0), { }));
    QCOMPARE(fixture.cellCenter(7), last - QPoint(1, 0));
    QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(1, 0), { }));
    QCOMPARE(fixture.cellCenter(7), last);
    QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(76, 0), { }));
    QCOMPARE(fixture.strip->browseIndex(), 7.5);
    QCOMPARE(fixture.cellCenter(7), last + QPoint(76, 0));
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
}

void WindowBehaviorTests::testThumbnailLoopDeduplication()
{
    ScopedOptionValues options({ { "loopfoldersenabled", true } });
    ThumbnailWindow fixture(2);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const QPoint start = fixture.nextCenter();
    const QPoint pos = fixture.strip->panelRect().center();
    QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(1, 0), { }));
    QCOMPARE(fixture.nextCenter(), start + QPoint(1, 0));
    QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(-1, 0), { }));
    QCOMPARE(fixture.nextCenter(), start);
    for (int delta : { -40, -40, 40, 40, 40, -40 }) {
        QVERIFY(sendThumbnailWheel(fixture, pos, QPoint(delta, 0), { }));
        QSet<int> indices;
        for (const auto &cell : fixture.strip->cells()) {
            if (cell.index < 0)
                continue;
            QVERIFY(!indices.contains(cell.index));
            indices.insert(cell.index);
        }
        QCOMPARE(indices.size(), 2);
    }
    QCOMPARE(fixture.nextCenter(), start);
}

void WindowBehaviorTests::testThumbnailIncrementalDrawing_data()
{
    QTest::addColumn<bool>("native");
    QTest::addColumn<bool>("scroll");
    QTest::newRow("qt-scroll") << false << true;
    QTest::newRow("native-scroll") << true << true;
    QTest::newRow("qt-update") << false << false;
    QTest::newRow("native-update") << true << false;
}

void WindowBehaviorTests::testThumbnailScrollSubmission_data()
{
    QTest::addColumn<bool>("native");
    QTest::newRow("qt") << false;
    QTest::newRow("native") << true;
}

void WindowBehaviorTests::testThumbnailScrollSubmission()
{
    QFETCH(bool, native);
    ScopedOptionValues options({ { "loopfoldersenabled", false } });
    ThumbnailWindow fixture(8);
    if (!native) {
        QFile svg(fixture.dir.filePath("00.svg"));
        QVERIFY(svg.open(QIODevice::WriteOnly));
        QVERIFY(svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'/>") > 0);
        svg.close();
        fixture.window.openFile(svg.fileName());
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                     svg.fileName());
    }
    QTRY_COMPARE(fixture.view->nativePresentation().usesNativeHDRNavigationOverlay(), native);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTRY_VERIFY(!thumbnailCell(fixture, fixture.next).preview.isNull());
    const auto buttons = fixture.strip->findChildren<QPushButton *>();
    const auto found = std::find_if(buttons.cbegin(), buttons.cend(), [](const QPushButton *button) {
        return button->isVisible() && button->accessibleName().startsWith("02.png,");
    });
    QVERIFY(found != buttons.cend());
    auto *button = *found;
    const auto input = fixture.strip->panelRect().center();
    QList<qint64> samples;
    for (int i = 0; i < 12; ++i) {
        QTest::qWait(22);
        const QPoint cellBefore = fixture.nextCenter();
        const int committedBefore = button->x();
        QElapsedTimer elapsed;
        elapsed.start();
        QVERIFY(sendThumbnailWheel(fixture, input, QPoint(-1, 0), { }));
        QVERIFY(sendThumbnailWheel(fixture, input, QPoint(-1, 0), { }));
        QVERIFY(sendThumbnailWheel(fixture, input, QPoint(-1, 0), { }));
        QCOMPARE(fixture.nextCenter(), cellBefore - QPoint(3, 0));
        QCOMPARE(button->x(), committedBefore);
        while (button->x() == committedBefore && elapsed.elapsed() < 100)
            QCoreApplication::processEvents();
        samples.append(elapsed.nsecsElapsed());
        QCOMPARE(button->x(), committedBefore - 3);
    }
    std::sort(samples.begin(), samples.end());
    qInfo() << "Thumbnail scroll application submit ms" << (native ? "native" : "qt")
            << "p50" << samples.at(6) / 1e6 << "max" << samples.constLast() / 1e6;
    if (qEnvironmentVariableIsSet("FOVELLE_THUMBNAIL_SCROLL_DISPLAY_PROBE")) {
        const auto panel = fixture.strip->panelRect();
        PerformanceDisplayProbe display(
                QRect(fixture.view->viewport()->mapToGlobal(panel.topLeft()), panel.size()));
        QTRY_VERIFY_WITH_TIMEOUT(display.available(), 3000);
        QTest::qWait(100);
        const auto initialFrames = display.frameCount();
        int deliveries = 0;
        bool allAccepted = true;
        qint64 duration = 0;
        QElapsedTimer elapsed;
        QTimer cadence;
        cadence.setTimerType(Qt::PreciseTimer);
        cadence.setInterval(8);
        connect(&cadence, &QTimer::timeout, &cadence, [&] {
            allAccepted &= sendThumbnailWheel(fixture, input, QPoint(-3, 0), { });
            if (++deliveries == 240) {
                duration = elapsed.nsecsElapsed();
                cadence.stop();
            }
        });
        elapsed.start();
        cadence.start();
        QTRY_VERIFY_WITH_TIMEOUT(duration > 0, 5000);
        QVERIFY(allAccepted);
        const auto frameCount = display.frameCount() - initialFrames;
        qInfo() << "Thumbnail sustained display updates" << (native ? "native" : "qt")
                << "frames" << frameCount << "fps" << frameCount * 1e9 / duration
                << "display maximum Hz" << display.maximumFramesPerSecond()
                << "input events" << deliveries << "duration ms" << duration / 1e6;
    }
    QVERIFY2(samples.at(6) < 6000000, "Idle scroll still waits for a full batch interval");
}

void WindowBehaviorTests::testThumbnailIncrementalDrawing()
{
    QFETCH(bool, native);
    QFETCH(bool, scroll);
    // Hover can request previews as soon as the fixture window opens.
    auto busy = std::make_unique<ThumbnailWorkerGate>(QvAsync::Lane::ThumbnailDecode,
                                                      QvAsync::thumbnailDecodeWorkers());
    QTRY_COMPARE(busy->entered->available(), QvAsync::thumbnailDecodeWorkers());
    ThumbnailWindow fixture(5);
    QTRY_VERIFY(fixture.strip->available());
    const auto svg = fixture.dir.filePath("00.svg");
    if (!native) {
        QFile file(svg);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'/>") > 0);
        file.close();
        fixture.window.openFile(svg);
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), svg);
        qvApp->invalidateFolderListings();
        fixture.view->thumbnailImageCore().refreshThumbnailListing();
    }
    QTRY_COMPARE(fixture.view->nativePresentation().usesNativeHDRNavigationOverlay(), native);
    QTRY_VERIFY(fixture.strip->available());
    const auto changed = native ? fixture.next : fixture.first;
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 1000));
    QTRY_VERIFY(fixture.strip->available());
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QVERIFY(thumbnailCell(fixture, changed).preview.isNull());
    busy.reset();
    QTRY_VERIFY(!thumbnailCell(fixture, changed).preview.isNull());
    QTRY_VERIFY(!thumbnailCell(fixture, fixture.next).preview.isNull());
    QTest::qWait(150);
    const auto background = fixture.strip->backgroundRasterCount();
    const auto tiles = fixture.strip->tileRasterCount();
    const auto uploads = fixture.view->nativePresentation().nativeMetalRendererDiagnostics().thumbnailUploadCount;
    if (scroll) {
        const auto before = thumbnailCell(fixture, changed).rect;
        QVERIFY(sendThumbnailWheel(fixture, fixture.strip->panelRect().center(), QPoint(-1, 0),
                                   { }));
        QCOMPARE(thumbnailCell(fixture, changed).rect, before.translated(-1, 0));
        QCOMPARE(fixture.strip->backgroundRasterCount(), background);
        // A fractional movement may reveal one edge tile.
        QVERIFY(fixture.strip->tileRasterCount() <= tiles + 1);
        QVERIFY(fixture.view->nativePresentation().nativeMetalRendererDiagnostics().thumbnailUploadCount <= uploads + 1);
        qInfo() << "Thumbnail scroll raster and upload deltas" << native
                << fixture.strip->backgroundRasterCount() - background
                << fixture.strip->tileRasterCount() - tiles
                << fixture.view->nativePresentation().nativeMetalRendererDiagnostics().thumbnailUploadCount - uploads;
        return;
    }

    QImage changedImage(120, 80, QImage::Format_RGB32);
    changedImage.fill(Qt::magenta);
    {
        QPainter painter(&changedImage);
        painter.fillRect(QRect(0, changedImage.height() / 2, changedImage.width(),
                               changedImage.height() / 2),
                         Qt::cyan);
    }
    QVERIFY(changedImage.save(changed));
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailCell(fixture, changed).preview.pixelColor(5, 5),
                              QColor(Qt::magenta), 4000);
    QCOMPARE(fixture.strip->backgroundRasterCount(), background);
    QVERIFY(fixture.strip->tileRasterCount() <= tiles + 2);
    QVERIFY(fixture.view->nativePresentation().nativeMetalRendererDiagnostics().thumbnailUploadCount <= uploads + 2);

    const QPoint center = thumbnailCell(fixture, changed).rect.center().toPoint();
    const QPoint origin = native ? fixture.view->viewport()->mapTo(&fixture.window, center)
                                 : center - fixture.strip->panelRect().topLeft();
    const auto stripePixels = [&] {
        const auto capture = native ? fixture.window.screen()->grabWindow(fixture.window.winId())
                                    : fixture.strip->grab();
        const auto image = capture.toImage();
        const qreal scale = capture.devicePixelRatio();
        const auto upper = (QPointF(origin + QPoint(0, -12)) * scale).toPoint();
        const auto lower = (QPointF(origin + QPoint(0, 12)) * scale).toPoint();
        if (!image.rect().contains(upper) || !image.rect().contains(lower))
            return std::pair{ QColor(), QColor() };
        return std::pair{ image.pixelColor(upper), image.pixelColor(lower) };
    };
    const auto correctStripes = [](const std::pair<QColor, QColor> &colors) {
        const auto &[upper, lower] = colors;
        return upper.isValid() && lower.isValid() && upper.red() > 180 && upper.blue() > 180
                && upper.red() - upper.green() > 100 && lower.green() - lower.red() > 100
                && lower.green() > 180 && lower.blue() > 180;
    };
    if (native)
        QTest::qWait(75);
    const auto colors = stripePixels();
    QVERIFY2(correctStripes(colors),
             qPrintable(colors.first.name() + QStringLiteral(" / ") + colors.second.name()));
    qInfo() << "Thumbnail raster and upload deltas" << native
            << fixture.strip->backgroundRasterCount() - background
            << fixture.strip->tileRasterCount() - tiles
            << fixture.view->nativePresentation().nativeMetalRendererDiagnostics().thumbnailUploadCount - uploads;
}

namespace {
QPoint frameThumbnailCenter(QVThumbnailStrip &strip, int index)
{
    for (const auto &cell : strip.cells()) {
        if (cell.index == index && strip.hitTest(cell.rect.center().toPoint()))
            return cell.rect.center().toPoint();
    }
    return { -1, -1 };
}

QImage thumbnailCaption(const QVThumbnailStrip::Cell &cell)
{
    const int start = qCeil(cell.rect.height() * cell.tile.devicePixelRatio());
    if (start >= cell.tile.height())
        return { };
    return cell.tile.copy(0, start, cell.tile.width(), cell.tile.height() - start);
}

void verifyThumbnailCaption(const QVThumbnailStrip::Cell &cell)
{
    const auto image = thumbnailCaption(cell);
    QVERIFY(!image.isNull());
    QRect ink;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) > 110)
                ink |= QRect(x, y, 1, 1);
        }
    }
    QVERIFY(!ink.isEmpty());
    QVERIFY(qAbs(ink.center().x() - image.rect().center().x()) <= 2);
    QVERIFY(ink.top() > 0 && ink.bottom() < image.height() - 1);
}

void moveToFrameThumbnailBand(MainWindow &window, QVGraphicsView &view)
{
    auto *viewport = view.viewport();
    const int y = qMax(0,
                       QVCocoaFunctions::getObscuredHeight(window.windowHandle())
                               - viewport->mapTo(&window, QPoint()).y());
    sendMouseMove(viewport, QPoint(viewport->width() / 2, y + 3));
}
} // namespace

void WindowBehaviorTests::testThumbnailRawScroll()
{
    using Status = QVThumbnailStrip::PreviewStatus;
    ScopedOptionValues options({ { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(12);
    const auto raw = fixture.dir.filePath("06-rotated.dng");
    QVERIFY(writeOrientedFixtureDng(raw, 6));
    qvApp->invalidateFolderListings();
    fixture.view->thumbnailImageCore().refreshThumbnailListing();
    const auto &listing = fixture.window.getCurrentFileDetails().folderFileInfoList;
    QTRY_VERIFY(listing.indexOfPath(QFileInfo(raw)) > 0);
    QTRY_VERIFY(fixture.strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 3000));
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const auto cell = [&] { return thumbnailCell(fixture, raw); };
    QVERIFY(cell().rect.isEmpty());

    // Approach the fixture from the right across the folder boundary.
    const auto pos = fixture.strip->panelRect().center();
    const auto &cells = fixture.strip->cells();
    const auto pitch = cells.at(1).rect.x() - cells.at(0).rect.x();
    const int distance = listing.size() - listing.indexOfPath(QFileInfo(raw));
    fixture.strip->trackpadScroll(pos, { distance * pitch, 0 }, Qt::ScrollBegin);
    QTimer moving;
    connect(&moving, &QTimer::timeout, &moving,
            [&] { fixture.strip->trackpadScroll(pos, { 0.25, 0 }, Qt::ScrollUpdate); });
    moving.start(25);
    // This DNG has no camera preview. A versioned Loading result means
    // the worker examined it without caching a miss or developing it.
    QTRY_VERIFY_WITH_TIMEOUT(!cell().version.isEmpty(), 5000);
    QTest::qWait(250);
    QCOMPARE(cell().status, Status::Loading);
    QVERIFY(cell().completedPreviewSize.isEmpty());
    moving.stop();
    fixture.strip->trackpadScroll(pos, { }, Qt::ScrollEnd);
    QTRY_COMPARE_WITH_TIMEOUT(cell().status, Status::Ready, 10000);
    const auto final = cell();
    QCOMPARE(final.completedPreviewSize, final.requestedPreviewSize);
    QCOMPARE(final.version, QVImageLoader::fileVersion(raw));
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
    verifyRawThumbnailOrientation(fixture, raw, final.preview);
}

void WindowBehaviorTests::testThumbnailContinuousScroll()
{
    ScopedOptionValues options({ { "loopfoldersenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    QString start = qEnvironmentVariable("FOVELLE_SCROLL_START");
    QString target = qEnvironmentVariable("FOVELLE_SCROLL_TARGET");
    QCOMPARE(start.isEmpty(), target.isEmpty());
    const bool local = !start.isEmpty();
    ThumbnailWindow fixture(local ? 1 : 16);
    QString vectorPath;
    if (!local) {
        start = fixture.first;
        target = fixture.dir.filePath("16.png");
        vectorPath = fixture.dir.filePath("08-text.svg");
        QFile svg(vectorPath);
        QVERIFY(svg.open(QIODevice::WriteOnly));
        QVERIFY(svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='120' height='80'>"
                          "<text x='5' y='40' font-family='Fovelle Missing Font'>Preview</text>"
                          "</svg>")
                > 0);
        svg.close();
        qvApp->invalidateFolderListings();
        fixture.view->thumbnailImageCore().refreshThumbnailListing();
    } else {
        fixture.window.openFile(start);
    }
    const auto details = [&]() -> const auto & { return fixture.window.getCurrentFileDetails(); };
    QTRY_COMPARE(details().fileInfo.absoluteFilePath(), start);
    QTRY_VERIFY(details().folderFileInfoList.indexOfPath(QFileInfo(target)) >= 0);
    if (!local)
        QTRY_VERIFY(details().folderFileInfoList.indexOfPath(QFileInfo(vectorPath)) >= 0);
    QTRY_VERIFY(fixture.strip->available());
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    const auto &listing = details().folderFileInfoList;
    const int first = listing.indexOfPath(QFileInfo(start));
    const int last = listing.indexOfPath(QFileInfo(target));
    QVERIFY(first >= 0 && last >= 0 && first != last);
    const int direction = last > first ? 1 : -1;
    const int count = qAbs(last - first) * 8;
    QCOMPARE(fixture.strip->browseIndex(), qreal(first));
    const auto input = fixture.strip->panelRect().center();
    const auto &cells = fixture.strip->cells();
    const int pitch = qRound(cells.at(1).rect.x() - cells.at(0).rect.x());
    QVERIFY(pitch > 0 && pitch % 8 == 0);
    const bool measure =
            local && qEnvironmentVariableIsSet("FOVELLE_THUMBNAIL_SCROLL_DISPLAY_PROBE");
    std::unique_ptr<PerformanceDisplayProbe> probe;
    if (measure) {
        const auto panel = fixture.strip->panelRect();
        probe = std::make_unique<PerformanceDisplayProbe>(
                QRect(fixture.view->viewport()->mapToGlobal(panel.topLeft()), panel.size()));
        QTRY_VERIFY_WITH_TIMEOUT(probe->available(), 3000);
        QTest::qWait(150);
    }
    const auto initial = probe ? probe->changedFrameTimes().size() : 0;
    const auto send = [&](int dx, Qt::ScrollPhase phase) {
        if (local)
            return sendScrollSample(fixture.view->viewport(), { qreal(dx), 0 }, phase, false, false,
                                    true, input);
        return sendThumbnailWheel(fixture, input, { dx, 0 }, { }, phase);
    };
    QVERIFY(send(0, Qt::ScrollBegin));
    QElapsedTimer timer;
    qint64 previous = 0, longest = 0;
    qreal slowestPosition = first;
    bool accepted = true, vectorReady = false;
    int steps = 0;
    qreal submitted = first;
    QList<qint64> latencies;
    fixture.strip->onStripSubmit = [&](bool) {
        if (submitted != fixture.strip->browseIndex()) {
            submitted = fixture.strip->browseIndex();
            latencies.append(timer.nsecsElapsed() - previous);
        }
    };
    const auto step = [&] {
        const auto now = timer.nsecsElapsed();
        const auto gap = now - std::exchange(previous, now);
        if (gap > longest) {
            longest = gap;
            slowestPosition = fixture.strip->browseIndex();
        }
        if (!local)
            vectorReady |= !thumbnailCell(fixture, vectorPath).preview.isNull();
        accepted &= send(-direction * pitch / 8, Qt::ScrollUpdate);
        ++steps;
        accepted &= fixture.strip->browseIndex() == first + direction * steps / 8.0;
    };
    timer.start();
    if (local) {
        // Let the final update drain inside the display loop as well.
        accepted &= PerformanceDisplayProbe::driveFrames(fixture.window.windowHandle()->winId(),
                                                         count + 3, [&](int index, double) {
                                                             if (index < count)
                                                                 step();
                                                         });
    } else {
        QEventLoop loop;
        QTimer cadence;
        cadence.setTimerType(Qt::PreciseTimer);
        cadence.setInterval(8);
        connect(&cadence, &QTimer::timeout, &loop, [&] {
            if (steps == count)
                loop.quit();
            else
                step();
        });
        cadence.start();
        loop.exec();
    }
    accepted &= send(0, Qt::ScrollEnd);
    if (local)
        QTest::qWait(100);
    fixture.strip->onStripSubmit = { };
    if (local) {
        std::sort(latencies.begin(), latencies.end());
        const auto submits = latencies.size();
        QVERIFY(submits > 0);
        qInfo() << "Scroll submits" << submits << "p50/p99/max ms"
                << latencies.at(submits / 2) / 1e6 << latencies.at(submits * 99 / 100) / 1e6
                << latencies.last() / 1e6;
        QCOMPARE(submitted, qreal(last));
        if (probe) {
            const auto changes = probe->changedFrameTimes().mid(initial);
            const double hz = probe->maximumFramesPerSecond();
            QVERIFY(hz > 0);
            double maxGap = 0;
            int misses = 0;
            for (int i = 1; i < changes.size(); ++i) {
                const auto gap = changes.at(i) - changes.at(i - 1);
                maxGap = qMax(maxGap, gap);
                misses += gap > 1.5 / hz;
            }
            qInfo() << "Scroll screen" << changes.size() << "gaps" << misses << "max ms"
                    << maxGap * 1000;
            QVERIFY(submits >= count * .99);
            QVERIFY(changes.size() >= count * .98);
            QVERIFY(maxGap < 2.5 / hz);
        }
    }
    qInfo() << "Continuous thumbnail scroll" << first << "to" << last << "steps" << steps
            << "max gap ms" << longest / 1e6 << "at" << slowestPosition;
    QVERIFY(accepted);
    QCOMPARE(fixture.strip->browseIndex(), qreal(last));
    QCOMPARE(details().fileInfo.absoluteFilePath(), start);
    QTRY_VERIFY(!thumbnailCell(fixture, target).preview.isNull());
    QTRY_COMPARE(thumbnailCell(fixture, target).tileOrdinal,
                 QStringLiteral("%1/%2").arg(last + 1).arg(listing.size()));
    verifyThumbnailCaption(thumbnailCell(fixture, target));
    // Optional local witness for the idle replacement of an embedded preview.
    const auto witness = qEnvironmentVariable("FOVELLE_SCROLL_VERIFY");
    if (local && !witness.isEmpty()) {
        using Status = QVThumbnailStrip::PreviewStatus;
        const auto cell = [&] { return thumbnailCell(fixture, witness); };
        QVERIFY(!cell().rect.isEmpty());
        const auto provisional = cell().preview;
        qInfo() << "Preview before idle" << provisional.size() << int(cell().status);
        QTRY_COMPARE_WITH_TIMEOUT(cell().status, Status::Ready, 10000);
        const auto final = cell();
        QVERIFY(!final.preview.isNull());
        QCOMPARE(final.version, QVImageLoader::fileVersion(witness));
        QCOMPARE(final.completedPreviewSize, final.requestedPreviewSize);
        QTRY_COMPARE(cell().tileSource, final.preview.cacheKey());
        const auto hash = QCryptographicHash::hash(
                QByteArrayView(reinterpret_cast<const char *>(final.preview.constBits()),
                               final.preview.sizeInBytes()),
                QCryptographicHash::Sha256);
        qInfo() << "Settled preview" << final.preview.size() << hash.toHex();
    }
    if (local)
        QVERIFY(longest < 50000000);
    else
        QVERIFY(vectorReady);
}

void WindowBehaviorTests::testThumbnailOrdinals()
{
    ScopedOptionValues options({ { "loopfoldersenabled", false } });
    ThumbnailWindow fixture(5);
    QTRY_VERIFY(fixture.strip->available());
    QTest::qWait(350);
    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTRY_VERIFY(fixture.strip->previewCount() >= 3);
    QHash<int, QImage> captions;
    for (const auto &cell : fixture.strip->cells()) {
        if (cell.index < 0) {
            QVERIFY(cell.tile.isNull());
            continue;
        }
        verifyThumbnailCaption(cell);
        QCOMPARE(cell.tileOrdinal, QStringLiteral("%1/5").arg(cell.index + 1));
        QVERIFY(fixture.strip->panelRect().contains(
                cell.rect.bottomLeft().toPoint()
                + QPoint(0, thumbnailCaption(cell).height() / cell.tile.devicePixelRatio() - 1)));
        captions.insert(cell.index, thumbnailCaption(cell));
    }
    QVERIFY(captions.contains(0) && captions.contains(1));
    QVERIFY(captions[0] != captions[1]);

    QVERIFY(!createTestImage(fixture.dir, "06", Qt::cyan).isEmpty());
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().folderFileInfoList.size(), 6);
    QTRY_VERIFY([&] {
        for (const auto &cell : fixture.strip->cells())
            if (cell.index == 0)
                return cell.tileOrdinal == "1/6" && !thumbnailCaption(cell).isNull()
                        && thumbnailCaption(cell) != captions[0];
        return false;
    }());
    QVERIFY(sendThumbnailWheel(fixture, fixture.strip->panelRect().center(), { }, QPoint(120, 0)));
    QTRY_COMPARE(fixture.strip->browseIndex(), 5.0);
    const auto lastPainted = [&] {
        return std::find_if(
                fixture.strip->cells().cbegin(), fixture.strip->cells().cend(),
                [](const auto &cell) { return cell.index == 5 && !cell.tile.isNull(); });
    };
    QTRY_VERIFY(lastPainted() != fixture.strip->cells().cend());
    verifyThumbnailCaption(*lastPainted());
    QCOMPARE(lastPainted()->tileOrdinal, QStringLiteral("6/6"));
}

void WindowBehaviorTests::testThumbnailPan_data()
{
    QTest::addColumn<bool>("frames");
    QTest::addColumn<QByteArray>("input");
    for (bool frames : { false, true }) {
        for (const auto *input : { "horizontal", "vertical", "diagonal", "sign", "native", "clean",
                                   "noisy", "priority", "unphased", "cancel", "tie", "hidden" })
            QTest::addRow(frames ? "frames-%s" : "files-%s", input) << frames << QByteArray(input);
    }
}

void WindowBehaviorTests::testThumbnailPan()
{
    QFETCH(bool, frames);
    QFETCH(QByteArray, input);
    ScopedOptionValues options({ { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(12);
    auto *view = fixture.view;
    auto *viewport = view->viewport();
    auto *strip = fixture.strip;
    const auto &movie = view->getLoadedMovie();
    if (frames) {
        fixture.window.openFile(createBase64Image(fixture.dir, "00", "gif", loopedMenuGif));
        strip = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
        QVERIFY(strip);
        QTRY_VERIFY(strip->available());
        view->seekFrame(2);
        QTRY_COMPARE(movie.currentFrameNumber(), 2);
    }
    QTRY_VERIFY(strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 3000));
    strip->focusStrip();
    QTRY_COMPARE(strip->opacity(), 1.0);
    const auto panel = strip->panelRect();
    const auto pos = panel.center();
    const auto start = strip->browseIndex();
    const qreal pitch = strip->cells().at(1).rect.x() - strip->cells().first().rect.x();
    const auto send = [&](QPointF delta, Qt::ScrollPhase phase) {
        return sendScrollSample(viewport, delta, phase, false, false, true, pos);
    };
    if (input == "priority") {
        // A burst should publish its latest geometry before queued background
        // callbacks. Do not rely on the timing of timers relative to those callbacks.
        QTest::qWait(150);
        QVERIFY(strip->canBrowseAt(pos));
        int submits = 0;
        int beforeWork = -1;
        qreal committed = start;
        QElapsedTimer elapsed;
        qint64 latency = 0;
        strip->onStripSubmit = [&](bool) {
            committed = strip->browseIndex();
            if (++submits == 1)
                latency = elapsed.nsecsElapsed();
        };
        QObject context;
        QMetaObject::invokeMethod(
                &context,
                [&] {
                    beforeWork = submits;
                    QThread::msleep(9);
                },
                Qt::QueuedConnection);
        elapsed.start();
        strip->trackpadScroll(pos, { -1, 0 }, Qt::ScrollBegin);
        strip->trackpadScroll(pos, { -2, 0 }, Qt::ScrollUpdate);
        strip->trackpadScroll(pos, { -3, 0 }, Qt::ScrollEnd);
        const auto synchronous = submits;
        QCoreApplication::processEvents();
        strip->onStripSubmit = { };
        qInfo() << "Strip submit ms" << latency / 1e6;
        QCOMPARE(synchronous, 0);
        QCOMPARE(beforeWork, 1);
        QCOMPARE(committed, start + 6 / pitch);
    } else if (input == "unphased") {
        const QPointingDevice pad(QStringLiteral("pad"), 5, QInputDevice::DeviceType::TouchPad,
                                  QPointingDevice::PointerType::Finger,
                                  QInputDevice::Capability::PixelScroll, 5, 0);
        QVERIFY(sendThumbnailWheel(fixture, pos, { 1, 0 }, { }, Qt::NoScrollPhase, &pad));
        QVERIFY(sendThumbnailWheel(fixture, pos, { 0, -19 }, { }, Qt::NoScrollPhase, &pad));
        QCOMPARE(strip->browseIndex(), start + 19 / pitch);
    } else if (input == "cancel") {
        QVERIFY(send({ 2, -2 }, Qt::ScrollBegin));
        QCOMPARE(strip->browseIndex(), start);
        QVERIFY(sendScrollSample(viewport, { -50, 0 }, Qt::ScrollEnd, false, true, true, pos));
        QCOMPARE(strip->browseIndex(), start);
        QVERIFY(send({ 0, -19 }, Qt::ScrollBegin));
        QCOMPARE(strip->browseIndex(), start + 19 / pitch);
    } else if (input == "tie") {
        for (int i = 0; i < 8; ++i)
            QVERIFY(send({ -2, 2 }, i ? Qt::ScrollUpdate : Qt::ScrollBegin));
        QCOMPARE(strip->browseIndex(), start + 16 / pitch);
        QVERIFY(send({ 0, 30 }, Qt::ScrollMomentum));
        QCOMPARE(strip->browseIndex(), start + 16 / pitch);
    } else if (input == "hidden") {
        strip->trackpadScroll(pos, { -19, 0 }, Qt::ScrollBegin);
        QCOMPARE(strip->browseIndex(), start + 19 / pitch);
        strip->suppress(true);
        QCoreApplication::processEvents();
        QVERIFY(strip->isHidden());
        QCOMPARE(strip->browseIndex(), -1.0);
    } else if (input == "native") {
        QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, pos));
        QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, pos, 0, { 0, -38 }));
        QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, pos));
        QCOMPARE(strip->browseIndex(), start + 38 / pitch);
    } else if (input == "diagonal") {
        QVERIFY(sendThumbnailWheel(fixture, pos, { 2, -2 }, { }, Qt::ScrollBegin));
        QVERIFY(sendThumbnailWheel(fixture, pos, { 1, -36 }, { }, Qt::ScrollUpdate));
        QVERIFY(sendThumbnailWheel(fixture, pos, { }, { }, Qt::ScrollEnd));
        QCOMPARE(strip->browseIndex(), start + 38 / pitch);
    } else if (input == "clean" || input == "noisy") {
        // Each display callback delivers one finger or momentum sample. Count
        // distinct submitted positions independently of preview completions.
        QTest::qWait(150);
        std::unique_ptr<PerformanceDisplayProbe> probe;
        if (qEnvironmentVariableIsSet("FOVELLE_THUMBNAIL_SCROLL_DISPLAY_PROBE")) {
            probe = std::make_unique<PerformanceDisplayProbe>(
                    QRect(viewport->mapToGlobal(panel.topLeft()), panel.size()));
            QTRY_VERIFY_WITH_TIMEOUT(probe->available(), 3000);
            QTest::qWait(150);
        }
        QVERIFY(strip->canBrowseAt(pos));
        const auto initial = probe ? probe->changedFrameTimes().size() : 0;
        constexpr int count = 120;
        constexpr int step = 3;
        int moved = 0, submitted = 0;
        qreal last = start;
        strip->onStripSubmit = [&](bool) {
            if (last != strip->browseIndex()) {
                last = strip->browseIndex();
                ++submitted;
            }
        };
        const auto drive = [&](int i, double) {
            if (i == 0)
                send(input == "noisy" ? QPointF(0, .25) : QPointF(), Qt::ScrollBegin);
            if (i == count / 2)
                send({ }, Qt::ScrollEnd);
            send({ -step, 0 }, i < count / 2 ? Qt::ScrollUpdate : Qt::ScrollMomentum);
            moved += qFuzzyCompare(strip->browseIndex(), start + (i + 1) * step / pitch);
        };
        QList<PerformanceDisplayProbe::Tick> ticks;
        const bool driven = PerformanceDisplayProbe::driveFrames(
                fixture.window.windowHandle()->winId(), count, drive, &ticks);
        send({ }, Qt::ScrollEnd);
        QTest::qWait(100);
        strip->onStripSubmit = { };
        QVERIFY(driven);
        qInfo() << "Strip pan" << "native"
                << view->nativePresentation().usesNativeHDRNavigationOverlay() << "inputs"
                << ticks.size() << "moved" << moved << "submitted" << submitted << "elapsed ms"
                << (ticks.last().input - ticks.first().input) * 1000;
        if (probe) {
            const auto changes = probe->changedFrameTimes().mid(initial);
            double maxGap = 0;
            for (int i = 1; i < changes.size(); ++i)
                maxGap = qMax(maxGap, changes.at(i) - changes.at(i - 1));
            qInfo() << "Changed samples" << changes.size() << "maximum Hz"
                    << probe->maximumFramesPerSecond() << "max gap ms" << maxGap * 1000;
            QVERIFY(changes.size() >= count * .95);
        }
        QCOMPARE(moved, count);
        QVERIFY(submitted >= count * .95);
        QCOMPARE(strip->browseIndex(), start + count * step / pitch);
        QCOMPARE(last, strip->browseIndex());
    } else {
        const bool vertical = input == "vertical";
        const QPointF noise = vertical || input == "sign" ? QPointF(.25, 0) : QPointF(0, .25);
        const QPointF movement = vertical ? QPointF(0, -19) : QPointF(-19, 0);
        QVERIFY(send(noise, Qt::ScrollBegin));
        QVERIFY(send(movement, Qt::ScrollUpdate));
        const auto expected = start + (input == "sign" ? 18.75 : 19) / pitch;
        QCOMPARE(strip->browseIndex(), expected);
        QVERIFY(send({ }, Qt::ScrollEnd));
        QVERIFY(send(movement, Qt::ScrollMomentum));
        QCOMPARE(strip->browseIndex(), expected + 19 / pitch);
    }
    if (frames) {
        QCOMPARE(movie.currentFrameNumber(), 2);
        QCOMPARE(movie.state(), QVMovie::Paused);
    } else {
        QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);
    }
}

void WindowBehaviorTests::testThumbnailTrackpad_data()
{
    QTest::addColumn<QByteArray>("scenario");
    for (const auto *name : { "horizontal", "vertical-padding", "frames" })
        QTest::newRow(name) << QByteArray(name);
}

void WindowBehaviorTests::testThumbnailTrackpad()
{
    QFETCH(QByteArray, scenario);
    ScopedOptionValues options({ { "thumbnailhoverenabled", true },
                                 { "framethumbnailhoverenabled", true },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(8, QSize(1200, 800));
    auto *view = fixture.view;
    auto *viewport = view->viewport();
    const auto send = [&](QPoint at, QPointF delta, Qt::ScrollPhase phase, bool cancel = false) {
        return sendScrollSample(viewport, delta, phase, false, cancel, true, at);
    };
    if (scenario == "frames") {
        const auto gif = createBase64Image(fixture.dir, "00", "gif", loopedMenuGif);
        QVERIFY(!gif.isEmpty());
        fixture.window.openFile(gif);
        auto *frames = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
        QVERIFY(frames);
        QTRY_VERIFY(frames->available());
        const auto &movie = view->getLoadedMovie();
        view->seekFrame(2);
        QTRY_COMPARE(movie.currentFrameNumber(), 2);
        QTRY_VERIFY(fixture.window.isActiveWindow());
        moveToFrameThumbnailBand(fixture.window, *view);
        QTRY_COMPARE(frames->opacity(), 1.0);
        const QPoint at = frames->panelRect().center();
        QCOMPARE(frames->browseIndex(), 2.0);
        QVERIFY(send(at, { 76, 0 }, Qt::ScrollBegin));
        QVERIFY(send(at, { }, Qt::ScrollEnd));
        QCOMPARE(frames->browseIndex(), 1.5);
        QCOMPARE(movie.currentFrameNumber(), 2);
        QCOMPARE(movie.state(), QVMovie::Paused);
        return;
    }

    auto *strip = fixture.strip;
    QTRY_VERIFY(strip->available());
    QTest::qWait(200);
    view->zoomAbsolute(3.0, Qv::CalculateViewportCenterPos);
    auto *x = view->horizontalScrollBar();
    auto *y = view->verticalScrollBar();
    for (auto *bar : { x, y }) {
        QVERIFY(bar->maximum() - bar->minimum() > 400);
        bar->setValue((bar->minimum() + bar->maximum()) / 2);
    }
    fixture.hover();
    QTRY_COMPARE(strip->opacity(), 1.0);
    const bool vertical = scenario == "vertical-padding";
    const auto movement = [vertical](double amount) {
        return vertical ? QPointF(0, -amount) : QPointF(-amount, 0);
    };
    const auto panel = strip->panelRect();
    const QPoint at = vertical ? QPoint(panel.left() + 1, panel.center().y()) : panel.center();
    QCOMPARE(strip->hitTest(at), !vertical);
    const auto outside = viewport->rect().center();
    const QPoint original(x->value(), y->value());
    const qreal zoom = view->getZoomLevel();
    QVERIFY(send(at, { }, Qt::ScrollBegin));
    QVERIFY(send(at, movement(.25), Qt::ScrollUpdate));
    QCOMPARE(strip->browseIndex(), .25 / 152);
    QVERIFY(send(outside, movement(75.75), Qt::ScrollUpdate));
    QCOMPARE(strip->browseIndex(), .5);
    QVERIFY(send(outside, { }, Qt::ScrollEnd));
    QVERIFY(send(outside, movement(76), Qt::ScrollMomentum));
    QCOMPARE(strip->browseIndex(), 1.0);
    QVERIFY(send(at, movement(76), Qt::ScrollBegin));
    QVERIFY(send(at, movement(76), Qt::ScrollEnd, true));
    QCOMPARE(strip->browseIndex(), 1.5);
    QCOMPARE(QPoint(x->value(), y->value()), original);
    QCOMPARE(view->getZoomLevel(), zoom);
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), fixture.first);

    // A fresh gesture beginning on the image cannot be stolen by the panel.
    QVERIFY(send(outside, { }, Qt::ScrollBegin));
    QVERIFY(send(at, { -12, -9 }, Qt::ScrollUpdate));
    QVERIFY(send(at, { }, Qt::ScrollEnd));
    QCOMPARE(QPoint(x->value(), y->value()), original + QPoint(12, 9));
    QCOMPARE(strip->browseIndex(), 1.5);

    QVERIFY(send(at, { }, Qt::ScrollBegin));
    strip->suppress(true);
    QVERIFY(send(outside, movement(76), Qt::ScrollUpdate));
    QVERIFY(send(outside, { }, Qt::ScrollEnd));
    QVERIFY(send(outside, movement(76), Qt::ScrollMomentum));
    QCOMPARE(QPoint(x->value(), y->value()), original + QPoint(12, 9));
}

void WindowBehaviorTests::testGifPreviewIndex()
{
    // Four pixels, 256-color global palette. Frame zero uses the LZW
    // "next dictionary entry" case. Later partial frames keep prior pixels.
    QByteArray gif = QByteArray::fromHex("47494638396104000100f70000");
    for (int i = 0; i < 256; ++i)
        gif += QByteArray(3, char(i));
    const int header = gif.size();
    for (int i = 0; i < 64; ++i) {
        gif += QByteArray::fromHex(i ? "21f9040501000000" : "21f9040401000000");
        gif += QByteArray::fromHex(i ? "2c01000000020001000008" : "2c00000000040001000008");
        const QList<int> codes = i ? QList<int>{ 256, i % 2 ? i : 0, i % 2 ? 0 : i, 257 }
                                   : QList<int>{ 256, 255, 258, 1, 257 };
        quint64 bits = 0;
        for (int k = 0; k < codes.size(); ++k)
            bits |= quint64(codes.at(k)) << (9 * k);
        const int bytes = (codes.size() * 9 + 7) / 8;
        gif.append(char(bytes));
        for (int k = 0; k < bytes; ++k)
            gif.append(char(bits >> (8 * k)));
        gif.append(char(0));
    }
    gif += ';';
    QTemporaryDir dir;
    const auto path = dir.filePath("sample.gif");
    const auto open = [&](const QByteArray &input, int count = 64) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(input) != input.size())
            return std::function<QImage(int)>();
        file.close();
        return QvImage::gifPreviewReader(path, { 4, 1 }, count);
    };
    const auto before = QvImage::speculativeHeadroom();
    auto read = open(gif);
    QVERIFY(read);
    QImageReader qt(path);
    QList<QImage> expected;
    for (int i = 0; i < 64; ++i) {
        const auto frame = qt.read();
        QVERIFY(!frame.isNull());
        expected.append(frame.convertToFormat(QImage::Format_RGB32));
    }
    for (int i = 63; i >= 0; --i)
        QCOMPARE(read(i), expected.at(i));
    for (int i : { 0, 15, 16, 31, 32, 48, 63, 4, 61 })
        QCOMPARE(read(i), expected.at(i));
    QVERIFY(read(-1).isNull() && read(64).isNull());

    // Simulate pressure by reserving accounting space, not image memory.
    // Find the smallest viable lease without duplicating the planner's formula.
    const auto normal = before - QvImage::speculativeHeadroom();
    read = { };
    QCOMPARE(QvImage::speculativeHeadroom(), before);
    quint64 low = 0;
    quint64 high = normal;
    while (low + 1 < high) {
        const auto mid = low + (high - low) / 2;
        auto held = QvImage::reserveResources(before - mid, false);
        QVERIFY(held);
        if (open(gif))
            high = mid;
        else
            low = mid;
    }
    QVERIFY(high < normal);
    for (const auto allowance : { low, high, (normal + high) / 2, normal - 1 }) {
        auto held = QvImage::reserveResources(before - allowance, false);
        QVERIFY(held);
        auto limited = open(gif);
        if (allowance == low) {
            QVERIFY(!limited);
        } else {
            QVERIFY(limited);
            for (int i : { 63, 62, 0, 1, 16, 15, 32, 61, 3, 47, 48, 63 })
                QCOMPARE(limited(i), expected.at(i));
            limited = { };
        }
        QCOMPARE(QvImage::speculativeHeadroom(), allowance);
    }
    QCOMPARE(QvImage::speculativeHeadroom(), before);

    // Exceed the old frame-count ceiling with a cheap, repeating fixture.
    const auto longGif = gif.left(header) + gif.mid(header).chopped(1).repeated(65) + ';';
    auto many = open(longGif, 65 * 64);
    QVERIFY(many);
    for (int i : { 4159, 4096, 4095, 17, 0 })
        QCOMPARE(many(i), expected.at(i % 64));

    QVERIFY(!open(gif.chopped(3)));
    auto unsupported = gif;
    unsupported[header + 3] = 8; // Restore background.
    QVERIFY(!open(unsupported));
    unsupported[header + 3] = 5; // Transparent first canvas.
    QVERIFY(!open(unsupported));
    unsupported = gif;
    unsupported[header + 8 + 9] = 0x40; // Interlaced.
    QVERIFY(!open(unsupported));
    unsupported = gif;
    unsupported[header + 8 + 5] = 5; // Outside the canvas.
    QVERIFY(!open(unsupported));
    auto broken = gif;
    broken[header + 8 + 12] = char(255);
    broken[header + 8 + 13] = char(255); // Invalid first LZW code.
    auto invalid = open(broken);
    QVERIFY(invalid && invalid(63).isNull());
    auto occupied = QvImage::reserveResources(QvImage::speculativeHeadroom(), true);
    QVERIFY(occupied);
    QCOMPARE(QvImage::speculativeHeadroom(), quint64(0));
    QVERIFY(!open(gif));
}

void WindowBehaviorTests::testFrameThumbnailLoopLayout()
{
    for (int width : { 392, 488, 800, 1120, 1440 }) {
        const QRectF viewport(0, 0, width, 500);
        for (int count = 0; count <= 14; ++count) {
            for (int current = 0; current < qMax(1, count); ++current) {
                const auto cells = QVThumbnailStrip::layout(viewport, count, current, true, true);
                if (count < 2) {
                    QVERIFY(cells.isEmpty());
                    continue;
                }
                const int radius = cells.size() / 2;
                QVERIFY(radius >= 1 && radius <= 4);
                if (width == 1120 && count == 10)
                    QCOMPARE(radius, 3);
                QCOMPARE(cells.at(radius).rect.center().x(), viewport.center().x());
                QVERIFY(cells.at(radius).rect.center().y() < viewport.center().y());
                // The nearest copy wins. The diametrically opposite frame goes right.
                for (int d = -radius; d <= radius; ++d) {
                    const bool occupied = d >= -(count - 1) / 2 && d <= count / 2;
                    QCOMPARE(cells.at(radius + d).index,
                             occupied ? (current + count + d) % count : -1);
                }
            }
        }
    }
}

void WindowBehaviorTests::testFrameThumbnailLoopNavigation()
{
    ScopedOptionValues options({ { "loopfoldersenabled", false },
                                 { "framethumbnailhoverenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture;
    fixture.window.resize(760, 485);
    fixture.window.openFile(createBase64Image(fixture.dir, "movie", "gif", loopedMenuGif));
    auto *strip = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(strip);
    QTRY_VERIFY(strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 3000));
    auto *viewport = fixture.view->viewport();
    const auto &movie = fixture.view->getLoadedMovie();
    fixture.view->seekFrame(0);
    QTRY_COMPARE(movie.currentFrameNumber(), 0);
    strip->focusStrip();
    QTRY_COMPARE(strip->opacity(), 1.0);
    const int last = movie.frameCount() - 1;
    const QPoint at = strip->panelRect().center();
    const QPoint start = frameThumbnailCenter(*strip, last);
    const int pitch = frameThumbnailCenter(*strip, 0).x() - start.x();
    QVERIFY(start.x() >= 0 && pitch > 0);
    QSignalSpy changes(&movie, &QVMovie::frameChanged);
    QVERIFY(sendThumbnailWheel(fixture, at, { }, { 0, 120 * (2 * movie.frameCount() + 1) }));
    QCOMPARE(strip->browseIndex(), qreal(last));
    QVERIFY(sendThumbnailWheel(fixture, at, { }, { 0, -120 }));
    QCOMPARE(strip->browseIndex(), 0.0);

    // Cross zero by one pixel, then keep the same direction through momentum.
    QVERIFY(sendThumbnailWheel(fixture, at, { }, { }, Qt::ScrollBegin));
    int distance = 0;
    for (int dx : { 1, pitch / 2 - 1, 1, pitch / 2 - 1 }) {
        distance += dx;
        const auto phase = distance <= pitch / 2 ? Qt::ScrollUpdate : Qt::ScrollMomentum;
        QVERIFY(sendThumbnailWheel(fixture, at, { dx, 0 }, { }, phase));
        QCOMPARE(strip->browseIndex(), movie.frameCount() - qreal(distance) / pitch);
        QCOMPARE(frameThumbnailCenter(*strip, last), start + QPoint(distance, 0));
        QSet<int> seen;
        for (const auto &cell : strip->cells()) {
            if (cell.index < 0)
                continue;
            QVERIFY(!seen.contains(cell.index));
            seen.insert(cell.index);
        }
    }
    QVERIFY(sendThumbnailWheel(fixture, at, { }, { }, Qt::ScrollEnd));
    QVERIFY(sendThumbnailWheel(fixture, at, { -pitch, 0 }, { }, Qt::ScrollBegin));
    QVERIFY(sendThumbnailWheel(fixture, at, { }, { }, Qt::ScrollEnd));
    QCOMPARE(frameThumbnailCenter(*strip, last), start);
    QCOMPARE(strip->browseIndex(), 0.0);
    QVERIFY(changes.isEmpty());
    QCOMPARE(movie.currentFrameNumber(), 0);

    strip->focusStrip();
    QTest::keyClick(viewport, Qt::Key_Left);
    QVERIFY(changes.isEmpty());
    QTest::keyClick(viewport, Qt::Key_Return);
    QTRY_COMPARE(movie.currentFrameNumber(), last);
    changes.clear();
    QTest::keyClick(viewport, Qt::Key_Right);
    QVERIFY(changes.isEmpty());
    QTest::keyClick(viewport, Qt::Key_Space);
    QTRY_COMPARE(movie.currentFrameNumber(), 0);
    QVERIFY(strip->dismissFocus());
    QCOMPARE(movie.state(), QVMovie::Paused);
}

void WindowBehaviorTests::testFrameThumbnailsPlayback_data()
{
    QTest::addColumn<QString>("scenario");
    for (const auto *scenario : { "running", "paused", "ended", "choose", "replace" })
        QTest::newRow(scenario) << QString::fromLatin1(scenario);
}

void WindowBehaviorTests::testFrameThumbnailsPlayback()
{
    QFETCH(QString, scenario);
    ScopedOptionValues options({ { "framethumbnailhoverenabled", true },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    QTemporaryDir dir;
    const auto path = createBase64Image(dir, "movie", "gif",
                                        scenario == "ended" ? finiteMenuGif : loopedMenuGif);
    const auto replacement = createTestImage(dir, "replacement", Qt::magenta);
    QVERIFY(!path.isEmpty() && !replacement.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.resize(760, 520);
    window.show();
    window.raise();
    window.activateWindow();
    window.openFile(path);
    auto *view = window.graphicsView;
    auto *viewport = view->viewport();
    const auto &movie = view->getLoadedMovie();
    QTRY_VERIFY(window.getIsMovieLoaded() && movie.currentFrameNumber() >= 0);
    window.raise();
    window.activateWindow();
    nativeActivateTestWindow(window.windowHandle());
    QTRY_VERIFY(window.isActiveWindow());
    if (scenario == "ended") {
        QTRY_COMPARE(movie.state(), QVMovie::NotRunning);
    } else if (scenario == "paused") {
        view->seekFrame(2);
        QTRY_COMPARE(movie.currentFrameNumber(), 2);
    } else {
        QCOMPARE(movie.state(), QVMovie::Running);
    }

    auto *strip = window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(strip);
    QTRY_VERIFY(strip->available());
    QTest::qWait(150);
    if (scenario == "replace") {
        // Keep the strip open while testing source replacement, even if Cocoa
        // delivers a pointer exit independently of the synthetic hover.
        strip->focusStrip();
        QTRY_COMPARE(strip->opacity(), 1.0);
    } else {
        QTRY_VERIFY([&] {
            if (strip->opacity() == 1.0)
                return true;
            moveToFrameThumbnailBand(window, *view);
            return false;
        }());
    }
    QCOMPARE(movie.state(), scenario == "ended" ? QVMovie::NotRunning : QVMovie::Paused);
    const int shownFrame = movie.currentFrameNumber();
    const auto isMarkedCurrent = [&](int index) {
        const auto name = QVThumbnailStrip::tr("Current frame, %1 of %2")
                                  .arg(index + 1)
                                  .arg(movie.frameCount());
        for (auto *button : strip->findChildren<QPushButton *>())
            if (button->isVisible() && button->accessibleName() == name)
                return true;
        return false;
    };
    QVERIFY(isMarkedCurrent(shownFrame));
    QVERIFY(frameThumbnailCenter(*strip, shownFrame).x() >= 0);
    QVERIFY(qAbs(frameThumbnailCenter(*strip, shownFrame).x() - strip->panelRect().center().x())
            <= 1);
    QVERIFY(strip->panelRect().center().y() < viewport->height() / 2);
    QSignalSpy frameChanges(&movie, &QVMovie::frameChanged);
    const auto center = strip->panelRect().center();
    const qreal pitch = strip->cells().at(1).rect.x() - strip->cells().first().rect.x();
    strip->trackpadScroll(center, { (movie.frameCount() + 1) * pitch, 0 }, Qt::ScrollBegin);
    QCOMPARE(strip->browseIndex(),
             qreal((shownFrame + movie.frameCount() - 1) % movie.frameCount()));
    strip->trackpadScroll(center, { }, Qt::ScrollEnd);
    strip->trackpadScroll(center, { -pitch, 0 }, Qt::ScrollBegin);
    strip->trackpadScroll(center, { }, Qt::ScrollEnd);
    QCOMPARE(strip->browseIndex(), qreal(shownFrame));
    QTest::qWait(780);
    QCOMPARE(movie.currentFrameNumber(), shownFrame);
    QVERIFY(frameChanges.isEmpty());

    int finalFrame = shownFrame;
    if (scenario == "choose") {
        finalFrame = shownFrame == 0 ? 1 : shownFrame - 1;
        const auto pos = frameThumbnailCenter(*strip, finalFrame);
        QVERIFY(pos.x() >= 0);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, pos);
        QTRY_COMPARE(movie.currentFrameNumber(), finalFrame);
        QVERIFY(isMarkedCurrent(finalFrame));
        QVERIFY(frameThumbnailCenter(*strip, finalFrame).x() >= 0);
    } else if (scenario == "running") {
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier,
                          frameThumbnailCenter(*strip, shownFrame));
        QCOMPARE(movie.state(), QVMovie::Paused);
    } else if (scenario == "replace") {
        window.openFile(replacement);
        QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), replacement);
        QVERIFY(!window.getIsMovieLoaded());
    }
    sendMouseMove(viewport, viewport->rect().center());
    if (scenario == "running" && !QVCocoaFunctions::reduceThumbnailMotion()) {
        QTRY_VERIFY(strip->opacity() > 0 && strip->opacity() < 1);
        QCOMPARE(movie.state(), QVMovie::Paused);
        sendMouseMove(viewport, strip->panelRect().center());
        QTRY_COMPARE(strip->opacity(), 1.0);
        QCOMPARE(movie.currentFrameNumber(), shownFrame);
        QCOMPARE(movie.state(), QVMovie::Paused);
        sendMouseMove(viewport, viewport->rect().center());
    }
    QTRY_COMPARE(strip->opacity(), 0.0);
    if (scenario == "running") {
        QCOMPARE(movie.state(), QVMovie::Running);
        QTRY_VERIFY(movie.currentFrameNumber() != shownFrame);
    } else if (scenario == "choose" || scenario == "paused") {
        QCOMPARE(movie.state(), QVMovie::Paused);
        QCOMPARE(movie.currentFrameNumber(), finalFrame);
    } else {
        QCOMPARE(movie.state(), QVMovie::NotRunning);
    }
}

void WindowBehaviorTests::testFrameThumbnailsFormats_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QByteArray>("encoded");
    QTest::addColumn<int>("count");
    QTest::addColumn<bool>("native");
    QTest::newRow("gif") << QString("animation.gif") << loopedMenuGif << 6 << false;
    QTest::newRow("apng") << QString("animation.png")
                          << QByteArray(
                                     "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+"
                                     "AAAACGFjVEwAAAACAAAAAPONk3AAAAAaZmNUTAAAAAAAAAAEAAAABAAAAAAAA"
                                     "AAAAAcACgAA2DL2QQAAABJJREFUeJxj+M/A8B8ZM5AuAAA8QB/"
                                     "h4IF3tAAAABpmY1RMAAAAAQAAAAQAAAAEAAAAAAAAAAAABwAKAABDQRyVAAAA"
                                     "FWZkQVQAAAACeJxjYGD4/x8VkywAABxgH+FbSn1JAAAAAElFTkSuQmCC")
                          << 2 << false;
    QTest::newRow("webp")
            << QString("animation.webp")
            << QByteArray("UklGRoQAAABXRUJQVlA4WAoAAAACAAAABwAABQAAQU5JTQYAAAAAAAAAAwBBTk1GKAAAAAAA"
                          "AAAAAAcAAAUAAB4AAAJWUDhMDwAAAC8HQAEABxD9j/4HIqL/"
                          "AQBBTk1GKAAAAAAAAAAAAAcAAAUAAFoAAABWUDhMDwAAAC8HQAEABxDR//4HIqL/AQA=")
            << 2 << false;
    QTest::newRow("heics") << QString("PQ.heics") << QByteArray() << 3 << true;
    QTest::newRow("avifs") << QString("PQ-rotated.avifs") << QByteArray() << 3 << true;
}

void WindowBehaviorTests::testFrameThumbnailsFormats()
{
    QFETCH(QString, name);
    QFETCH(QByteArray, encoded);
    QFETCH(int, count);
    QFETCH(bool, native);
    std::optional<ScopedHDRTestDisplay> display;
    if (native)
        display.emplace();
    ScopedOptionValues options({ { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    QTemporaryDir dir;
    const QFileInfo source(name);
    const auto path = encoded.isEmpty()
            ? QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/heif-display/" + name
            : createBase64Image(dir, source.completeBaseName(), source.suffix(), encoded);
    QVERIFY(!path.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.resize(720, 510);
    window.show();
    window.raise();
    window.activateWindow();
    window.openFile(path);
    auto *view = window.graphicsView;
    const auto &movie = view->getLoadedMovie();
    QTRY_VERIFY(window.getIsMovieLoaded() && movie.currentFrameNumber() >= 0);
    QCOMPARE(movie.frameCount(), count);
    view->seekFrame(0);
    QTRY_COMPARE(movie.currentFrameNumber(), 0);
    window.raise();
    window.activateWindow();
    nativeActivateTestWindow(window.windowHandle());
    QTRY_VERIFY(window.isActiveWindow());
    auto *strip = window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(strip);
    QTRY_VERIFY(strip->available());
    QTest::qWait(150);
    QTRY_VERIFY([&] {
        if (strip->opacity() == 1.0)
            return true;
        moveToFrameThumbnailBand(window, *view);
        return false;
    }());
    QTRY_VERIFY(strip->previewCount() >= 2);
    if (native) {
        QTRY_VERIFY(view->nativePresentation().usesNativeHDRNavigationOverlay());
        QTRY_VERIFY(
                view->nativePresentation().nativeMetalRendererDiagnostics().nativeThumbnailVisible);
    }

    QList<QColor> colors;
    for (const auto &cell : strip->cells()) {
        if (cell.index >= 0) {
            verifyThumbnailCaption(cell);
            QCOMPARE(cell.tileOrdinal, QStringLiteral("%1/%2").arg(cell.index + 1).arg(count));
        }
        if (cell.preview.isNull())
            continue;
        colors.append(cell.preview.pixelColor(cell.preview.rect().center()));
    }
    QVERIFY(std::any_of(colors.begin(), colors.end(),
                        [&](QColor color) { return color != colors.first(); }));

    auto *viewport = view->viewport();
    QWheelEvent wheel(strip->panelRect().center(),
                      viewport->mapToGlobal(strip->panelRect().center()), QPoint(), QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(viewport, &wheel);
    QTRY_COMPARE(strip->browseIndex(), qreal(count - 1));
    const auto last = frameThumbnailCenter(*strip, count - 1);
    QVERIFY(last.x() >= 0);
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, last);
    QTRY_COMPARE(movie.currentFrameNumber(), count - 1);
    QCOMPARE(movie.state(), QVMovie::Paused);
}

void WindowBehaviorTests::testThumbnailShortcuts()
{
    ScopedOptionValues options(
            { { "thumbnailhoverenabled", false }, { "framethumbnailhoverenabled", false } });
    ThumbnailWindow fixture;
    auto *frames = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(frames);
    QTRY_VERIFY(fixture.strip->available());
    fixture.window.openFile(createBase64Image(fixture.dir, "animation", "gif", loopedMenuGif));
    QTRY_VERIFY(frames->available() && fixture.strip->available());
    ScopedShortcutValues bindings({ { "focusthumbnails", QStringList{ "F6" } },
                                    { "focusframethumbnails", QStringList{ "F7" } } });
    QTRY_VERIFY(fixture.window.isActiveWindow());
    QTest::keyClick(fixture.view->viewport(), Qt::Key_F6);
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    QTest::keyClick(fixture.view->viewport(), Qt::Key_F7);
    QTRY_COMPARE(frames->opacity(), 1.0);
    QCOMPARE(fixture.strip->opacity(), 0.0);
}

void WindowBehaviorTests::testThumbnailToolTipLifetime()
{
    ThumbnailWindow fixture;
    QTRY_VERIFY(fixture.strip->available());
    fixture.window.openFile(createBase64Image(fixture.dir, "animation", "gif", loopedMenuGif));
    auto *frames = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(frames);
    QTRY_VERIFY(frames->available() && fixture.strip->available());
    auto *viewport = fixture.view->viewport();
    const auto showTip = [&](QVThumbnailStrip *strip) {
        const QPoint point = strip->panelRect().center();
        QVERIFY(strip->hitTest(point));
        QHelpEvent help(QEvent::ToolTip, point, viewport->mapToGlobal(point));
        QCoreApplication::sendEvent(viewport, &help);
        QVERIFY(QToolTip::isVisible());
        QVERIFY(!QToolTip::text().isEmpty());
    };
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    showTip(fixture.strip);
    frames->focusStrip();
    QCOMPARE(fixture.strip->opacity(), 0.0);
    QVERIFY(!QToolTip::isVisible());
    QTRY_COMPARE(frames->opacity(), 1.0);
    // A visible tip from another control can be reused by Qt.
    QToolTip::showText(viewport->mapToGlobal(QPoint(20, 20)), "Previous", viewport);
    showTip(frames);
    QVERIFY(QToolTip::text() != "Previous");
    QVERIFY(frames->dismissFocus());
    QVERIFY(!QToolTip::isVisible());

    fixture.hover();
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    showTip(fixture.strip);
    sendMouseMove(viewport, viewport->rect().center());
    QVERIFY(!QToolTip::isVisible());
    QTRY_COMPARE(fixture.strip->opacity(), 0.0);

    frames->focusStrip();
    QTRY_COMPARE(frames->opacity(), 1.0);
    showTip(frames);
    QToolTip::showText(viewport->mapToGlobal(QPoint(20, 20)), "Unrelated", viewport);
    frames->suppress(true);
    QVERIFY(QToolTip::isVisible());
    QCOMPARE(QToolTip::text(), QStringLiteral("Unrelated"));
    QToolTip::hideText();
}

void WindowBehaviorTests::testFrameThumbnailMenus()
{
    ScopedOptionValues options(
            { { "thumbnailhoverenabled", true }, { "framethumbnailhoverenabled", true } });
    ThumbnailWindow fixture;
    auto &actions = qvApp->getActionManager();
    const auto hoverActions = actions.getAllClonesOfAction("framethumbnailhover", &fixture.window);
    QVERIFY(!hoverActions.isEmpty());
    auto *hover = hoverActions.first();
    QVERIFY(hover->isCheckable() && hover->isChecked());
    const auto focus = actions.getAllClonesOfAction("focusframethumbnails", &fixture.window);
    QVERIFY(!focus.isEmpty());
    QVERIFY(!focus.first()->isEnabled());
    const auto path = createBase64Image(fixture.dir, "animation", "gif", loopedMenuGif);
    fixture.window.openFile(path);
    QTRY_VERIFY(focus.first()->isEnabled());
    auto *strip = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(strip);
    hover->trigger();
    QVERIFY(!qvApp->getSettingsManager().getBoolean("framethumbnailhoverenabled"));
    QVERIFY(qvApp->getSettingsManager().getBoolean("thumbnailhoverenabled"));
    moveToFrameThumbnailBand(fixture.window, *fixture.view);
    QTest::qWait(300);
    QCOMPARE(strip->opacity(), 0.0);
    fixture.hover(false);
    QTRY_COMPARE(fixture.strip->opacity(), 1.0);
    focus.first()->trigger();
    QTRY_COMPARE(strip->opacity(), 1.0);
    QCOMPARE(fixture.strip->opacity(), 0.0);
    QTest::keyClick(fixture.view->viewport(), Qt::Key_Escape);
    QCOMPARE(strip->opacity(), 0.0);

    QCOMPARE(hover->text(), ActionManager::tr("Show Frame Thumbnails on Hover"));
    QCOMPARE(focus.first()->text(), ActionManager::tr("Open Frame Thumbnails"));
#ifdef FOVELLE_TRANSLATIONS_DIR
    const char *language[] = { "zh_Hans", "zh_Hant", "ja", "es" };
    for (const auto *code : language) {
        QTranslator catalog;
        QVERIFY(catalog.load(QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(code)));
        const QString show = catalog.translate("ActionManager", "Show Frame Thumbnails on Hover");
        const QString select = catalog.translate("ActionManager", "Open Frame Thumbnails");
        QVERIFY(!show.isEmpty() && !select.isEmpty() && show != select);
        QVERIFY(show != catalog.translate("ActionManager", "Show Thumbnails on Hover"));
        QVERIFY(select != catalog.translate("ActionManager", "Open Thumbnails"));
    }
#endif

    const auto collection =
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/heif-display/PQ-collection.heic";
    fixture.window.openFile(collection);
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), collection);
    const auto &movie = fixture.view->getLoadedMovie();
    QCOMPARE(movie.frameCount(), 3);
    QVERIFY(!movie.isTimed());
    QVERIFY(!focus.first()->isEnabled());
    fixture.window.showFileInfo();
    auto *dialog = fixture.window.findChild<QVInfoDialog *>();
    QVERIFY(dialog && dialog->isVisible());
    auto *slider = dialog->findChild<QSlider *>();
    QVERIFY(slider && slider->isVisible());
    QCOMPARE(slider->accessibleName(), QVInfoDialog::tr("Image"));
}

void WindowBehaviorTests::testThumbnailStripHandoff_data()
{
    QTest::addColumn<QByteArray>("input");
    for (const auto *name : { "keyboard", "press", "wheel", "native-pan", "missing-end",
                              "native-missing-end", "rapid-hover" })
        QTest::newRow(name) << QByteArray(name);
}

void WindowBehaviorTests::testThumbnailStripHandoff()
{
    QFETCH(QByteArray, input);
    const bool missingEnd = input.endsWith("missing-end");
    const bool nativePan = input.startsWith("native-");
    ScopedOptionValues options({ { "thumbnailhoverenabled", true },
                                 { "framethumbnailhoverenabled", true },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(5);
    fixture.window.resize(760, 260);
    const auto gif = createBase64Image(fixture.dir, "00", "gif", loopedMenuGif);
    QVERIFY(!gif.isEmpty());
    fixture.window.openFile(gif);
    auto *view = fixture.view;
    auto *viewport = view->viewport();
    auto *files = fixture.strip;
    auto *frames = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(frames);
    const auto &movie = view->getLoadedMovie();
    QTRY_VERIFY(frames->available() && files->available());
    view->seekFrame(2);
    QTRY_COMPARE(movie.currentFrameNumber(), 2);
    fixture.hover();
    QTRY_COMPARE(files->opacity(), 1.0);
    const QRect filePanel = files->panelRect();
    const QPoint fileItem = filePanel.center();
    const QPoint bottom(viewport->width() / 2, viewport->height() - 3);
    QVERIFY(files->hitTest(fileItem));

    if (input == "rapid-hover") {
        view->setPaused(false);
        QCOMPARE(movie.state(), QVMovie::Running);
        for (int i = 0; i < 5; ++i) {
            moveToFrameThumbnailBand(fixture.window, *view);
            QTest::qWait(15);
            QVERIFY(files->opacity() == 0 || frames->opacity() == 0);
            sendMouseMove(viewport, bottom);
            QTest::qWait(15);
            QVERIFY(files->opacity() == 0 || frames->opacity() == 0);
        }
        QTRY_COMPARE(files->opacity(), 1.0);
        QCOMPARE(frames->opacity(), 0.0);
        moveToFrameThumbnailBand(fixture.window, *view);
        QTRY_COMPARE(frames->opacity(), 1.0);
        QCOMPARE(files->opacity(), 0.0);
        QCOMPARE(movie.state(), QVMovie::Paused);
        sendMouseMove(viewport, bottom);
        QTRY_COMPARE(files->opacity(), 1.0);
        QCOMPARE(frames->opacity(), 0.0);
        QCOMPARE(movie.state(), QVMovie::Running);
        QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), gif);
        return;
    }

    const auto focusFrame = windowMenuAction(fixture.window, "focusframethumbnails");
    const auto focusFile = windowMenuAction(fixture.window, "focusthumbnails");
    QVERIFY(focusFrame && focusFrame->isEnabled() && focusFile && focusFile->isEnabled());
    if (input == "keyboard") {
        focusFile->trigger();
        QTest::qWait(30);
    } else if (input == "press") {
        QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, fileItem);
    } else if (nativePan) {
        QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, fileItem));
        QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, fileItem, 0, QPointF(-76, 0)));
    } else {
        QVERIFY(sendThumbnailWheel(fixture, fileItem, { }, { }, Qt::ScrollBegin));
        QVERIFY(sendThumbnailWheel(fixture, fileItem, QPoint(-76, 0), { }, Qt::ScrollUpdate));
    }

    if (input == "press") {
        sendMouseMove(viewport, QPoint(viewport->width() / 2, 42), Qt::LeftButton);
    } else {
        moveToFrameThumbnailBand(fixture.window, *view);
    }
    QTest::qWait(260);
    QCOMPARE(frames->opacity(), 0.0);

    if (missingEnd) {
        QTRY_COMPARE(frames->opacity(), 1.0);
    } else {
        focusFrame->trigger();
        QTRY_COMPARE(frames->opacity(), 1.0);
    }
    QCOMPARE(files->opacity(), 0.0);
    const QRect overlap = filePanel.intersected(frames->panelRect());
    QVERIFY(!overlap.isEmpty());
    const QPoint sharedPoint = overlap.center();
    QVERIFY(frames->hitTest(sharedPoint));
    QVERIFY(!files->hitTest(sharedPoint));
    const QPoint frameItem = frameThumbnailCenter(*frames, 2);
    QVERIFY(frames->hitTest(frameItem));

    if (missingEnd) {
        const auto position = frames->browseIndex();
        if (nativePan) {
            QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, frameItem, 0, QPointF(-76, 0)));
            QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, frameItem));
        } else {
            QVERIFY(sendThumbnailWheel(fixture, frameItem, QPoint(-76, 0), { }, Qt::ScrollUpdate));
            QVERIFY(sendThumbnailWheel(fixture, frameItem, { }, { }, Qt::ScrollEnd));
            QVERIFY(sendThumbnailWheel(fixture, frameItem, QPoint(-76, 0), { },
                                       Qt::ScrollMomentum));
        }
        QCOMPARE(frames->browseIndex(), position);
    } else if (input == "press") {
        QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, frameItem);
    } else if (input == "wheel") {
        const auto position = frames->browseIndex();
        QVERIFY(sendThumbnailWheel(fixture, frameItem, QPoint(-76, 0), { }, Qt::ScrollUpdate));
        QVERIFY(sendThumbnailWheel(fixture, frameItem, { }, { }, Qt::ScrollEnd));
        QVERIFY(sendThumbnailWheel(fixture, frameItem, QPoint(-76, 0), { }, Qt::ScrollMomentum));
        QCOMPARE(frames->browseIndex(), position);
        QVERIFY(sendThumbnailWheel(fixture, frameItem, { }, { }, Qt::ScrollBegin));
        QVERIFY(sendThumbnailWheel(fixture, frameItem, QPoint(-76, 0), { }, Qt::ScrollUpdate));
        QVERIFY(frames->browseIndex() > position);
        QVERIFY(sendThumbnailWheel(fixture, frameItem, { }, { }, Qt::ScrollEnd));
    } else if (nativePan) {
        const auto position = frames->browseIndex();
        QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, frameItem, 0, QPointF(-76, 0)));
        QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, frameItem));
        QCOMPARE(frames->browseIndex(), position);
        QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, frameItem));
        QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, frameItem, 0, QPointF(-76, 0)));
        QVERIFY(frames->browseIndex() > position);
        QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, frameItem));
    }
    QCOMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), gif);
    QCOMPARE(movie.currentFrameNumber(), 2);

    if (!missingEnd) {
        sendMouseMove(viewport, bottom);
        QTest::qWait(260);
        QCOMPARE(frames->opacity(), 1.0);
        QCOMPARE(files->opacity(), 0.0);
    }
    focusFile->trigger();
    QTRY_COMPARE(files->opacity(), 1.0);
    QCOMPARE(frames->opacity(), 0.0);
    QVERIFY(!frames->hitTest(frameItem));
    QCOMPARE(movie.state(), QVMovie::Paused);
}

void WindowBehaviorTests::testThumbnailFocusGeometry_data()
{
    QTest::addColumn<bool>("frames");
    QTest::addColumn<bool>("native");
    QTest::newRow("files-qt") << false << false;
    QTest::newRow("files-native") << false << true;
    QTest::newRow("frames-qt") << true << false;
    QTest::newRow("frames-native") << true << true;
}

void WindowBehaviorTests::testThumbnailFocusGeometry()
{
    QFETCH(bool, frames);
    QFETCH(bool, native);
    ScopedHDRTestDisplay display;
    ScopedOptionValues options({ { "theme", int(Qv::Theme::Dark) },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(2);
    auto *view = fixture.view;
    auto *strip = fixture.strip;
    int index = 0;
    if (frames) {
        const auto path = native ? QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/heif-display/PQ.heics")
                                 : createBase64Image(fixture.dir, "movie", "gif", loopedMenuGif);
        fixture.window.openFile(path);
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), path);
        view->setPaused(true);
        QTRY_VERIFY(view->getLoadedMovie().currentFrameNumber() >= 0);
        index = view->getLoadedMovie().currentFrameNumber();
        strip = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
        QVERIFY(strip);
    } else if (!native) {
        QFile svg(fixture.dir.filePath("00.svg"));
        QVERIFY(svg.open(QIODevice::WriteOnly));
        QVERIFY(svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'/>") > 0);
        svg.close();
        fixture.window.openFile(svg.fileName());
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                     svg.fileName());
    }
    QTRY_COMPARE(view->nativePresentation().usesNativeHDRNavigationOverlay(), native);
    QTRY_VERIFY(strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 3000));
    if (frames)
        moveToFrameThumbnailBand(fixture.window, *view);
    else
        fixture.hover();
    QTRY_COMPARE(strip->opacity(), 1.0);

    const auto selected = [&] {
        for (const auto &cell : strip->cells())
            if (cell.index == index)
                return cell;
        return QVThumbnailStrip::Cell();
    };
    QVERIFY(!selected().rect.isEmpty());
    const QRectF preview = selected().rect;
    const auto borderAtEnds = [&] {
        const QPixmap capture = native ? fixture.window.screen()->grabWindow(fixture.window.winId())
                                       : strip->grab();
        const auto image = capture.toImage();
        const qreal scale = capture.devicePixelRatio();
        const QPoint origin = native ? view->viewport()->mapTo(&fixture.window, QPoint())
                                     : -strip->panelRect().topLeft();
        const QRectF bounds = preview.translated(origin);
        const auto hasBrightLine = [&](qreal y) {
            for (int row = qRound((y - 2) * scale); row <= qRound((y + 2) * scale); ++row) {
                int bright = 0;
                for (int x = qRound((bounds.left() + 7) * scale);
                     x < qRound((bounds.left() + 22) * scale); ++x) {
                    if (!image.rect().contains(x, row))
                        return false;
                    const auto color = image.pixelColor(x, row);
                    bright += color.red() > 170 && color.green() > 170 && color.blue() > 170;
                }
                if (bright > 10 * scale)
                    return true;
            }
            return false;
        };
        return hasBrightLine(bounds.top() + 1) && hasBrightLine(bounds.bottom() - 1)
                && !hasBrightLine(bounds.bottom() + 12);
    };
    QTRY_VERIFY(borderAtEnds());
    strip->focusStrip();
    QTRY_VERIFY((selected().tileStyle & 2) != 0);
    const auto focused = selected();
    const qreal dpr = focused.tile.devicePixelRatio();
    const QPoint focusEdge(qRound(dpr), qRound(focused.rect.height() / 2 * dpr));
    QVERIFY(focused.tile.pixelColor(focusEdge).alpha() > 150);
    const auto caption = thumbnailCaption(focused);
    QVERIFY(!caption.isNull());
    QCOMPARE(qAlpha(caption.pixel(qRound(dpr), caption.height() / 2)), 0);
}

void WindowBehaviorTests::testThumbnailPreviewReuse_data()
{
    QTest::addColumn<bool>("frames");
    QTest::newRow("folder") << false;
    QTest::newRow("frames") << true;
}

void WindowBehaviorTests::testThumbnailPreviewReuse()
{
    QFETCH(bool, frames);
    ScopedOptionValues options({ { "thumbnailhoverenabled", false },
                                 { "framethumbnailhoverenabled", false },
                                 { "loopfoldersenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(7);
    fixture.window.resize(760, 485);
    auto *strip = fixture.strip;
    if (frames) {
        const QString path = createBase64Image(fixture.dir, "movie", "gif", loopedMenuGif);
        fixture.window.openFile(path);
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), path);
        fixture.view->seekFrame(0);
        QTRY_COMPARE(fixture.view->getLoadedMovie().currentFrameNumber(), 0);
        strip = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
        QVERIFY(strip);
    }
    QTRY_VERIFY(strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 3000));
    const auto key = [&] {
        for (const auto &cell : strip->cells())
            if (cell.index == 1 && !cell.preview.isNull())
                return cell.preview.cacheKey();
        return qint64(0);
    };
    strip->focusStrip();
    QTRY_VERIFY(key() != 0);
    const qint64 initial = key();
    QVERIFY(strip->dismissFocus());
    strip->focusStrip();
    QTRY_VERIFY(key() != 0);
    QCOMPARE(key(), initial);
    QTRY_COMPARE(strip->opacity(), 1.0);
    auto *viewport = fixture.view->viewport();
    const auto scroll = [&](int delta) {
        const QPoint pos = strip->panelRect().center();
        QWheelEvent event(pos, viewport->mapToGlobal(pos), { delta, 0 }, { }, Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(viewport, &event);
    };
    const auto &cells = strip->cells();
    const int distance = 4 * qRound(cells.at(1).rect.x() - cells.first().rect.x());
    scroll(-distance);
    QCOMPARE(key(), 0);
    scroll(distance);
    QTRY_VERIFY(key() != 0);
    QCOMPARE(key(), initial);
    if (frames) {
        fixture.window.resize(445, 485);
        QTRY_VERIFY(key() != 0 && key() != initial);
        fixture.window.resize(760, 485);
        QTRY_COMPARE(key(), initial);
        const auto next =
                createBase64Image(fixture.dir, "next-animation", "png", tinyAnimatedPngBase64);
        fixture.window.openFile(next);
        QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), next);
        QTRY_VERIFY(strip->available());
        strip->focusStrip();
        QTRY_VERIFY(key() != 0 && key() != initial);
    }
}

void WindowBehaviorTests::testFrameThumbnailLoading_data()
{
    QTest::addColumn<bool>("warm");
    QTest::newRow("cold") << false;
    QTest::newRow("paused") << true;
}

void WindowBehaviorTests::testFrameThumbnailLoading()
{
    QFETCH(bool, warm);
    ScopedOptionValues options({ { "thumbnailhoverenabled", false },
                                 { "framethumbnailhoverenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(2);
    fixture.window.resize(760, 485);
    const auto path = createBase64Image(fixture.dir, "movie", "gif", loopedMenuGif);
    QVERIFY(!path.isEmpty());
    fixture.window.openFile(path);
    auto *view = fixture.view;
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), path);
    view->seekFrame(0);
    const auto &movie = view->getLoadedMovie();
    QTRY_COMPARE(movie.currentFrameNumber(), 0);
    auto *strip = fixture.window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(strip);
    QTRY_VERIFY(strip->available());
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 3000));
    const auto preview = [strip](int index) {
        for (const auto &cell : strip->cells())
            if (cell.index == index)
                return cell.preview;
        return QImage();
    };

    const int last = movie.frameCount() - 1;
    if (warm) {
        // Ensure a resident tail, then allow the hidden strip's 180 ms debounce.
        QTRY_VERIFY(movie.framePreviewBatch({ last }, nullptr));
        QTest::qWait(350);
        QVERIFY(strip->isHidden());
        QCOMPARE(strip->property("framePreviewReaderCreations").toInt(), 0);
        strip->focusStrip();
        // No event delivery yet. Only a preheated cache entry can be ready here.
        QVERIFY(!preview(last).isNull());
        QCOMPARE(movie.currentFrameNumber(), 0);
        return;
    }

    {
        ThumbnailWorkerGate gate(QvAsync::Lane::ThumbnailDecode, QvAsync::thumbnailDecodeWorkers());
        QTRY_COMPARE(gate.entered->available(), QvAsync::thumbnailDecodeWorkers());
        strip->focusStrip();
        QTRY_COMPARE(strip->opacity(), 1.0);
        const auto current = preview(0);
        QVERIFY(!current.isNull());
        QCOMPARE(current.pixelColor(current.rect().center()),
                 movie.currentImage().pixelColor(0, 0));
        QVERIFY(preview(1).isNull());
        QVERIFY(preview(last).isNull());
    }
    QTRY_VERIFY(!preview(1).isNull());
    const int creations = strip->property("framePreviewReaderCreations").toInt();
    QCOMPARE(creations, 1);

    QTRY_VERIFY(!preview(last).isNull());
    const auto lastKey = preview(last).cacheKey();
    auto *viewport = view->viewport();
    const auto pos = strip->panelRect().center();
    QWheelEvent scroll(pos, viewport->mapToGlobal(pos), QPoint(), QPoint(0, 120), Qt::NoButton,
                       Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(viewport, &scroll);
    QTRY_COMPARE(strip->browseIndex(), qreal(last));
    QCOMPARE(preview(last).cacheKey(), lastKey);
    QTRY_VERIFY(!preview(last - 1).isNull());
    QCOMPARE(strip->property("framePreviewReaderCreations").toInt(), creations);
}

void WindowBehaviorTests::testTitlebarOrdinalSuffix()
{
    ScopedOptionValues options({ { "titlebarmode", int(Qv::TitleBarText::Minimal) },
                                 { "customtitlebartext", "%n - %i/%c" },
                                 { "sortmode", int(Qv::SortMode::Name) },
                                 { "sortdescending", false } });
    ThumbnailWindow fixture(5);
    QTRY_COMPARE(fixture.window.windowTitle(), QStringLiteral("01.png - 1/5"));
    fixture.window.openFile(fixture.dir.filePath("05.png"));
    QTRY_COMPARE(fixture.window.windowTitle(), QStringLiteral("05.png - 5/5"));
    for (const auto mode : { Qv::TitleBarText::Basic, Qv::TitleBarText::Custom,
                             Qv::TitleBarText::Practical, Qv::TitleBarText::Verbose }) {
        ScopedOptionValues format({ { "titlebarmode", int(mode) } });
        QTRY_VERIFY(fixture.window.windowTitle().endsWith(" - 5/5"));
        QCOMPARE(fixture.window.windowTitle().count(" - 5/5"), 1);
    }
    QTemporaryDir single;
    const auto path = createTestImage(single, "single", Qt::cyan);
    QVERIFY(!path.isEmpty());
    fixture.window.openFile(path);
    QTRY_COMPARE(fixture.window.windowTitle(), QStringLiteral("single.png - 1/1"));
}

void WindowBehaviorTests::testPhotoshopResourceProxy()
{
    QTemporaryDir folder;
    const auto makeResource = [](QSize size) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "JPEG"))
            return QByteArray();
        QByteArray bytes;
        QDataStream out(&bytes, QIODevice::WriteOnly);
        // A named, odd-sized block with padding precedes the thumbnail.
        out.writeRawData("8BIM", 4);
        out << quint16(1000) << quint8(2) << quint16(0x4142) << quint8(0) << quint32(1)
            << quint16(0);
        out.writeRawData("8BIM", 4);
        out << quint16(1036) << quint16(0) << quint32(28 + jpeg.size()) << quint32(1)
            << quint32(size.width()) << quint32(size.height()) << quint32(size.width() * 3)
            << quint32(size.width() * size.height() * 3) << quint32(jpeg.size()) << quint16(24)
            << quint16(1);
        bytes += jpeg;
        if (bytes.size() % 2)
            bytes.append(char(0));
        return bytes;
    };
    const auto valid = makeResource({ 160, 120 });
    QVERIFY(!valid.isEmpty());
    const auto proxy = [](const QString &path) {
        return QVCocoaFunctions::readImageProxy(path, 288, 64 * MiB);
    };
    for (bool little : { true, false }) {
        const auto path = folder.filePath(little ? "little.tif" : "big.tiff");
        QVERIFY(writeStripedTiff(path, { 640, 480 }, 8, 3, 1, little, 0, valid));
        const auto preview = proxy(path);
        QCOMPARE(preview.size(), QSize(160, 120));
        QVERIFY(preview.pixelColor(0, 0).red() > 230);
        bool fallback = false, limited = false;
        const auto small = QVCocoaFunctions::readThumbnail(path, 108, QFileInfo(path).size(),
                                                           fallback, limited);
        QCOMPARE(small.size(), QSize(108, 81));
        QVERIFY(small.pixelColor(0, 0).red() > 230);
        QVERIFY(writeStripedTiff(path, { 640, 480 }, 8, 3, 6, little, 0, valid));
        QVERIFY(proxy(path).isNull());
    }
    auto forged = valid;
    qToBigEndian<quint32>(320, forged.data() + 16 + 12 + 4);
    qToBigEndian<quint32>(240, forged.data() + 16 + 12 + 8);
    auto corrupt = valid;
    corrupt[16 + 12 + 28] = char(0);
    for (const auto &bad : { valid.left(40), corrupt, forged, makeResource({ 32, 24 }),
                             makeResource({ 160, 80 }) }) {
        const auto path = folder.filePath("bad.tif");
        QVERIFY(writeStripedTiff(path, { 640, 480 }, 8, 3, 1, true, 0, bad));
        QVERIFY(proxy(path).isNull());
        bool fallback = true, limited = false;
        QVERIFY(!QVCocoaFunctions::readThumbnail(path, 144, QFileInfo(path).size(), fallback,
                                                 limited).isNull());
    }
    QFile psd(folder.filePath("preview.psd"));
    QVERIFY(psd.open(QIODevice::WriteOnly));
    QDataStream out(&psd);
    out.writeRawData("8BPS", 4);
    out << quint16(1) << quint32(0) << quint16(0) << quint16(3) << quint32(480) << quint32(640)
        << quint16(8) << quint16(3) << quint32(0) << quint32(valid.size());
    psd.write(valid);
    out << quint32(0) << quint16(0);
    psd.write(QByteArray(640 * 480 * 3, char(0)));
    psd.close();
    QCOMPARE(proxy(psd.fileName()).size(), QSize(160, 120));
}

void WindowBehaviorTests::testThumbnailProxyFallback()
{
    ScopedOptionValues options({ { "loopfoldersenabled", false },
                                 { "thumbnailhoverenabled", true },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(1);
    fixture.window.resize(1500, 720);
    QImage pixels(720, 480, QImage::Format_RGB32);
    pixels.fill(Qt::red);
    QStringList paths;
    for (int i = 2; i <= 10; ++i) {
        const auto path = fixture.dir.filePath(QStringLiteral("%1.jpg").arg(i, 2, 10, QChar('0')));
        paths.append(path);
        // JPEG extension, PNG content. A failed proxy must still reach
        // the regular decoder, including the two lowest-priority jobs.
        QVERIFY(pixels.save(path, i == 2 || i == 10 ? "PNG" : "JPEG"));
    }
    qvApp->invalidateFolderListings();
    fixture.window.openFile(paths.at(4));
    QTRY_COMPARE(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(), paths.at(4));
    QTRY_VERIFY(fixture.strip->available());
    sendMouseMove(fixture.view->viewport(), fixture.view->viewport()->rect().center());
    QTest::qWait(650);
    QVERIFY(fixture.strip->isHidden());
    const auto changed = paths.at(5);
    const auto old = QVImageLoader::fileVersion(changed);
    pixels.fill(Qt::blue);
    QSaveFile replacement(changed);
    QVERIFY(replacement.open(QIODevice::WriteOnly));
    QVERIFY(pixels.save(&replacement, "JPEG"));
    QVERIFY(replacement.commit());
    const auto version = QVImageLoader::fileVersion(changed);
    QVERIFY(!version.isEmpty() && version != old);
    fixture.strip->focusStrip();
    QTRY_COMPARE(fixture.strip->previewCount(), 9);
    for (const auto &path : std::as_const(paths)) {
        const auto cell = thumbnailCell(fixture, path);
        QCOMPARE(cell.status, QVThumbnailStrip::PreviewStatus::Ready);
        QCOMPARE(cell.version, QVImageLoader::fileVersion(path));
        const auto color = cell.preview.pixelColor(cell.preview.rect().center());
        QVERIFY(path == changed ? color.blue() > 245 && color.red() < 10
                                : color.red() > 245 && color.blue() < 10);
    }
}

void WindowBehaviorTests::testFolderStripLatency()
{
    const auto path = qEnvironmentVariable("FOVELLE_STRIP_SAMPLE");
    if (path.isEmpty())
        QSKIP("Select a middle image with FOVELLE_STRIP_SAMPLE.");
    ScopedOptionValues options({ { "loopfoldersenabled", false },
                                 { "thumbnailhoverenabled", true },
                                 { "framethumbnailhoverenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    ThumbnailWindow fixture(1);
    fixture.window.resize(1500, 780);
    auto *strip = fixture.window.findChild<QVThumbnailStrip *>("thumbnailStrip");
    QVERIFY(strip);
    auto *vp = fixture.view->viewport();
    QVERIFY(QTest::qWaitForWindowActive(&fixture.window, 3000));
    sendMouseMove(vp, vp->rect().center());
    fixture.window.openFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(fixture.window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              path, 120000);
    QTRY_VERIFY_WITH_TIMEOUT(strip->available(), 60000);
    const int initial = fixture.window.getCurrentFileDetails().loadedIndexInFolder;
    const int count = fixture.window.getCurrentFileDetails().folderFileInfoList.size();
    QVERIFY2(initial >= 4 && initial + 5 < count, "Select an image with 4 before and 5 after.");
    QTest::qWait(qEnvironmentVariableIsSet("FOVELLE_STRIP_COLD") ? 0 : 850);
    QVERIFY(strip->isHidden());
    int center = initial;
    const qreal dpr = vp->devicePixelRatioF();
    const auto complete = [&]() {
        if (strip->isHidden() || strip->cells().size() != 9)
            return false;
        for (int i = 0; i < 9; ++i) {
            const auto &c = strip->cells().at(i);
            const QSize target(qCeil(c.rect.width() * dpr), qCeil(c.rect.height() * dpr));
            if (c.index != center - 4 + i || c.path.isEmpty() || c.version.isEmpty()
                || c.status != QVThumbnailStrip::PreviewStatus::Ready || c.preview.isNull()
                || c.requestedPreviewSize != target || c.completedPreviewSize != target
                || c.tile.isNull() || c.tileSource != c.preview.cacheKey())
                return false;
        }
        return true;
    };
    QJsonArray results;
    const QString first = qEnvironmentVariableIsSet("FOVELLE_STRIP_HOVER") ? "hover" : "focus";
    for (const auto &mode : { first, QString("reopen"), QString("scroll") }) {
        if (mode == "reopen") {
            QTRY_COMPARE(strip->opacity(), 1.);
            strip->focusStrip();
            QVERIFY(strip->dismissFocus());
            QVERIFY(strip->isHidden());
        } else if (mode == "scroll") {
            QTRY_COMPARE(strip->opacity(), 1.);
            ++center;
        }
        QEventLoop loop;
        QElapsedTimer clock;
        qint64 requestNs = -1, submitNs = -1, activeNs = -1;
        strip->onStripRequest = [&] {
            if (requestNs < 0)
                requestNs = clock.nsecsElapsed();
        };
        bool native = false;
        QList<QVThumbnailStrip::Cell> snapshot;
        strip->onStripSubmit = [&](bool nativeBackend) {
            const auto ns = clock.nsecsElapsed();
            if (requestNs < 0 || activeNs >= 0 || !complete())
                return;
            if (submitNs < 0) {
                submitNs = ns;
                native = nativeBackend;
                snapshot = strip->cells();
            }
            if (strip->opacity() > 0.001) {
                activeNs = ns;
                loop.quit();
            }
        };
        const auto reset = qScopeGuard([&] {
            strip->onStripRequest = { };
            strip->onStripSubmit = { };
        });
        clock.start();
        if (mode == "hover") {
            sendMouseMove(vp, QPoint(vp->width() / 2, vp->height() - 3));
        } else if (mode == "scroll") {
            const int pitch = qRound(strip->cells().first().rect.width()) + 8;
            QVERIFY(sendThumbnailWheel(fixture, strip->panelRect().center(), QPoint(-pitch, 0),
                                       { }));
        } else {
            strip->focusStrip();
        }
        // This loop only waits. The timestamps are taken inside the submission callback.
        if (activeNs < 0) {
            QTimer::singleShot(10000, &loop, &QEventLoop::quit);
            loop.exec();
        }
        if (activeNs < 0) {
            for (const auto &c : strip->cells())
                qWarning() << "Incomplete row" << c.index << QFileInfo(c.path).fileName()
                           << int(c.status) << c.preview.size() << c.completedPreviewSize
                           << c.requestedPreviewSize << (c.tileSource == c.preview.cacheKey());
        }
        QVERIFY2(activeNs >= 0, qPrintable(mode));
        QCOMPARE(snapshot.size(), 9);
        QJsonArray cells;
        for (const auto &c : std::as_const(snapshot)) {
            QCOMPARE(QVImageLoader::fileVersion(c.path), c.version);
            const auto &im = c.preview;
            QVERIFY(im.colorSpace() == QColorSpace(QColorSpace::SRgb));
            QCOMPARE(im.format(), QImage::Format_ARGB32_Premultiplied);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            for (int y = 0; y < im.height(); ++y)
                hash.addData(QByteArray::fromRawData(
                        reinterpret_cast<const char *>(im.constScanLine(y)), im.width() * 4));
            cells.append(QJsonObject{ { "path", c.path },
                                      { "version", QString::fromLatin1(c.version) },
                                      { "index", c.index },
                                      { "width", im.width() },
                                      { "height", im.height() },
                                      { "targetW", c.requestedPreviewSize.width() },
                                      { "targetH", c.requestedPreviewSize.height() },
                                      { "pixels", QString::fromLatin1(hash.result().toHex()) } });
        }
        QJsonObject report{ { "mode", mode },
                            { "dpr", dpr },
                            { "native", native },
                            { "cells", cells },
                            { "request_ms", requestNs / 1e6 },
                            { "load_ms", (submitNs - requestNs) / 1e6 },
                            { "submit_ms", submitNs / 1e6 },
                            { "active_ms", activeNs / 1e6 } };
        results.append(report);
    }
    QFile output(qEnvironmentVariable("FOVELLE_STRIP_RESULT"));
    QVERIFY(output.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    const auto bytes = QJsonDocument(results).toJson(QJsonDocument::Compact);
    QCOMPARE(output.write(bytes), qint64(bytes.size()));
    QVERIFY(output.flush());
}
