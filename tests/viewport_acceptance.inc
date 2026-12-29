#include <QAccessible>

namespace {
struct ViewportFixture
{
    ScopedOptionValues options{
        { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
          { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
          { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
          { "onetoonepixelsizing", false },
          { "thumbnailhoverenabled", false } }
    };
    QTemporaryDir directory;
    const bool quitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    MainWindow window;
    QVGraphicsView *view = window.findChild<QVGraphicsView *>("graphicsView");
    QScrollBar *horizontal = view->horizontalScrollBar();
    QScrollBar *vertical = view->verticalScrollBar();

    ViewportFixture()
    {
        qvApp->setQuitOnLastWindowClosed(false);
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.resize(640, 480);
        window.show();
    }

    ~ViewportFixture()
    {
        window.close();
        qvApp->setQuitOnLastWindowClosed(quitOnLastWindowClosed);
    }

    void open(const QString &path)
    {
        QVERIFY(!path.isEmpty());
        window.openFile(path);
        QTRY_VERIFY_WITH_TIMEOUT(
                window.getIsPixmapLoaded()
                        && view->getCurrentFileDetails().fileInfo.absoluteFilePath() == path,
                5000);
    }

    void openLargeImage()
    {
        open(createTestImage(directory, "a-large", Qt::darkBlue, QSize(1600, 1200)));
        QTRY_VERIFY(horizontal->isVisible() && vertical->isVisible());
    }

    QRect usableViewport() const
    {
        QRect rect = view->viewport()->rect();
        rect.setTop(window.getViewportPosition().obscuredHeight);
        return rect;
    }

    QPoint position() const { return { horizontal->value(), vertical->value() }; }
};
} // namespace

void GraphicsViewTests::testViewportClearsScrollBarsWithImage()
{
    ViewportFixture fixture;
    QVERIFY(QDir(fixture.directory.path()).mkdir("empty"));
    QFile invalid(fixture.directory.filePath("invalid.png"));
    QVERIFY(invalid.open(QIODevice::WriteOnly));
    QVERIFY(invalid.write("invalid PNG") > 0);
    invalid.close();

    for (const auto &path : { fixture.directory.filePath("empty"), invalid.fileName() }) {
        fixture.openLargeImage();
        fixture.window.openFile(path);
        QTRY_VERIFY(!fixture.window.getIsPixmapLoaded());
        QTRY_VERIFY(!fixture.horizontal->isVisible() && !fixture.vertical->isVisible());
        QCOMPARE(fixture.horizontal->minimum(), fixture.horizontal->maximum());
        QCOMPARE(fixture.vertical->minimum(), fixture.vertical->maximum());
    }
}

void GraphicsViewTests::testViewportFitsExtremeAspectRatios_data()
{
    QTest::addColumn<QSize>("size");
    QTest::newRow("wide") << QSize(100000, 1000);
    QTest::newRow("tall") << QSize(1000, 100000);
}

void GraphicsViewTests::testViewportFitsExtremeAspectRatios()
{
    QFETCH(QSize, size);
    ViewportFixture fixture;
    QFile file(fixture.directory.filePath("extreme.svg"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray svg =
            QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' width='%1' height='%2' "
                           "viewBox='0 0 %1 %2'><rect width='%1' height='%2' fill='blue'/></svg>")
                    .arg(size.width())
                    .arg(size.height())
                    .toUtf8();
    QCOMPARE(file.write(svg), svg.size());
    file.close();
    fixture.open(file.fileName());
    fixture.view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QTRY_VERIFY(fixture.view->getZoomLevel() < Qv::MinimumZoomLevel);
    QTRY_VERIFY(!fixture.horizontal->isVisible() && !fixture.vertical->isVisible());
    const QRectF displayed =
            fixture.view->viewportTransform().mapRect(fixture.view->scene()->itemsBoundingRect());
    QVERIFY(QRectF(fixture.usableViewport()).adjusted(-1, -1, 1, 1).contains(displayed));

    const qreal fitted = fixture.view->getZoomLevel();
    fixture.view->zoomOut();
    QCOMPARE(fixture.view->getZoomLevel(), fitted);
    QCOMPARE(fixture.view->getCalculatedZoomMode(), Qv::CalculatedZoomMode::ZoomToFit);

    MainWindow restored(nullptr, fixture.window.getSessionState());
    restored.setAttribute(Qt::WA_DeleteOnClose, false);
    restored.show();
    QTRY_VERIFY_WITH_TIMEOUT(restored.getIsPixmapLoaded(), 5000);
    const auto *restoredView = restored.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(restoredView->getZoomLevel(), fitted));
    QTRY_VERIFY(!restoredView->horizontalScrollBar()->isVisible()
                && !restoredView->verticalScrollBar()->isVisible());
    restored.close();
}

void GraphicsViewTests::testViewportKeyboardScrollingAndFocus()
{
    ViewportFixture fixture;
    fixture.openLargeImage();
    const auto first = fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath();
    const auto second =
            createTestImage(fixture.directory, "b-large", Qt::darkGreen, QSize(1600, 1200));
    fixture.open(second);
    fixture.open(first);
    QTRY_VERIFY(fixture.view->hasNextFile());
    fixture.window.activateWindow();
    fixture.view->setFocus();

    for (auto *bar : { fixture.horizontal, fixture.vertical }) {
        const auto *accessible = QAccessible::queryAccessibleInterface(bar);
        QVERIFY(accessible);
        QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
    }
    QVERIFY(fixture.horizontal->accessibleName() != fixture.vertical->accessibleName());
    bool reachedHorizontal = false;
    bool reachedVertical = false;
    for (int step = 0; step < 8 && !(reachedHorizontal && reachedVertical); ++step) {
        auto *focused = QApplication::focusWidget();
        QVERIFY(focused);
        QTest::keyClick(focused, Qt::Key_Tab);
        reachedHorizontal |= fixture.horizontal->hasFocus();
        reachedVertical |= fixture.vertical->hasFocus();
    }
    QVERIFY(reachedHorizontal && reachedVertical);
    fixture.view->setFocus();

    QTest::keyClick(fixture.view, Qt::Key_Home);
    QCOMPARE(fixture.vertical->value(), fixture.vertical->minimum());
    const int pageHeight = fixture.usableViewport().height();
    QVERIFY(fixture.vertical->maximum() - fixture.vertical->minimum() > pageHeight);
    QCOMPARE(fixture.vertical->pageStep(), pageHeight);
    QTest::keyClick(fixture.view, Qt::Key_PageDown);
    QCOMPARE(fixture.vertical->value(), fixture.vertical->minimum() + pageHeight);
    QTest::keyClick(fixture.view, Qt::Key_PageUp);
    QCOMPARE(fixture.vertical->value(), fixture.vertical->minimum());
    fixture.vertical->triggerAction(QAbstractSlider::SliderPageStepAdd);
    QCOMPARE(fixture.vertical->value(), fixture.vertical->minimum() + pageHeight);
    QTest::keyClick(fixture.view, Qt::Key_End);
    QCOMPARE(fixture.vertical->value(), fixture.vertical->maximum());

    const QTransform orientation = fixture.view->transform();
    fixture.horizontal->setValue(fixture.horizontal->minimum());
    fixture.vertical->setValue(fixture.vertical->minimum());
    const QPoint initial = fixture.position();
    QTest::keyClick(fixture.view, Qt::Key_Right);
    QTest::keyClick(fixture.view, Qt::Key_Down);
    QVERIFY(fixture.position().x() > initial.x() && fixture.position().y() > initial.y());
    QCOMPARE(fixture.view->transform(), orientation);
    QCOMPARE(fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath(), first);

    QTest::keyClick(fixture.view, Qt::Key_Right, Qt::AltModifier);
    QTRY_COMPARE(fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath(), second);
    QTest::keyClick(fixture.view, Qt::Key_Up, Qt::AltModifier);
    QVERIFY(fixture.view->transform().isRotating());
}

void GraphicsViewTests::testViewportWheelActionsApplyOverScrollBars()
{
    ViewportFixture fixture;
    const auto next =
            createTestImage(fixture.directory, "b-large", Qt::darkGreen, QSize(1600, 1200));
    QVERIFY(!next.isEmpty());
    fixture.openLargeImage();
    const auto send = [](QWidget *receiver, const QPointingDevice *device, QPoint angle,
                         QPoint pixels = { }, Qt::ScrollPhase phase = Qt::NoScrollPhase,
                         Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                         Qt::MouseEventSource source = Qt::MouseEventNotSynthesized) {
        const QPoint pos = receiver->rect().center();
        QWheelEvent event(pos, receiver->mapToGlobal(pos), pixels, angle, Qt::NoButton,
                          modifiers, phase, false, source, device);
        QCoreApplication::sendEvent(receiver, &event);
    };
    const auto receivers = { fixture.view->viewport(), static_cast<QWidget *>(fixture.horizontal),
                             static_cast<QWidget *>(fixture.vertical) };
    for (auto *receiver : receivers) {
        fixture.view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
        send(receiver, QPointingDevice::primaryPointingDevice(), QPoint(0, 120));
        QCOMPARE(fixture.view->getZoomLevel(), 1.25);
    }

    // A recent horizontal wheel event must not swallow an independent vertical tick.
    auto *viewport = fixture.view->viewport();
    const auto *mouse = QPointingDevice::primaryPointingDevice();
    fixture.view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY(fixture.view->hasPreviousFile());
    const auto first = fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath();
    send(viewport, mouse, QPoint(120, 0));
    send(viewport, mouse, QPoint(0, 120));
    QCOMPARE(fixture.view->getZoomLevel(), 1.25);
    QTRY_COMPARE(fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath(), next);

    QPointingDevice trackpad("viewport test trackpad", 73, QInputDevice::DeviceType::TouchPad,
                             QPointingDevice::PointerType::Finger, QInputDevice::Capability::Scroll,
                             5, 0);
    // Cocoa may label a high-resolution mouse wheel as TouchPad.
    fixture.view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    send(viewport, &trackpad, QPoint(0, 60), QPoint(0, 30), Qt::NoScrollPhase, Qt::NoModifier,
         Qt::MouseEventSynthesizedBySystem);
    QVERIFY(qFuzzyCompare(fixture.view->getZoomLevel(), std::sqrt(1.25)));
    fixture.view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    send(viewport, &trackpad, QPoint(0, 480), QPoint(0, 240), Qt::NoScrollPhase, Qt::NoModifier,
         Qt::MouseEventSynthesizedBySystem);
    QCOMPARE(fixture.view->getZoomLevel(), 1.25);

    const int none = static_cast<int>(Qv::ViewportScrollAction::None);
    ScopedOptionValues disabledWheel({ { "viewporthorizontalscrollaction", none },
                                        { "viewportverticalscrollaction", none },
                                        { "viewportalthorizontalscrollaction", none },
                                        { "viewportaltverticalscrollaction", none } });
    fixture.view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    for (auto *receiver : receivers) {
        for (auto modifiers : { Qt::NoModifier, Qt::ControlModifier }) {
            fixture.horizontal->setValue((fixture.horizontal->minimum()
                                          + fixture.horizontal->maximum()) / 2);
            fixture.vertical->setValue((fixture.vertical->minimum()
                                        + fixture.vertical->maximum()) / 2);
            const QPoint before = fixture.position();
            send(receiver, mouse, QPoint(0, 120), { }, Qt::NoScrollPhase, modifiers);
            QCOMPARE(fixture.position(), before);
            send(receiver, &trackpad, QPoint(40, 80), QPoint(20, 40), Qt::ScrollUpdate, modifiers);
            QCOMPARE(fixture.position() - before, QPoint(-20, -40));
            QCOMPARE(fixture.view->getZoomLevel(), 1.0);
        }
    }

    const QPoint center = fixture.usableViewport().center();
    QVERIFY(sendNativeGesture(fixture.view, Qt::ZoomNativeGesture, center, 0.25));
    QCOMPARE(fixture.view->getZoomLevel(), 1.25);
    QTRY_VERIFY(fixture.view->hasNextFile());
    QVERIFY(sendNativeGesture(fixture.view, Qt::SwipeNativeGesture, center, 180));
    QTRY_COMPARE(fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath(), first);
}

void GraphicsViewTests::testMouseWheelSettings_data()
{
    QTest::addColumn<QString>("setting");
    QTest::addColumn<QPoint>("angle");
    QTest::addColumn<bool>("modified");
    QTest::addColumn<int>("action");
    for (const auto &axis : { "vertical", "horizontal" }) {
        const bool horizontal = QByteArrayView(axis) == "horizontal";
        for (const bool modified : { false, true }) {
            const QByteArray input = QByteArray(modified ? "alt" : "") + axis + "scrollaction";
            for (const auto &[name, action] :
                 { std::pair{ "none", Qv::ViewportScrollAction::None },
                   std::pair{ "zoom", Qv::ViewportScrollAction::Zoom },
                   std::pair{ "pan", Qv::ViewportScrollAction::Pan },
                   std::pair{ "navigate", Qv::ViewportScrollAction::Navigate } }) {
                QTest::newRow(input + '-' + name)
                        << QString::fromLatin1("viewport" + input)
                        << (horizontal ? QPoint(-120, 0) : QPoint(0, -120)) << modified
                        << static_cast<int>(action);
            }
        }
    }
}

void GraphicsViewTests::testMouseWheelSettings()
{
    QFETCH(QString, setting);
    QFETCH(QPoint, angle);
    QFETCH(bool, modified);
    QFETCH(int, action);
    const auto selected = static_cast<Qv::ViewportScrollAction>(action);
    const int other = static_cast<int>(selected == Qv::ViewportScrollAction::None
                                              ? Qv::ViewportScrollAction::Zoom
                                              : Qv::ViewportScrollAction::None);
    QHash<QString, QVariant> values{
        { "viewporthorizontalscrollaction", other }, { "viewportverticalscrollaction", other },
        { "viewportalthorizontalscrollaction", other }, { "viewportaltverticalscrollaction", other }
    };
    values[setting] = action;
    ScopedOptionValues wheelSettings(values);
    ViewportFixture fixture;
    const auto next = createTestImage(fixture.directory, "b", Qt::darkGreen, QSize(32, 32));
    QVERIFY(!next.isEmpty());
    fixture.openLargeImage();
    QTRY_VERIFY(fixture.view->hasNextFile());
    const auto original = fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath();
    const QPoint center = fixture.usableViewport().center();
    const QPoint before = fixture.position();
    auto *viewport = fixture.view->viewport();
    QWheelEvent wheel(center, viewport->mapToGlobal(center), {}, angle, Qt::NoButton,
                      modified ? Qt::ControlModifier : Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(viewport, &wheel);

    if (selected == Qv::ViewportScrollAction::Navigate) {
        QTRY_COMPARE(fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath(), next);
        return;
    }
    QCOMPARE(fixture.view->getCurrentFileDetails().fileInfo.absoluteFilePath(), original);
    if (selected == Qv::ViewportScrollAction::Zoom) {
        QCOMPARE(fixture.view->getZoomLevel(), 0.8);
    } else {
        QCOMPARE(fixture.view->getZoomLevel(), 1.0);
        const QPoint pan = selected == Qv::ViewportScrollAction::Pan ? -angle / 2 : QPoint();
        QCOMPARE(fixture.position(), before + pan);
    }
}

void GraphicsViewTests::testNativeRasterHonorsSmoothScalingSetting()
{
    ViewportFixture fixture;
    fixture.openLargeImage();
    const auto layer = [&fixture] { return nativeSDRLayerGeometry(fixture.window.windowHandle()); };
    QTRY_VERIFY(layer().active);

    QVOptionsDialog dialog;
    auto *combo = dialog.findChild<QComboBox *>("smoothScalingComboBox");
    QVERIFY(combo);
    for (const auto &[mode, minification, magnification] :
         { std::tuple{ Qv::SmoothScalingMode::Bilinear, "linear", "linear" },
           std::tuple{ Qv::SmoothScalingMode::Expensive, "trilinear", "linear" },
           std::tuple{ Qv::SmoothScalingMode::Disabled, "nearest", "nearest" } }) {
        const int index = combo->findData(static_cast<int>(mode));
        QVERIFY(index >= 0);
        combo->setCurrentIndex(index);
        fixture.view->zoomAbsolute(2.0);
        QTRY_COMPARE(layer().minificationFilter, QString::fromLatin1(minification));
        QCOMPARE(layer().magnificationFilter, QString::fromLatin1(magnification));
        fixture.view->zoomAbsolute(0.125);
        QTRY_COMPARE(layer().minificationFilter,
                     QString::fromLatin1(mode == Qv::SmoothScalingMode::Disabled ? "nearest"
                                                                               : "trilinear"));
        QCOMPARE(layer().magnificationFilter, QString::fromLatin1(magnification));
    }
}

void GraphicsViewTests::testViewportZoomKeepsPanAndClearsOldPointer()
{
    ViewportFixture fixture;
    fixture.openLargeImage();
    const QPoint savedCursor = QCursor::pos();
    const auto restoreCursor = qScopeGuard([savedCursor] { QCursor::setPos(savedCursor); });
    const QPoint outside = fixture.view->viewport()->mapToGlobal(QPoint(-20, -20));
    QCursor::setPos(outside);
    QTRY_VERIFY(!fixture.view->viewport()->rect().contains(
            fixture.view->viewport()->mapFromGlobal(QCursor::pos())));

    const QPoint center = fixture.usableViewport().center();
    const QPoint oldPointer = center + QPoint(110, 65);
    const QPointF centerInScene = fixture.view->mapToScene(center);
    QMouseEvent move(QEvent::MouseMove, oldPointer,
                     fixture.view->viewport()->mapToGlobal(oldPointer), Qt::NoButton, Qt::NoButton,
                     Qt::NoModifier);
    QCoreApplication::sendEvent(fixture.view->viewport(), &move);
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(fixture.view->viewport(), &leave);
    fixture.view->zoomIn();
    QCOMPARE(fixture.view->getZoomLevel(), 1.25);
    QVERIFY((fixture.view->mapFromScene(centerInScene) - center).manhattanLength() <= 2);

    fixture.view->zoomAbsolute(Qv::MaximumZoomLevel, Qv::CalculateViewportCenterPos);
    QCoreApplication::processEvents();
    fixture.horizontal->setValue(fixture.horizontal->maximum() / 5);
    fixture.vertical->setValue(fixture.vertical->maximum() / 5);
    const QPoint before = fixture.position();
    fixture.view->zoomIn();
    QCOMPARE(fixture.view->getZoomLevel(), Qv::MaximumZoomLevel);
    QCOMPARE(fixture.position(), before);
}

void GraphicsViewTests::testViewportResizePreservesOnlyExactEdges()
{
    ViewportFixture fixture;
    fixture.openLargeImage();
    fixture.view->zoomAbsolute(1.2, Qv::CalculateViewportCenterPos);
    QCoreApplication::processEvents();
    fixture.horizontal->setValue(fixture.horizontal->maximum() - 2);
    fixture.vertical->setValue(fixture.vertical->maximum() - 2);
    const QSize initial = fixture.window.size();
    fixture.window.resize(initial - QSize(2, 2));
    QTRY_COMPARE(fixture.window.size(), initial - QSize(2, 2));
    QVERIFY(fixture.horizontal->value() < fixture.horizontal->maximum());
    QVERIFY(fixture.vertical->value() < fixture.vertical->maximum());

    fixture.horizontal->setValue(fixture.horizontal->maximum());
    fixture.vertical->setValue(fixture.vertical->maximum());
    fixture.window.resize(initial - QSize(4, 4));
    QTRY_COMPARE(fixture.window.size(), initial - QSize(4, 4));
    QCOMPARE(fixture.horizontal->value(), fixture.horizontal->maximum());
    QCOMPARE(fixture.vertical->value(), fixture.vertical->maximum());
}

void GraphicsViewTests::testScrollBarViewportSeparation()
{
    class OverlayStyle final : public QProxyStyle
    {
        int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                      QStyleHintReturn *data) const override
        {
            if (hint == SH_ScrollBar_Transient)
                return 1;
            return QProxyStyle::styleHint(hint, option, widget, data);
        }

        int pixelMetric(PixelMetric metric, const QStyleOption *option,
                        const QWidget *widget) const override
        {
            if (metric == PM_ScrollView_ScrollBarOverlap)
                return QProxyStyle::pixelMetric(PM_ScrollBarExtent, option, widget);
            return QProxyStyle::pixelMetric(metric, option, widget);
        }
    };
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false } });
    QTemporaryDir folder;
    const auto original = QApplication::style()->name();
    const auto restore = qScopeGuard([&] { QApplication::setStyle(original); });
    for (bool overlay : { false, true }) {
        if (overlay) {
            QApplication::setStyle(new OverlayStyle);
            QVERIFY(QApplication::style()->pixelMetric(QStyle::PM_ScrollView_ScrollBarOverlap) > 0);
        }
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.resize(640, 480);
        window.show();
        auto *view = window.findChild<QVGraphicsView *>();
        QVERIFY(view);
        for (int axes : { 3, 1, 2, 0 }) {
            const QSize size(axes & 1 ? 1600 : 180, axes & 2 ? 1600 : 180);
            const auto path = createTestImage(folder, QString::number(axes), Qt::red, size);
            window.openFile(path);
            QTRY_COMPARE(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), path);
            view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
            QVERIFY(waitForZoomTerminal(view));
            QTRY_COMPARE(view->horizontalScrollBar()->isVisible(), bool(axes & 1));
            QTRY_COMPARE(view->verticalScrollBar()->isVisible(), bool(axes & 2));
            const auto mapped = [view](QWidget *w) {
                return QRect(w->mapTo(view, QPoint()), w->size());
            };
            const QRect viewport = mapped(view->viewport());
            qInfo() << "Scroll geometry" << overlay << axes << viewport
                    << mapped(view->horizontalScrollBar()) << mapped(view->verticalScrollBar());
            for (auto *bar : { view->horizontalScrollBar(), view->verticalScrollBar() }) {
                if (bar->isVisible())
                    QVERIFY(!viewport.intersects(mapped(bar)));
            }
            if (!axes)
                QCOMPARE(viewport, view->contentsRect());
        }
    }
}

void GraphicsViewTests::testPanConstraintTiming()
{
    for (bool immediate : { false, true }) {
        ScopedOptionValues options({ { "disabledelayedconstraint", immediate } });
        ViewportFixture fixture;
        fixture.openLargeImage();
        auto *view = fixture.view;
        auto *timer = view->findChild<QTimer *>("constrainBoundsTimer");
        QVERIFY(timer);
        const auto center = fixture.usableViewport().center();
        const auto pan = [&] {
            return sendNativeGesture(view, Qt::PanNativeGesture, center, 0, QPointF(-2, -1));
        };
        QVERIFY(pan());
        QVERIFY(timer->isActive());
        if (!immediate)
            QTest::qWait(300);
        QVERIFY(pan());
        if (!immediate) {
            QTest::qWait(270);
            QVERIFY(timer->isActive());
        }
        QTRY_VERIFY_WITH_TIMEOUT(!timer->isActive(), immediate ? 200 : 1000);
        QVERIFY(pan());
        QVERIFY(timer->isActive());
        view->zoomAbsolute(1.25, center);
        QVERIFY(!timer->isActive());
    }
}

void GraphicsViewTests::testLargeSDRSurfaces()
{
    QWidget viewport;
    viewport.resize(640, 320);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    const auto state = [&] { return renderer.diagnostics(); };
    const auto draw = [&](double width, double height) {
        width /= viewport.devicePixelRatioF();
        height /= viewport.devicePixelRatioF();
        const QPolygonF corners{ { 0, 0 }, { width, 0 }, { width, height }, { 0, height } };
        renderer.render(viewport.size(), corners, 1.);
        QCOMPARE(state().submittedImageBounds, corners.boundingRect());
    };
    if (!qEnvironmentVariableIsSet("FOVELLE_DISABLE_SDR_OVERVIEW")
        && !QvImage::underMemoryPressure()) {
        QImage source(8193, 8192, QImage::Format_RGB32);
        source.setColorSpace(QColorSpace::SRgb);
        source.fill(Qt::green);
        QPainter marks(&source);
        marks.fillRect(QRect(4080, 16, 64, 8010), Qt::red);
        marks.end();
        const auto graph = QVCocoaFunctions::createSDRImage(source, false);
        QVERIFY(graph);
        QCOMPARE(QVCocoaFunctions::copySDRImage(graph), source);
        QVERIFY(renderer.setSDRImage(graph));
        renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Bilinear);
        draw(1920, 1920);
        QVERIFY(state().usesSDROverview);
        QCOMPARE(state().sdrOverviewSize, QSize(2048, 2048));
        QCOMPARE(state().sdrActiveTileCount, 0);
        const auto bindings = [&] { return nativeSDRBindings(viewport.windowHandle()); };
        const auto surfaces = bindings().contents;
        QVERIFY(surfaces.size() >= state().sdrTileCount + 3);
        QVERIFY(!surfaces.contains(0));
        QCOMPARE(bindings().visibleFilters.size(), 1);
        draw(2048, 2048);
        QCOMPARE(state().sdrOverviewSize, QSize(2048, 2048));
        draw(2048, 2049);
        QCOMPARE(state().sdrOverviewSize, QSize(4096, 4096));
        draw(2048, 2048); // do not oscillate at the boundary
        QCOMPARE(state().sdrOverviewSize, QSize(4096, 4096));
        draw(2007, 2007);
        QCOMPARE(state().sdrOverviewSize, QSize(2048, 2048));
        draw(2049, 1920);
        QCOMPARE(state().sdrOverviewSize, QSize(4096, 4096));
        draw(4097, 1920);
        QVERIFY(!state().usesSDROverview);
        QCOMPARE(state().sdrActiveTileCount, 1);
        draw(1920, 4097);
        QVERIFY(!state().usesSDROverview);
        draw(1000, 1000);
        QCOMPARE(state().sdrOverviewSize, QSize(1024, 1024));
        QCOMPARE(bindings().contents, surfaces);
        renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Expensive);
        for (const double edge : { 4200., 3900., 4200., 1920. }) {
            const auto size = edge / viewport.devicePixelRatioF();
            const QPolygonF corners{ { 0, 0 }, { size, 0 }, { size, size }, { 0, size } };
            renderer.render(viewport.size(), corners, 1., true);
            QCOMPARE(bindings().contents, surfaces);
            const auto active = state().usesSDROverview ? 1 : state().sdrActiveTileCount;
            QVERIFY(active > 0);
            QCOMPARE(bindings().visibleFilters, QStringList(active, QStringLiteral("linear")));
        }
        const auto writes = state().compositorGeometryUpdateCount;
        QTRY_COMPARE(bindings().visibleFilters, QStringList{ "trilinear" });
        QCOMPARE(state().compositorGeometryUpdateCount, writes);
        QCOMPARE(bindings().contents, surfaces);
        draw(1920, 1920);
        QVERIFY(state().usesSDROverview);
        renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Disabled);
        draw(1920, 1920);
        QVERIFY(!state().usesSDROverview);
        QVERIFY(state().sdrActiveTileCount > 0);
        QCOMPARE(bindings().visibleFilters,
                 QStringList(state().sdrActiveTileCount, QStringLiteral("nearest")));
        QCOMPARE(bindings().contents, surfaces);
    }
    // Exercise the ordinary ImageIO provider as well as both QImage paths.
    if (!QvImage::underMemoryPressure()) {
        QTemporaryDir folder;
        const QString path = folder.filePath("pan.jpg");
        QImage source(6144, 4096, QImage::Format_RGB32);
        source.fill(Qt::blue);
        source.setColorSpace(QColorSpace::SRgb);
        QVERIFY(source.save(path));
        const auto native = QVCocoaFunctions::readImageWithImageIO(path, 512);
        QVERIFY(native.sdrImage);
        const bool enabled = !qEnvironmentVariableIsSet("FOVELLE_DISABLE_SDR_OVERVIEW");
        for (const auto &graph :
             { native.sdrImage, QVCocoaFunctions::createSDRImage(source, false) }) {
            QVERIFY(renderer.setSDRImage(graph));
            renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Bilinear);
            draw(1536, 1024);
            QCOMPARE(state().usesSDROverview, enabled);
            const auto level = state().sdrOverviewSize;
            if (enabled)
                QCOMPARE(level, QSize(1536, 1024));
            const double scale = viewport.devicePixelRatioF();
            for (int i = -32; i <= 32; ++i) {
                const QPointF origin(i * .25, -i * .5);
                const QPointF x(0, 1536 / scale), y(-1024 / scale, 0);
                const QPolygonF rotated{ origin, origin + x, origin + x + y, origin + y };
                renderer.render(viewport.size(), rotated, 1., true);
                QCOMPARE(state().submittedImageBounds, rotated.boundingRect());
                QCOMPARE(state().sdrOverviewSize, level);
            }
            renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Disabled);
            draw(1536, 1024);
            QVERIFY(!state().usesSDROverview);
            QCOMPARE(state().sdrActiveTileCount, state().sdrTileCount);
            draw(source.width(), source.height());
            QVERIFY(!state().usesSDROverview);
        }
        QVERIFY(renderer.setSDRImage(QVCocoaFunctions::createSDRImage(source, true)));
        renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Expensive);
        draw(1200, 800);
        QVERIFY(!state().usesSDROverview);
    }
    if (!QvImage::underMemoryPressure()) {
        // Ordinary ImageIO, independent display surfaces, two internal
        // boundaries, padding and an odd tail. Compare every export pixel.
        QTemporaryDir folder;
        const auto path = folder.filePath("tiles.png");
        QImage source(10241, 2600, QImage::Format_RGB32);
        source.setColorSpace(QColorSpace::DisplayP3);
        for (int y = 0; y < source.height(); ++y) {
            auto row = reinterpret_cast<QRgb *>(source.scanLine(y));
            for (int x = 0; x < source.width(); ++x)
                row[x] = qRgb(x & 255, y & 255, (x ^ y) & 255);
        }
        QVERIFY(source.save(path));
        const auto graph = QVCocoaFunctions::readImageWithImageIO(path, 512).sdrImage;
        QVERIFY(graph);
        QCOMPARE(QVCocoaFunctions::copySDRImage(graph).convertToFormat(source.format()), source);
        QVERIFY(renderer.setSDRImage(graph));
        draw(source.width(), source.height());
        QCOMPARE(state().sdrSurfaceTileCount, 3);
        QCOMPARE(state().sdrActiveTileCount, 1);
        draw(4000, 1000);
        const bool enabled = !qEnvironmentVariableIsSet("FOVELLE_DISABLE_SDR_OVERVIEW");
        QCOMPARE(state().usesSDROverview, enabled);
        if (enabled) {
            QCOMPARE(state().sdrOverviewSize, QSize(4096, 1040));
            draw(2560, 650);
            QCOMPARE(state().sdrOverviewSize, QSize(2560, 650));
        }
    }
    // The middle tile includes all 8160 core pixels and both sampling
    // borders. Check partial rows and columns, row padding and colour.
    for (auto format : { QImage::Format_RGB32, QImage::Format_ARGB32_Premultiplied }) {
        QImage source(format == QImage::Format_RGB32 ? QSize(16381, 513) : QSize(513, 16381),
                      format);
        source.setColorSpace(QColorSpace::DisplayP3);
        for (int y = 0; y < source.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(source.scanLine(y));
            for (int x = 0; x < source.width(); ++x)
                row[x] = qPremultiply(qRgba(x & 255, y & 255, (x + y) & 255,
                                            source.hasAlphaChannel() ? x % 256 : 255));
        }
        const auto graph = QVCocoaFunctions::createSDRImage(source, source.hasAlphaChannel());
        QVERIFY(graph);
        const auto copy = QVCocoaFunctions::copySDRImage(graph);
        QCOMPARE(copy, source);
        QCOMPARE(copy.colorSpace(), source.colorSpace());
        QVERIFY(renderer.setSDRImage(graph));
        renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Bilinear);
        draw(2000, 120);
        QCOMPARE(state().sdrTileCount, 3);
        QCOMPARE(state().sdrSurfaceTileCount, 3);
        draw(source.width(), source.height());
        QCOMPARE(state().sdrActiveTileCount, 1);
        const QSizeF extent = QSizeF(source.size()) / viewport.devicePixelRatioF();
        for (int offset : { 4000, 9000, 12200, 15000, 0 }) {
            const QPointF origin =
                    (source.width() > source.height() ? QPointF(-offset, 0) : QPointF(0, -offset))
                    / viewport.devicePixelRatioF();
            const QRectF rect(origin, extent);
            renderer.render(
                    viewport.size(),
                    { rect.topLeft(), rect.topRight(), rect.bottomRight(), rect.bottomLeft() }, 1.,
                    true);
            QVERIFY(state().sdrVisibleTileCount > 0);
            QVERIFY(state().sdrActiveTileCount >= state().sdrVisibleTileCount);
            QVERIFY(state().sdrActiveTileCount < 3);
        }
        for (auto mode : { Qv::SmoothScalingMode::Disabled, Qv::SmoothScalingMode::Expensive,
                           Qv::SmoothScalingMode::Bilinear }) {
            renderer.setSmoothScalingMode(mode);
            draw(1200, 80);
            draw(source.width(), source.height());
            draw(2 * source.width(), 2 * source.height());
            QCOMPARE(state().sdrSurfaceTileCount, 3);
            QVERIFY(state().usesPersistentSDRTileSurface);
        }
    }
    for (int width : { 8193, 8201, 12256, 12257, 16384, 16385 }) {
        QImage image(width, 31, QImage::Format_RGB32);
        image.fill(Qt::green);
        const auto graph = QVCocoaFunctions::createSDRImage(image, false);
        QVERIFY(renderer.setSDRImage(graph));
        draw(1200, 4);
        if (width == 16385)
            QVERIFY(state().sdrTileCount == 2 || state().sdrTileCount == 3);
        else
            QCOMPARE(state().sdrTileCount, width <= 12256 ? 2 : 3);
        QCOMPARE(state().sdrSurfaceTileCount, state().sdrTileCount);
        QCOMPARE(QVCocoaFunctions::copySDRImage(graph), image);
    }
    // A 16K-capable machine can bind the larger surfaces. The compact
    // fallback must also round-trip every row on other machines.
    for (const QSize size : { QSize(32709, 31), QSize(31, 32709) }) {
        QImage source(size, QImage::Format_RGB32);
        for (int y = 0; y < size.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(source.scanLine(y));
            for (int x = 0; x < size.width(); ++x)
                row[x] = qRgb(x & 255, y & 255, (x ^ y) & 255);
        }
        const auto graph = QVCocoaFunctions::createSDRImage(source, false);
        QVERIFY(renderer.setSDRImage(graph));
        draw(1000, 100);
        QVERIFY(state().sdrTileCount == 3 || state().sdrTileCount == 5);
        QCOMPARE(state().sdrSurfaceTileCount, state().sdrTileCount);
        QCOMPARE(QVCocoaFunctions::copySDRImage(graph), source);
    }
    for (const auto size : { QSize(8192, 32), QSize(8193, 32) }) {
        QImage original(size, size.width() == 8192 ? QImage::Format_RGB32 : QImage::Format_RGBX64);
        original.fill(Qt::cyan);
        const auto graph = QVCocoaFunctions::createSDRImage(original, false);
        QVERIFY(renderer.setSDRImage(graph));
        draw(1000, 4);
        QCOMPARE(state().sdrTileCount, size.width() == 8192 ? 4 : 5);
        QCOMPARE(state().sdrSurfaceTileCount, 0);
        QCOMPARE(QVCocoaFunctions::copySDRImage(graph), original);
    }
}
