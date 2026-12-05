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
    fixture.openLargeImage();
    const auto send = [](QWidget *receiver, const QPointingDevice *device, QPoint angle,
                         QPoint pixels = { }, Qt::ScrollPhase phase = Qt::NoScrollPhase) {
        const QPoint pos = receiver->rect().center();
        QWheelEvent event(pos, receiver->mapToGlobal(pos), pixels, angle, Qt::NoButton,
                          Qt::NoModifier, phase, false, Qt::MouseEventNotSynthesized, device);
        QCoreApplication::sendEvent(receiver, &event);
    };
    const auto receivers = { fixture.view->viewport(), static_cast<QWidget *>(fixture.horizontal),
                             static_cast<QWidget *>(fixture.vertical) };
    for (auto *receiver : receivers) {
        fixture.view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
        send(receiver, QPointingDevice::primaryPointingDevice(), QPoint(0, 120));
        QCOMPARE(fixture.view->getZoomLevel(), 1.25);
    }

    ScopedOptionValues noHorizontal({ { "viewporthorizontalscrollaction",
                                        static_cast<int>(Qv::ViewportScrollAction::None) } });
    fixture.view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QPointingDevice trackpad("viewport test trackpad", 73, QInputDevice::DeviceType::TouchPad,
                             QPointingDevice::PointerType::Finger, QInputDevice::Capability::Scroll,
                             5, 0);
    QPoint before = fixture.position();
    send(fixture.view->viewport(), &trackpad, QPoint(20, 40), QPoint(20, 40), Qt::ScrollUpdate);
    QCOMPARE(fixture.position() - before, QPoint(0, -40));

    ScopedOptionValues noVertical({ { "viewportverticalscrollaction",
                                      static_cast<int>(Qv::ViewportScrollAction::None) } });
    for (auto *receiver : receivers) {
        before = fixture.position();
        send(receiver, &trackpad, QPoint(20, 40), QPoint(20, 40), Qt::ScrollUpdate);
        QCOMPARE(fixture.position(), before);
        QCOMPARE(fixture.view->getZoomLevel(), 1.0);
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
