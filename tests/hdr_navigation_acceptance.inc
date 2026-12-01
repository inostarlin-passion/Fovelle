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
    for (const auto &source : { jpeg, dng, jpeg }) {
        window.openFile(source);
        // This waits for decoding and committing the file. The native rendering
        // waits below keep their existing limits.
        QTRY_COMPARE_WITH_TIMEOUT(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), source,
                                  8000);
        QVERIFY(view->getCurrentFileDetails().isNativeHDRLoaded);
        ++expectedPendingFrames;
        QTRY_COMPARE_WITH_TIMEOUT(pending.size(), expectedPendingFrames, 1500);
        if (pending.size() > 1)
            QVERIFY2(pending.last().holdingPreviousFrame && pending.last().layerOpacity >= 0.999F,
                     "The old native photo disappeared before the next native frame");
        QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented, 3500);
        QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().nativeMetalRendererDiagnostics().layerOpacity >= 0.999F, 1300);
        QVERIFY(!view->nativePresentation().nativeMetalRendererDiagnostics().holdingPreviousFrame);
    }
    QCOMPARE(pending.size(), 3);
    window.close();
}

void WindowBehaviorTests::testHDRBrightnessOnDisplay_data()
{
    QTest::addColumn<QString>("path");
    QTest::newRow("portable-jpeg") << hdrNavigationFixture("gain-map.jpg");
    const auto extra = qEnvironmentVariable("FOVELLE_HDR_BRIGHTNESS_FILES").split(u'\n', Qt::SkipEmptyParts);
    for (const auto &path : extra)
        QTest::newRow(qPrintable(QFileInfo(path).fileName())) << path;
}

void WindowBehaviorTests::testHDRBrightnessOnDisplay()
{
    QFETCH(QString, path);
    QVERIFY2(QFileInfo(path).isFile(), qPrintable(path));
    ScopedHDRTestDisplay display;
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
    QTRY_VERIFY_WITH_TIMEOUT(state().presentedBrightnessProgress >= 0.999F, 4700);
    const auto final = state();
    qInfo() << "HDR_BRIGHTNESS" << QFileInfo(path).fileName() << final.contentHeadroom
            << final.presentedIntermediateBrightnessFrames << final.maximumPresentedBrightnessStep;
    if (!QVCocoaFunctions::reduceThumbnailMotion()) {
        QVERIFY(final.presentedIntermediateBrightnessFrames >= 5);
        QVERIFY(final.maximumPresentedBrightnessStep < 0.24);
    }
    QVERIFY(final.targetHeadroom > 1.001F);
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
