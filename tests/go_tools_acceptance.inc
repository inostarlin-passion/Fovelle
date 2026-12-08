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
    QSignalSpy boundaries(view, &QVGraphicsView::navigationBoundaryReached);
    QVERIFY(slideshow->isEnabled());
    slideshow->trigger();
    QCOMPARE(slideshow->text(), MainWindow::tr("Stop S&lideshow"));
    window.getContextMenuForTesting();
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("slideshow", &window))
        QCOMPARE(action->text(), MainWindow::tr("Stop S&lideshow"));
    previousAction->trigger();
    QCOMPARE(boundaries.size(), 1);
    QVERIFY(!window.slideshowTimer->isActive());

    slideshow->trigger();
    lastAction->trigger();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
    QVERIFY(!lastAction->isEnabled());
    QVERIFY(firstAction->isEnabled());
    nextAction->trigger();
    QCOMPARE(boundaries.size(), 2);
    QVERIFY(!window.slideshowTimer->isActive());

    firstAction->trigger();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), first);
    slideshow->trigger();
    window.slideshowAction();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), middle);
    window.slideshowAction();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
    window.slideshowAction();
    QCOMPARE(boundaries.size(), 2);
    QVERIFY(!window.slideshowTimer->isActive());

    ScopedOptionValues loop({ { "loopfoldersenabled", true } });
    window.openFile(hidden);
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), hidden);
    QCOMPARE(window.getCurrentFileDetails().loadedIndexInFolder, -1);
    QVERIFY(previousAction->isEnabled());
    previousAction->trigger();
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), last);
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
