namespace {
QString hdrNavigationFixture(const QString &file)
{
    return QDir(QStringLiteral(FOVELLE_TEST_FIXTURE_DIR)).filePath("portable-hdr/" + file);
}

void showHDRNavigationWindow(MainWindow &window)
{
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setGeometry(120, 110, 680, 480);
    window.show();
    window.raise();
    window.activateWindow();
}
} // namespace

void WindowBehaviorTests::testHDRNavigationContinuity_data()
{
    QTest::addColumn<QString>("jpeg");
    QTest::addColumn<QString>("dng");
    QTest::newRow("portable") << hdrNavigationFixture("gain-map.jpg") << hdrNavigationFixture("bayer.dng");
    const auto jpeg = qEnvironmentVariable("FOVELLE_HDR_NAVIGATION_JPEG");
    const auto dng = qEnvironmentVariable("FOVELLE_HDR_NAVIGATION_DNG");
    if (!jpeg.isEmpty() || !dng.isEmpty())
        QTest::newRow("CRYSTAL") << jpeg << dng;
}

void WindowBehaviorTests::testHDRNavigationContinuity()
{
    QFETCH(QString, jpeg);
    QFETCH(QString, dng);
    QVERIFY(QFileInfo(jpeg).isFile() && QFileInfo(dng).isFile());
    ScopedHDRTestDisplay display;
    ScopedOptionValues settings({ { "windowresizemode", int(Qv::WindowResizeMode::Never) },
                                  { "preloadingmode", 0 } });
    MainWindow window;
    showHDRNavigationWindow(window);
    QVERIFY(QTest::qWaitForWindowActive(&window, 1800));
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QList<QVCocoaFunctions::HDRRendererDiagnostics> pending;
    connect(view, &QVGraphicsView::fileChanged, &window, [&] {
        const auto state = view->nativePresentation().nativeMetalRendererDiagnostics();
        if (state.imageActive && !state.firstFramePresented)
            pending.append(state);
    });
    qsizetype expectedPendingFrames = 0;
    QTemporaryDir directory;
    const auto sdr = createTestImage(directory, "sdr", Qt::green);
    QVERIFY(!sdr.isEmpty());
    for (const auto &source : { sdr, jpeg, dng, jpeg, sdr }) {
        window.openFile(source);
        // This waits for decoding and committing the file. The native rendering
        // waits below keep their existing limits.
        QTRY_COMPARE_WITH_TIMEOUT(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), source,
                                  8000);
        const bool hdr = source != sdr;
        QCOMPARE(view->getCurrentFileDetails().isNativeHDRLoaded, hdr);
        ++expectedPendingFrames;
        QTRY_COMPARE_WITH_TIMEOUT(pending.size(), expectedPendingFrames, 1500);
        if (pending.size() > 1)
            QVERIFY2(pending.last().holdingPreviousFrame && pending.last().layerOpacity >= 0.999F,
                     "The old native photo disappeared before the next native frame");
        QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented, 3500);
        QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().nativeMetalRendererDiagnostics().layerOpacity >= 0.999F, 1300);
        const auto shown = view->nativePresentation().nativeMetalRendererDiagnostics();
        if (hdr)
            QCOMPARE(observedTransition(shown).firstHeadroom, 1.0F);
        QVERIFY(!shown.holdingPreviousFrame);
    }
    QCOMPARE(pending.size(), 5);
    window.close();
}

void WindowBehaviorTests::testHDRBrightnessOnDisplay_data()
{
    QTest::addColumn<QString>("path");
    QTest::addColumn<bool>("sdrScreen");
    QTest::addColumn<bool>("untimed");
    QTest::newRow("portable-jpeg") << hdrNavigationFixture("gain-map.jpg") << false << false;
    QTest::newRow("untimed-drawables") << hdrNavigationFixture("gain-map.jpg") << false << true;
    QTest::newRow("sdr-screen") << hdrNavigationFixture("gain-map.jpg") << true << false;
    const auto extra = qEnvironmentVariable("FOVELLE_HDR_BRIGHTNESS_FILES").split(u'\n', Qt::SkipEmptyParts);
    for (const auto &path : extra)
        QTest::newRow(qPrintable(QFileInfo(path).fileName())) << path << false << false;
}

void WindowBehaviorTests::testHDRBrightnessOnDisplay()
{
    QFETCH(QString, path);
    QFETCH(bool, sdrScreen);
    QFETCH(bool, untimed);
    ScopedEnvironmentValue suppressTime("FOVELLE_TEST_UNTIMED_DRAWABLES");
    if (untimed)
        qputenv("FOVELLE_TEST_UNTIMED_DRAWABLES", "1");
    QVERIFY2(QFileInfo(path).isFile(), qPrintable(path));
    ScopedHDRTestDisplay display;
    if (sdrScreen)
        qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1");
    ScopedOptionValues settings({ { "windowresizemode", int(Qv::WindowResizeMode::Never) },
                                  { "preloadingmode", 0 } });
    MainWindow window;
    showHDRNavigationWindow(window);
    QVERIFY(QTest::qWaitForWindowActive(&window, 1800));
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(view->getCurrentFileDetails().isNativeHDRLoaded, 2800);
    QVERIFY(view->getCurrentFileDetails().hdrMetadata.contentHeadroom > 1.001F);
    const auto state = [view] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    // Run the native event loop during the frame measurement, including the
    // intervals in which a QTRY poll would sleep.
    QEventLoop playback;
    QTimer poll;
    poll.setInterval(4);
    connect(&poll, &QTimer::timeout, &playback, [&] {
        if (state().presentedBrightnessProgress == 1.0F)
            playback.quit();
    });
    QTimer::singleShot(4700, &playback, &QEventLoop::quit);
    poll.start();
    playback.exec();
    const auto final = state();
    QCOMPARE(final.presentedBrightnessProgress, 1.0F);
    const auto samples = observedTransition(final);
    qInfo() << "HDR_BRIGHTNESS" << QFileInfo(path).fileName() << final.contentHeadroom
            << "presented" << final.presentedFrameCount << "untimed" << final.zeroPresentedTimeCount
            << samples.intermediateBrightness << samples.maximumBrightnessStep
            << samples.elapsedMilliseconds;
    QVERIFY(!final.firstVisibleFrameUsesFinalHeadroom);
    QCOMPARE(samples.firstHeadroom, 1.0F);
    if (sdrScreen) {
        QCOMPARE(final.presentedHDRBlend, 0.0F);
        QCOMPARE(samples.intermediateBrightness, quint64(0));
        QCOMPARE(final.presentedHeadroom, 1.0F);
        return;
    }
    if (untimed) {
        QVERIFY(final.zeroPresentedTimeCount >= 5);
        QCOMPARE(final.presentedFrameCount, 0ULL);
        QCOMPARE(final.presentedTransition.intermediateBrightness, 0ULL);
        QCOMPARE(final.presentedTransition.elapsedMilliseconds, 0.0);
        QCOMPARE(final.lastPresentedIntervalMilliseconds, 0.0);
        QCOMPARE(final.lastRequestToPresentationMilliseconds, 0.0);
    }
    QVERIFY(samples.intermediateBrightness >= 5);
    QVERIFY(samples.maximumBrightnessStep < 0.30);
    QVERIFY(samples.elapsedMilliseconds >= 300.0);
    // The clock test bounds the ramp; virtual displays can delay individual frames.
    QVERIFY(final.presentedHeadroom > 1.001F);
    window.close();
}

void WindowBehaviorTests::testHDRBrightnessPresentedClock()
{
    double last = 5.0;
    double elapsed = 0.0;
    QVCocoaFunctions::advanceHDRBrightnessClock(5.0, last, elapsed);
    QVCocoaFunctions::advanceHDRBrightnessClock(4.9, last, elapsed);
    QCOMPARE(elapsed, 0.0);
    QCOMPARE(last, 5.0);
    QVCocoaFunctions::advanceHDRBrightnessClock(5.016, last, elapsed);
    QVERIFY(qAbs(elapsed - 16.0) < 0.001);
    QVCocoaFunctions::advanceHDRBrightnessClock(5.516, last, elapsed);
    QVERIFY(qAbs(elapsed - (16.0 + 1000.0 / 30.0)) < 0.001);
    QCOMPARE(last, 5.516);
    QVCocoaFunctions::advanceHDRBrightnessClock(5.516, last, elapsed);
    QVERIFY(qAbs(elapsed - (16.0 + 1000.0 / 30.0)) < 0.001);
}

void WindowBehaviorTests::testHDRWindowFocusDimsWholeImage()
{
    ScopedHDRTestDisplay display;
    ScopedOptionValues settings({ { "windowresizemode", int(Qv::WindowResizeMode::Never) },
                                  { "preloadingmode", 0 } });
    MainWindow window;
    showHDRNavigationWindow(window);
    QVERIFY(QTest::qWaitForWindowActive(&window, 3000));
    const auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    const auto state = [view] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    const auto sample = qEnvironmentVariable("FOVELLE_HDR_FOCUS_SAMPLE");
    window.openFile(sample.isEmpty() ? hdrNavigationFixture("gain-map.jpg") : sample);
    QTRY_VERIFY_WITH_TIMEOUT(state().firstFramePresented, 8000);
    QTRY_VERIFY_WITH_TIMEOUT(state().presentationActiveRequested, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHDRBlend, 1.0F, 6000);
    const auto focused = state();
    QCOMPARE(observedTransition(focused).firstBlend, 0.0F);
    QCOMPARE(observedTransition(focused).firstHeadroom, 1.0F);
    QVERIFY(focused.presentedHeadroom > 1.0F);

    QWidget other;
    other.setGeometry(825, 130, 200, 160);
    other.show();
    other.raise();
    other.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&other, 3000));
    QTRY_VERIFY_WITH_TIMEOUT(!state().presentationActiveRequested, 1000);
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHDRBlend, 0.0F, 3000);
    const auto inactive = state();
    QCOMPARE(inactive.presentedHeadroom, 1.0F);
    QVERIFY(observedTransition(inactive).intermediateBlend
            > observedTransition(focused).intermediateBlend);
    QCOMPARE(inactive.geometryGeneration, focused.geometryGeneration);
    QCOMPARE(inactive.layerOpacity, 1.0F);
    QVERIFY(view->colorInformation().nativeOutput);

    window.raise();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window, 3000));
    QTRY_VERIFY_WITH_TIMEOUT(state().presentationActiveRequested, 1000);
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHDRBlend, 1.0F, 3000);
    QVERIFY(observedTransition(state()).intermediateBlend
            > observedTransition(inactive).intermediateBlend);
    QCOMPARE(state().geometryGeneration, focused.geometryGeneration);
    QCOMPARE(state().layerOpacity, 1.0F);
}
