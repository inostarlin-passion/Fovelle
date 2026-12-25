#include "qvthumbnailstrip.h"

namespace {
QAction *windowMenuAction(MainWindow &window, const QString &key)
{
    const auto clones = qvApp->getActionManager().getAllClonesOfAction(key, &window);
    const auto actions = window.actions();
    for (auto *clone : clones)
        if (actions.contains(clone))
            return clone;
    return nullptr;
}

// Six distinct frames. The long delay leaves room to measure a running frame's deadline.
const QByteArray loopedMenuGif =
        "R0lGODlhBAAEAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQARgAAACwAAAAABAAEAAA"
        "ICQABCBxIsCCAgAAh+QQBRgABACwAAAAABAAEAIEAgAAAAAAAAAAAAAAICQABCBxIsCCAgAAh+QQBRgABAC"
        "wAAAAABAAEAIEAAP8AAAAAAAAAAAAICQABCBxIsCCAgAAh+QQBRgABACwAAAAABAAEAIH//wAAAAAAAAAAA"
        "AAICQABCBxIsCCAgAAh+QQBRgABACwAAAAABAAEAIH/AP8AAAAAAAAAAAAICQABCBxIsCCAgAAh+QQBRgAB"
        "ACwAAAAABAAEAIEAAAAAAAAAAAAAAAAICQABCBxIsCCAgAA7";
const QByteArray finiteMenuGif =
        "R0lGODlhBAAEAIEAAP8AAAAAAAAAAAAAACH5BAAKAAAALAAAAAAEAAQAAAgJAAEIHEiwIICAACH5BAEKAAE"
        "ALAAAAAAEAAQAgQCAAAAAAAAAAAAAAAgJAAEIHEiwIICAACH5BAEKAAEALAAAAAAEAAQAgQAA/wAAAAAAAA"
        "AAAAgJAAEIHEiwIICAACH5BAEKAAEALAAAAAAEAAQAgf//AAAAAAAAAAAAAAgJAAEIHEiwIICAACH5BAEKA"
        "AEALAAAAAAEAAQAgf8A/wAAAAAAAAAAAAgJAAEIHEiwIICAACH5BAEKAAEALAAAAAAEAAQAgQAAAAAAAAAA"
        "AAAAAAgJAAEIHEiwIICAADs=";
} // namespace

void WindowBehaviorTests::testGoMenuNavigationAvailability()
{
    ScopedOptionValues options({ { "loopfoldersenabled", false }, { "skiphidden", true },
                                 { "slideshowtimer", 3600.0 },
                                 { "slideshowdirection", int(Qv::SlideshowDirection::Forward) } });
    QTemporaryDir dir;
    const auto first = createTestImage(dir, "a", Qt::red);
    const auto middle = createTestImage(dir, "b", Qt::green);
    const auto last = createTestImage(dir, "c", Qt::blue);
    const auto hidden = createTestImage(dir, ".hidden", Qt::yellow);
    QVERIFY(!first.isEmpty() && !middle.isEmpty() && !last.isEmpty() && !hidden.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(middle);
    QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, 1);
    QVERIFY(window.getIsPixmapLoaded());

    auto *firstAction = windowMenuAction(window, "firstfile");
    auto *previousAction = windowMenuAction(window, "previousfile");
    auto *nextAction = windowMenuAction(window, "nextfile");
    auto *lastAction = windowMenuAction(window, "lastfile");
    auto *randomAction = windowMenuAction(window, "randomfile");
    auto *slideshow = windowMenuAction(window, "slideshow");
    const QList<QAction *> navigation{ firstAction, previousAction, nextAction, lastAction,
                                       randomAction };
    QVERIFY(slideshow);
    for (auto *action : navigation)
        QVERIFY(action && action->isEnabled());

    window.openFile(first);
    for (auto *action : navigation)
        QVERIFY(!action->isEnabled());
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), first);
    QVERIFY(!firstAction->isEnabled());
    QVERIFY(lastAction->isEnabled());

    auto *view = window.graphicsView;
    QSignalSpy boundaries(window.navigationBoundaryHintAnimation,
                          &QPropertyAnimation::stateChanged);
    QVERIFY(slideshow->isEnabled());
    slideshow->trigger();
    QCOMPARE(slideshow->text(), MainWindow::tr("Stop S&lideshow"));
    window.getContextMenuForTesting();
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("slideshow", &window))
        QCOMPARE(action->text(), MainWindow::tr("Stop S&lideshow"));
    previousAction->trigger();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
    QVERIFY(!lastAction->isEnabled());
    QVERIFY(firstAction->isEnabled());
    nextAction->trigger();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), first);
    QVERIFY(window.slideshowTimer->isActive());
    for (const auto &expected : { middle, last, first }) {
        window.slideshowAction();
        QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), expected);
    }
    {
        ScopedOptionValues reverse(
                { { "slideshowdirection", int(Qv::SlideshowDirection::Backward) } });
        window.slideshowAction();
        QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
    }
    window.cancelSlideshow();
    nextAction->trigger();
    previousAction->trigger();
    QTRY_VERIFY(!view->thumbnailImageCore().thumbnailNavigationBusy());
    QTest::qWait(100);
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
    QCOMPARE(boundaries.size(), 0);

    window.openFile(hidden);
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), hidden);
    QCOMPARE(window.getCurrentFileDetails().loadedIndexInFolder, -1);
    QVERIFY(previousAction->isEnabled());
    previousAction->trigger();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
}

void WindowBehaviorTests::testDeleteDoesNotWrap()
{
    for (bool forward : { false, true }) {
        ScopedOptionValues options(
                { { "afterdelete",
                    int(forward ? Qv::AfterDelete::MoveForward : Qv::AfterDelete::MoveBack) } });
        QTemporaryDir dir;
        const auto first = createTestImage(dir, "a", Qt::red);
        const auto last = createTestImage(dir, "b", Qt::green);
        QVERIFY(!first.isEmpty() && !last.isEmpty());
        MainWindow window;
        ReviewWindowScope scope(window);
        window.show();
        window.openFile(forward ? last : first);
        QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, forward ? 1 : 0);
        QSignalSpy hint(window.navigationBoundaryHintAnimation, &QPropertyAnimation::stateChanged);
        QSignalSpy requests(&window.graphicsView->thumbnailImageCore(),
                            &QVImageCore::imageRequestStarted);
        window.deleteFile(true);
        QVERIFY(!QFileInfo::exists(forward ? last : first));
        QVERIFY(QFileInfo::exists(forward ? first : last));
        QVERIFY(!window.getIsPixmapLoaded());
        QCOMPARE(requests.count(), 0);
        QCOMPARE(hint.count(), 0);
    }
}

void WindowBehaviorTests::testSlideshowNeedsTarget()
{
    ScopedOptionValues options({ { "slideshowdirection", int(Qv::SlideshowDirection::Random) } });
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    QImage image(12, 8, QImage::Format_RGB32);
    image.fill(Qt::green);
    QMimeData mime;
    mime.setImageData(image);
    QVERIFY(window.graphicsView->loadMimeData(&mime));
    auto *slideshow = windowMenuAction(window, "slideshow");
    QVERIFY(slideshow && !slideshow->isEnabled());
    window.toggleSlideshow();
    QVERIFY(!window.slideshowTimer->isActive());

    QTemporaryDir dir;
    const auto only = createTestImage(dir, "only", Qt::red);
    QVERIFY(!only.isEmpty());
    window.openFile(only);
    QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, 0);
    QVERIFY(!slideshow->isEnabled());
    window.toggleSlideshow();
    QVERIFY(!window.slideshowTimer->isActive());
}

void WindowBehaviorTests::testAnimationMenuStepping()
{
    QTemporaryDir dir;
    const auto path = createBase64Image(dir, "steps", "gif", loopedMenuGif);
    QVERIFY(!path.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(path);
    const auto &movie = window.graphicsView->getLoadedMovie();
    QTRY_VERIFY(window.getIsMovieLoaded() && movie.currentFrameNumber() >= 0);
    QCOMPARE(movie.frameCount(), 6);
    auto *pause = windowMenuAction(window, "pause");
    auto *next = windowMenuAction(window, "nextframe");
    auto *previous = windowMenuAction(window, "previousframe");
    QVERIFY(pause && next && previous);
    pause->trigger();
    QCOMPARE(movie.state(), QVMovie::Paused);

    window.graphicsView->seekFrame(5);
    QTRY_COMPARE(movie.currentFrameNumber(), 5);
    previous->trigger();
    previous->trigger();
    QTRY_COMPARE(movie.currentFrameNumber(), 3);
    window.graphicsView->seekFrame(5);
    QTRY_COMPARE(movie.currentFrameNumber(), 5);
    next->trigger();
    QTRY_COMPARE(movie.currentFrameNumber(), 0);
    previous->trigger();
    QTRY_COMPARE(movie.currentFrameNumber(), 5);

    // Only four of the six frames fit. Complete each two-frame refill
    // before the next command to exercise eviction and wrap deterministically.
    QVMovie::PlaybackSource source;
    QVMovie bounded;
    QvAsync::run(
            bounded,
            [path] {
                QImageReader reader(path);
                auto result = QVMovie::probePlayback(path, reader);
                const auto image = reader.read();
                QVMovie::preparePlayback(result, path, image, { }, reader.nextImageDelay(), false);
                return result;
            },
            [&](QVMovie::PlaybackSource ready) { source = std::move(ready); });
    QTRY_COMPARE(source.preparedFrames.size(), 1);
    const quint64 limit = 4 * source.preparedFrames.first().image.sizeInBytes();
    bounded.setAsyncPlayback(true);
    bounded.setCacheMode(QVMovie::CacheAll);
    bounded.setCacheByteLimit(limit);
    bounded.setPreparedFileName(path, source, { });
    QVERIFY(bounded.jumpToFrame(0, true));
    QTRY_COMPARE(bounded.property("reverseFills").toInt(), 1);
    QImageReader reference(path);
    QList<QImage> expected;
    for (int i = 0; i < 6; ++i) {
        const auto image = reference.read();
        QVERIFY(!image.isNull());
        expected.append(QPixmap::fromImage(image).toImage());
    }
    for (int i = 0; i < 12; ++i) {
        const auto target = 5 - i % 6;
        QVERIFY(bounded.jumpToPreviousFrame());
        QCOMPARE(bounded.currentFrameNumber(), target);
        QCOMPARE(bounded.currentImage(), expected.at(target));
        if (i % 2 == 0)
            QTRY_COMPARE(bounded.property("reverseFills").toInt(), 2 + i / 2);
        QVERIFY(bounded.cachedBytes() <= limit);
    }
    QVERIFY(bounded.jumpToNextFrame());
    QCOMPARE(bounded.currentFrameNumber(), 1);
    QVERIFY(bounded.jumpToPreviousFrame());
    QCOMPARE(bounded.currentFrameNumber(), 0);
    QCOMPARE(bounded.property("readCompletions").toInt(), 0);
}

void WindowBehaviorTests::testAnimationThumbnailSeekResumeKeepsZoom_data()
{
    QTest::addColumn<bool>("expensive");
    QTest::addColumn<bool>("fit");
    QTest::newRow("expensive-manual") << true << false;
    QTest::newRow("expensive-fit") << true << true;
    QTest::newRow("bilinear-manual") << false << false;
}

void WindowBehaviorTests::testAnimationThumbnailSeekResumeKeepsZoom()
{
    QFETCH(bool, expensive);
    QFETCH(bool, fit);
    ScopedOptionValues options({ { "windowresizemode", int(Qv::WindowResizeMode::Never) },
                                 { "calculatedzoommode", int(Qv::CalculatedZoomMode::ZoomToFit) },
                                 { "smallimageoneone", false },
                                 { "fitzoomlimitenabled", true },
                                 { "fitzoomlimitpercent", 200 },
                                 { "onetoonepixelsizing", true },
                                 { "smoothscalinglimitenabled", false },
                                 { "smoothscalingmode",
                                   int(expensive ? Qv::SmoothScalingMode::Expensive
                                                 : Qv::SmoothScalingMode::Bilinear) } });
    const QString path = QFINDTESTDATA("data/remediation.gif");
    QVERIFY(!path.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.resize(640, 480);
    window.show();
    window.openFile(path);
    auto *view = window.graphicsView;
    const auto &movie = view->getLoadedMovie();
    QTRY_VERIFY(window.getIsMovieLoaded() && movie.currentFrameNumber() >= 0);
    QCOMPARE(movie.state(), QVMovie::Running);
    QCOMPARE(movie.frameCount(), 4);
    view->setSpeed(Qv::MinimumAnimationSpeed);
    const qreal zoom = fit ? 2.0 : 0.5;
    if (!fit)
        view->zoomAbsolute(zoom);
    QCOMPARE(view->getZoomLevel(), zoom);
    const auto mode = view->getCalculatedZoomMode();
    QCOMPARE(mode.has_value(), fit);

    const auto items = view->scene()->items();
    QCOMPARE(items.size(), 1);
    auto *item = dynamic_cast<QVGraphicsImageItem *>(items.front());
    QVERIFY(item);
    const QSize sourceSize = movie.currentImage().size();
    const QSizeF expectedSize = QSizeF(sourceSize) * zoom;
    const auto displayedSize = [&] {
        return view->viewportTransform().mapRect(item->sceneBoundingRect()).size()
                * view->devicePixelRatioF();
    };
    const auto sizeMatchesZoom = [&](const QSizeF &size) {
        return qAbs(size.width() - expectedSize.width()) <= 1
                && qAbs(size.height() - expectedSize.height()) <= 1;
    };
    QCOMPARE(item->pixmap().size(), sourceSize);
    QVERIFY(sizeMatchesZoom(displayedSize()));

    window.showFileInfo();
    auto *dialog = window.findChild<QVInfoDialog *>();
    QVERIFY(dialog && dialog->isVisible());
    auto *slider = dialog->findChild<QSlider *>();
    auto *zoomLabel = dialog->findChild<QLabel *>("zoomLevelLabel");
    QVERIFY(zoomLabel);
    QVERIFY(!slider || !slider->isVisible());
    auto *frameCount = dialog->findChild<QLabel *>("framesLabel");
    QVERIFY(frameCount);
    QTRY_COMPARE(frameCount->text(), QStringLiteral("4"));
    QTRY_VERIFY(!zoomLabel->text().isEmpty());
    const QString zoomText = zoomLabel->text();
    dialog->close();
    nativeActivateTestWindow(window.windowHandle());
    QVERIFY(QTest::qWaitForWindowActive(&window, 1000));

    const auto clones =
            qvApp->getActionManager().getAllClonesOfAction("focusframethumbnails", &window);
    QVERIFY(!clones.isEmpty() && clones.first()->isEnabled());
    clones.first()->trigger();
    auto *strip = window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(strip);
    QTRY_COMPARE(strip->opacity(), 1.0);
    const int start = movie.currentFrameNumber();
    const int target = start == 0 ? 1 : start - 1;
    auto *viewport = view->viewport();
    QTest::keyClick(viewport, start == 0 ? Qt::Key_Right : Qt::Key_Left);
    QCOMPARE(movie.currentFrameNumber(), start);
    QTest::keyClick(viewport, Qt::Key_Return);
    QCOMPARE(movie.state(), QVMovie::Paused);
    QTRY_COMPARE(movie.currentFrameNumber(), target);
    QTest::keyClick(viewport, Qt::Key_Escape);
    QTRY_COMPARE(strip->opacity(), 0.0);
    QCOMPARE(movie.state(), QVMovie::Paused);
    window.showFileInfo();
    QTRY_VERIFY(dialog->isVisible());
    QCOMPARE(item->pixmap().size(), expensive ? expectedSize.toSize() : sourceSize);
    QVERIFY(sizeMatchesZoom(displayedSize()));
    QCOMPARE(view->getZoomLevel(), zoom);
    QCOMPARE(view->getCalculatedZoomMode(), mode);
    QCOMPARE(zoomLabel->text(), zoomText);

    struct DisplayedFrame
    {
        int frame;
        QSizeF size;
    };
    QList<DisplayedFrame> resumedFrames;
    const auto connection = connect(&movie, &QVMovie::frameChanged, this, [&](int frame) {
        resumedFrames.append({ frame, displayedSize() });
    });
    const auto disconnectFrame = qScopeGuard([&] { disconnect(connection); });
    auto *resume = windowMenuAction(window, "pause");
    QVERIFY(resume && resume->isEnabled());
    resume->trigger();
    QCOMPARE(movie.state(), QVMovie::Running);
    QTRY_VERIFY_WITH_TIMEOUT(resumedFrames.size() >= 2, 3000);
    QCOMPARE(view->getZoomLevel(), zoom);
    QCOMPARE(view->getCalculatedZoomMode(), mode);
    QCOMPARE(zoomLabel->text(), zoomText);
    for (int i = 0; i < 2; ++i) {
        const auto &frame = resumedFrames.at(i);
        QCOMPARE(frame.frame, (target + i + 1) % movie.frameCount());
        QVERIFY2(sizeMatchesZoom(frame.size),
                 qPrintable(QStringLiteral("Resumed frame %1 was %2 × %3 px, expected %4 × %5 px")
                                    .arg(frame.frame)
                                    .arg(frame.size.width())
                                    .arg(frame.size.height())
                                    .arg(expectedSize.width())
                                    .arg(expectedSize.height())));
    }
}

void WindowBehaviorTests::testAnimationSpeedMenu()
{
    QTemporaryDir dir;
    const auto path = createBase64Image(dir, "speeds", "gif", loopedMenuGif);
    QVERIFY(!path.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(path);
    const auto &movie = window.graphicsView->getLoadedMovie();
    QTRY_VERIFY(window.getIsMovieLoaded());
    auto *decrease = windowMenuAction(window, "decreasespeed");
    auto *reset = windowMenuAction(window, "resetspeed");
    auto *increase = windowMenuAction(window, "increasespeed");
    QVERIFY(decrease && reset && increase);
    QTimer *frameTimer = nullptr;
    for (auto *timer : movie.findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly))
        if (timer->isSingleShot())
            frameTimer = timer;
    QVERIFY(frameTimer);
    QTRY_VERIFY(frameTimer->remainingTime() > 300);

    for (int step = 0; step < 3; ++step)
        decrease->trigger();
    QCOMPARE(movie.speed(), Qv::MinimumAnimationSpeed);
    QVERIFY(!decrease->isEnabled());
    const int slow = frameTimer->remainingTime();
    QVERIFY(slow > 1000);
    increase->trigger();
    QCOMPARE(movie.speed(), 50);
    const int faster = frameTimer->remainingTime();
    QVERIFY(faster > 0 && faster * 3 < slow * 2);
    reset->trigger();
    QCOMPARE(movie.speed(), 100);
    const int normal = frameTimer->remainingTime();
    QVERIFY(normal > 0 && normal * 3 < faster * 2);

    for (int step = 0; step < 36; ++step)
        increase->trigger();
    QCOMPARE(movie.speed(), Qv::MaximumAnimationSpeed);
    QVERIFY(!increase->isEnabled());
    QVERIFY(decrease->isEnabled());
}

void WindowBehaviorTests::testAnimationPauseMenuAfterFinish()
{
    QTemporaryDir dir;
    const auto path = createBase64Image(dir, "finite", "gif", finiteMenuGif);
    QVERIFY(!path.isEmpty());
    MainWindow window;
    ReviewWindowScope scope(window);
    window.show();
    window.openFile(path);
    const auto &movie = window.graphicsView->getLoadedMovie();
    QTRY_VERIFY(window.getIsMovieLoaded());
    auto *pause = windowMenuAction(window, "pause");
    QVERIFY(pause && pause->isEnabled());
    QTRY_COMPARE(movie.state(), QVMovie::NotRunning);
    QCOMPARE(pause->text(), MainWindow::tr("Re&play"));
    pause->trigger();
    QCOMPARE(movie.state(), QVMovie::Running);
    QCOMPARE(pause->text(), MainWindow::tr("Pa&use"));
}
