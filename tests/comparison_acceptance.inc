#include <QDropEvent>
#include <QSemaphore>
#include <QSplitter>
#include <sys/sysctl.h>
#include "native_color_fixtures.h"
#include "qvcomparison.h"

namespace {
struct CompareFixture
{
    QTemporaryDir directory;
    MainWindow window;
    QString first;
    QString second;

    CompareFixture()
    {
        QDir(directory.path()).mkdir("other");
        first = writeImage("a.bmp", { 2000, 1250 }, Qt::red);
        second = writeImage("other/b.bmp", { 1000, 800 }, Qt::blue);
        window.resize(960, 660);
        window.show();
    }

    QString writeImage(const QString &name, QSize size, QColor color)
    {
        QImage image(size, QImage::Format_RGB32);
        image.fill(color);
        const QString path = directory.filePath(name);
        return image.save(path) ? path : QString();
    }

    QString writeSquareSvg(const QString &name, int edge)
    {
        QFile file(directory.filePath(name));
        const auto svg =
                QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' width='%1' height='%1'>"
                               "<rect width='100%' height='100%' fill='blue'/></svg>")
                        .arg(edge)
                        .toUtf8();
        return file.open(QIODevice::WriteOnly) && file.write(svg) == svg.size() ? file.fileName()
                                                                                : QString();
    }

    QAction *action(const QString &key)
    {
        const auto actions = qvApp->getActionManager().getAllClonesOfAction(key, &window);
        return actions.isEmpty() ? nullptr : actions.first();
    }

    QVGraphicsView *reference() { return window.findChild<QVGraphicsView *>("graphicsView"); }
    QVGraphicsView *candidate() { return window.findChild<QVGraphicsView *>("comparisonView"); }
    QSplitter *splitter() { return window.findChild<QSplitter *>("comparisonSplitter"); }

    bool select(const QString &path)
    {
        auto *view = candidate();
        if (!view)
            return false;
        QMimeData mime;
        mime.setUrls({ QUrl::fromLocalFile(path) });
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        const QPointF dropPoint(10, 10);
#else
        const QPoint dropPoint(10, 10);
#endif
        QDragEnterEvent enter(dropPoint, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &enter);
        QDropEvent drop({ 10, 10 }, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &drop);
        return enter.isAccepted() && drop.isAccepted();
    }

    bool ready(const QString &path)
    {
        auto *view = candidate();
        return view && view->getCurrentFileDetails().isPixmapLoaded
                && view->getCurrentFileDetails().fileInfo.absoluteFilePath() == path;
    }

    QString feedback()
    {
        auto *label = window.findChild<QLabel *>("comparisonStatus");
        return label ? label->text() : QString();
    }
};

class ComparisonReferenceObserver final : public QObject
{
public:
    explicit ComparisonReferenceObserver(QVGraphicsView *view)
        : view(view),
          geometry(view->viewport()->geometry()),
          windowPosition(view->viewport()->mapTo(view->window(), QPoint())),
          transform(view->viewportTransform()),
          zoom(view->getZoomLevel()),
          horizontal(view->horizontalScrollBar()->value()),
          vertical(view->verticalScrollBar()->value()),
          zoomChanges(view, &QVGraphicsView::zoomLevelChanged),
          horizontalChanges(view->horizontalScrollBar(), &QScrollBar::valueChanged),
          verticalChanges(view->verticalScrollBar(), &QScrollBar::valueChanged)
    {
        view->viewport()->installEventFilter(this);
    }

    void verifyUnchanged() const
    {
        QCOMPARE(view->viewport()->geometry(), geometry);
        QCOMPARE(view->viewport()->mapTo(view->window(), QPoint()), windowPosition);
        QCOMPARE(view->getZoomLevel(), zoom);
        QCOMPARE(view->viewportTransform(), transform);
        QCOMPARE(view->horizontalScrollBar()->value(), horizontal);
        QCOMPARE(view->verticalScrollBar()->value(), vertical);
        QCOMPARE(geometryChanges, 0);
        QCOMPARE(zoomChanges.size(), 0);
        QCOMPARE(horizontalChanges.size(), 0);
        QCOMPARE(verticalChanges.size(), 0);
    }

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Move)
            ++geometryChanges;
        return false;
    }

private:
    QVGraphicsView *const view;
    const QRect geometry;
    const QPoint windowPosition;
    const QTransform transform;
    const qreal zoom;
    const int horizontal;
    const int vertical;
    const QSignalSpy zoomChanges;
    const QSignalSpy horizontalChanges;
    const QSignalSpy verticalChanges;
    int geometryChanges = 0;
};

void panComparisonReference(QVGraphicsView *view)
{
    view->zoomAbsolute(1.75, Qv::CalculateViewportCenterPos);
    auto *horizontal = view->horizontalScrollBar();
    auto *vertical = view->verticalScrollBar();
    const QPoint oldPosition(horizontal->value(), vertical->value());
    horizontal->setValue(oldPosition.x() + 73);
    vertical->setValue(oldPosition.y() + 51);
    QVERIFY(horizontal->value() != oldPosition.x());
    QVERIFY(vertical->value() != oldPosition.y());
}

void verifyComparisonButtonGaps(const QList<QPushButton *> &buttons)
{
    for (qsizetype i = 1; i < buttons.size(); ++i) {
        const auto *left = buttons[i - 1];
        const auto *right = buttons[i];
        QVERIFY(left->isVisible() && right->isVisible());
        QCOMPARE(left->geometry().center().y(), right->geometry().center().y());
        QCOMPARE(right->x() - (left->x() + left->width()), 8);
    }
}

#define OPEN_COMPARISON(fixture)                       \
    QVERIFY(!(fixture).first.isEmpty());               \
    (fixture).window.openFile((fixture).first);        \
    QTRY_VERIFY((fixture).window.getIsPixmapLoaded()); \
    QVERIFY((fixture).action("compare"));              \
    (fixture).action("compare")->trigger();            \
    QTRY_VERIFY((fixture).candidate())

#define PREPARE_PAIR(fixture)                    \
    OPEN_COMPARISON(fixture);                    \
    QVERIFY((fixture).select((fixture).second)); \
    QTRY_VERIFY((fixture).ready((fixture).second))
} // namespace

void WindowBehaviorTests::testCompareEntry()
{
    CompareFixture fixture;
    QVERIFY(fixture.action("compare"));
    QVERIFY(!fixture.action("compare")->isEnabled());
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY(fixture.window.getIsPixmapLoaded());
    fixture.reference()->zoomAbsolute(1.5, Qv::CalculateViewportCenterPos);
    fixture.action("compare")->trigger();
    QTRY_VERIFY(fixture.candidate());
    QVERIFY(fixture.action("compare")->isChecked());
    QVERIFY(!fixture.action("compareswap")->isEnabled());
    QVERIFY(!fixture.action("nextfile")->isEnabled());
    QTest::keyClick(fixture.reference(), Qt::Key_Escape);
    QTRY_VERIFY(!fixture.candidate());
    QVERIFY(fixture.window.isVisible());
    QCOMPARE(fixture.reference()->getZoomLevel(), 1.5);
}

void WindowBehaviorTests::testCompareActualSizeClick()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *actual = fixture.window.findChild<QPushButton *>("comparisonActualSizeBoth");
    QVERIFY(actual);
    actual->click();
    QTRY_COMPARE(fixture.reference()->getZoomLevel(), qreal(1));
    QTRY_COMPARE(fixture.candidate()->getZoomLevel(), qreal(1));
    QTest::qWait(120);
    const auto position = [](QVGraphicsView *view) {
        return std::make_tuple(view->viewportTransform(), view->horizontalScrollBar()->value(),
                               view->verticalScrollBar()->value());
    };
    const auto reference = position(fixture.reference());
    const auto candidate = position(fixture.candidate());
    for (auto *view : { fixture.reference(), fixture.candidate() }) {
        auto *viewport = view->viewport();
        const QPoint point(55, 60);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, point);
        const QPoint moved = point + QPoint(2, 1);
        QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, point);
        QMouseEvent jitter(QEvent::MouseMove, moved, viewport->mapToGlobal(moved),
                           Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &jitter);
        QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, moved);
        QCoreApplication::processEvents();
        QVERIFY(position(fixture.reference()) == reference);
        QVERIFY(position(fixture.candidate()) == candidate);
    }
    auto *viewport = fixture.candidate()->viewport();
    const QPoint start(70, 70), destination(114, 98);
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, start);
    QMouseEvent drag(QEvent::MouseMove, destination, viewport->mapToGlobal(destination),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &drag);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, destination);
    QVERIFY(position(fixture.candidate()) != candidate);
}

void WindowBehaviorTests::testCompareActualSizeRepeat_data()
{
    QTest::addColumn<QString>("firstPath");
    QTest::addColumn<QString>("secondPath");
    QTest::newRow("portable") << QString() << QString();
    const auto avif = qEnvironmentVariable("FOVELLE_COMPARE_AVIF");
    const auto jpeg = qEnvironmentVariable("FOVELLE_COMPARE_JPEG");
    if (!avif.isEmpty() || !jpeg.isEmpty())
        QTest::newRow("CRYSTAL") << avif << jpeg;
}

void WindowBehaviorTests::testCompareActualSizeRepeat()
{
    QFETCH(QString, firstPath);
    QFETCH(QString, secondPath);
    CompareFixture fixture;
    const bool supplied = !firstPath.isEmpty() || !secondPath.isEmpty();
    if (supplied) {
        QVERIFY(QFileInfo(firstPath).isFile() && QFileInfo(secondPath).isFile());
        fixture.first = firstPath;
        fixture.second = secondPath;
    }
    const auto read = [](const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    const auto sourceA = read(fixture.first);
    const auto sourceB = read(fixture.second);
    QVERIFY(!sourceA.isEmpty() && !sourceB.isEmpty());
    PREPARE_PAIR(fixture);
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    auto *actual = fixture.window.findChild<QPushButton *>("comparisonActualSizeBoth");
    auto *sync = fixture.window.findChild<QCheckBox *>("comparisonSyncZoom");
    QVERIFY(actual && actual->isEnabled() && sync);
    const auto geometry = [](const QVGraphicsView *view) {
        return std::make_tuple(view->viewportTransform(), view->horizontalScrollBar()->value(),
                               view->verticalScrollBar()->value());
    };
    const auto checkRepeat = [&] {
        QTest::mouseClick(actual, Qt::LeftButton);
        QTRY_COMPARE(a->getZoomLevel(), qreal(1));
        QTRY_COMPARE(b->getZoomLevel(), qreal(1));
        QTest::qWait(100);
        const auto first = geometry(a);
        const auto second = geometry(b);
        QTest::mouseClick(actual, Qt::LeftButton);
        QTest::qWait(100);
        QVERIFY2(geometry(a) == first && geometry(b) == second,
                 "A second 100% Both command moved at least one image");
    };
    checkRepeat();
    sync->setChecked(false);
    a->zoomAbsolute(1.8, QPoint(47, 91));
    b->zoomAbsolute(1.5, QPoint(28, 67));
    checkRepeat();
    b->zoomAbsolute(1.5, QPoint(27, 52));
    QTRY_COMPARE(b->getZoomLevel(), qreal(1.5));
    QTest::qWait(100);
    auto *comparison = qobject_cast<QVComparison *>(fixture.splitter()->parentWidget());
    QVERIFY(comparison);
    comparison->setSyncPan(false);
    const auto beforePan = geometry(a);
    comparison->pan(a, QPointF(37, 29));
    const auto panned = geometry(a);
    QVERIFY(panned != beforePan);
    QTest::mouseClick(actual, Qt::LeftButton);
    QTRY_COMPARE(b->getZoomLevel(), qreal(1));
    QTest::qWait(100);
    QVERIFY(geometry(a) == panned);
    QCOMPARE(read(fixture.first), sourceA);
    QCOMPARE(read(fixture.second), sourceB);
}

void WindowBehaviorTests::testCompareActualSizeLeavesFitMode()
{
    ScopedOptionValues options({ { "smallimageoneone", true },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    CompareFixture fixture;
    fixture.first = fixture.writeImage("small.bmp", { 90, 70 }, Qt::red);
    fixture.second = fixture.writeImage("other/small.bmp", { 80, 110 }, Qt::blue);
    PREPARE_PAIR(fixture);
    auto *fit = fixture.window.findChild<QPushButton *>("comparisonFitBoth");
    auto *actual = fixture.window.findChild<QPushButton *>("comparisonActualSizeBoth");
    QVERIFY(fit && actual);
    QTest::mouseClick(fit, Qt::LeftButton);
    for (auto *view : { fixture.reference(), fixture.candidate() }) {
        QTRY_COMPARE(view->getZoomLevel(), qreal(1));
        QCOMPARE(view->getCalculatedZoomMode(), Qv::CalculatedZoomMode::ZoomToFit);
    }
    // The candidate can be ready before its viewport reclaims the loading row.
    QTRY_COMPARE(fixture.candidate()->viewport()->height(),
                 fixture.reference()->viewport()->height());
    const QTransform first = fixture.reference()->viewportTransform();
    const QTransform second = fixture.candidate()->viewportTransform();
    QTest::mouseClick(actual, Qt::LeftButton);
    QTest::qWait(100);
    QVERIFY(!fixture.reference()->getCalculatedZoomMode().has_value());
    QVERIFY(!fixture.candidate()->getCalculatedZoomMode().has_value());
    QCOMPARE(fixture.reference()->viewportTransform(), first);
    QCOMPARE(fixture.candidate()->viewportTransform(), second);
}

void WindowBehaviorTests::testCompareToolbarAndPaneRoles()
{
    CompareFixture fixture;
    fixture.second = fixture.writeImage("other/portrait.bmp", { 750, 1000 }, Qt::blue);
    PREPARE_PAIR(fixture);
    auto *fit = fixture.window.findChild<QPushButton *>("comparisonFitBoth");
    auto *actual = fixture.window.findChild<QPushButton *>("comparisonActualSizeBoth");
    auto *link = fixture.window.findChild<QCheckBox *>("comparisonSyncZoom");
    auto *remove = fixture.window.findChild<QPushButton *>("comparisonRemove");
    auto *role = fixture.window.findChild<QLabel *>("comparisonReferenceRole");
    QVERIFY(fit && actual && link && remove && role);
    QCOMPARE(role->text(), QString("Reference"));
    QVERIFY(link->toolTip().contains("factor"));
    link->setChecked(false);
    actual->click();
    QTRY_COMPARE(fixture.reference()->getZoomLevel(), qreal(1));
    QTRY_COMPARE(fixture.candidate()->getZoomLevel(), qreal(1));
    fit->click();
    QTRY_VERIFY(fixture.reference()->getZoomLevel() < 1);
    QTRY_VERIFY(fixture.candidate()->getZoomLevel() < 1);
    QVERIFY(fixture.reference()->getZoomLevel() != fixture.candidate()->getZoomLevel());
    QTest::mouseClick(fixture.candidate()->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(25, 40));
    QTRY_VERIFY(fixture.candidate()->accessibleName().contains("Active pane"));
    QVERIFY(!fixture.reference()->accessibleName().contains("Active pane"));
    const auto evidence = qEnvironmentVariable("FOVELLE_UI_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QTest::qWait(150);
        const int number = nativeWindowNumber(fixture.window.windowHandle());
        QVERIFY(number > 0);
        QCOMPARE(QProcess::execute("/usr/sbin/screencapture",
                         { "-x", "-o", "-a", "-l", QString::number(number),
                           QDir(evidence).filePath("comparison.png") }), 0);
    }
    fixture.window.resize(510, 660);
    QTRY_VERIFY(fit->mapTo(&fixture.window, QPoint()).y() > link->mapTo(&fixture.window, QPoint()).y());
    QVERIFY(actual->parentWidget()->rect().contains(actual->geometry()));
    fixture.action("compareswap")->trigger();
    QCOMPARE(role->text(), QString("Reference"));
    QVERIFY(fixture.reference()->accessibleName().contains("Right pane"));
    QVERIFY(fixture.candidate()->accessibleName().contains("Left pane"));
    QVERIFY(remove->accessibleName().contains("from Comparison"));
    remove->click();
    QVERIFY(QFileInfo::exists(fixture.first) && QFileInfo::exists(fixture.second));
}

void WindowBehaviorTests::testCompareLoad()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    QCOMPARE(fixture.reference()->getCurrentFileDetails().fileInfo.absoluteFilePath(),
             fixture.first);
    QVERIFY(fixture.reference()->mapToGlobal(QPoint()).x() + fixture.reference()->width()
            <= fixture.candidate()->mapToGlobal(QPoint()).x());
    QVERIFY(fixture.candidate()->isImageAtFit());
}

void WindowBehaviorTests::testCompareCommandSpacing()
{
    CompareFixture fixture;
    fixture.window.setStyleSheet("QPushButton#comparisonFitBoth { min-width: 220px; }");
    PREPARE_PAIR(fixture);
    auto *fit = fixture.window.findChild<QPushButton *>("comparisonFitBoth");
    auto *sync = fixture.window.findChild<QCheckBox *>("comparisonSyncZoom");
    QVERIFY(fit && sync);

    QList<QPushButton *> buttons =
            fit->parentWidget()->findChildren<QPushButton *>(Qt::FindDirectChildrenOnly);
    QCOMPARE(buttons.size(), 4);
    std::sort(buttons.begin(), buttons.end(),
              [](const auto *left, const auto *right) { return left->x() < right->x(); });
    QCOMPARE(buttons.first(), fit);
    verifyComparisonButtonGaps(buttons);

    fixture.window.resize(fit->parentWidget()->layout()->sizeHint().width() - 32, 660);
    QTRY_VERIFY(fit->mapTo(&fixture.window, QPoint()).y()
                > sync->mapTo(&fixture.window, QPoint()).y());
    verifyComparisonButtonGaps(buttons);
}

void WindowBehaviorTests::testCompareFileSpacing()
{
    CompareFixture fixture;
    fixture.window.setStyleSheet("QPushButton#comparisonFitBoth { min-width: 220px; }");
    PREPARE_PAIR(fixture);
    auto *choose = fixture.window.findChild<QPushButton *>("comparisonChoose");
    auto *remove = fixture.window.findChild<QPushButton *>("comparisonRemove");
    auto *fit = fixture.window.findChild<QPushButton *>("comparisonFitBoth");
    auto *sync = fixture.window.findChild<QCheckBox *>("comparisonSyncZoom");
    QVERIFY(choose && remove && fit && sync);
    QCOMPARE(choose->text(), QStringLiteral("Replace…"));
    QVERIFY(choose->parentWidget() == remove->parentWidget());
    verifyComparisonButtonGaps({ choose, remove });

    fixture.window.resize(fit->parentWidget()->layout()->sizeHint().width() - 32, 660);
    QTRY_VERIFY(fit->mapTo(&fixture.window, QPoint()).y()
                > sync->mapTo(&fixture.window, QPoint()).y());
    verifyComparisonButtonGaps({ choose, remove });
}

void WindowBehaviorTests::testCompareRoleInsets()
{
    CompareFixture fixture;
    OPEN_COMPARISON(fixture);
    auto *reference = fixture.window.findChild<QLabel *>("comparisonReferenceRole");
    auto *candidate = fixture.window.findChild<QLabel *>("comparisonCandidateRole");
    QVERIFY(reference && candidate);
    const QColor stroke(34, 220, 190);
    for (auto *label : { reference, candidate }) {
        auto colors = label->palette();
        colors.setColor(QPalette::Window, Qt::black);
        colors.setColor(QPalette::WindowText, Qt::white);
        label->setPalette(colors);
        label->setAutoFillBackground(true);
    }
    const auto firstInk = [](QLabel *label) -> qreal {
        const auto pixmap = label->grab();
        const auto image = pixmap.toImage();
        for (int x = 0; x < image.width(); ++x)
            for (int y = 0; y < image.height(); ++y)
                if (qGray(image.pixel(x, y)) >= 180)
                    return x / pixmap.devicePixelRatio();
        return -1;
    };
    const auto verifyInsets = [&] {
        auto *handle = fixture.splitter()->handle(1);
        auto colors = handle->palette();
        colors.setColor(QPalette::Mid, stroke);
        colors.setColor(QPalette::Window, Qt::black);
        handle->setPalette(colors);
        const auto pixmap = handle->grab();
        const auto divider = pixmap.toImage();
        QVERIFY(!divider.isNull());
        int strokeEnd = divider.width();
        while (strokeEnd > 0 && divider.pixelColor(strokeEnd - 1, divider.height() / 2) != stroke)
            --strokeEnd;
        QVERIFY(strokeEnd > 0 && strokeEnd < divider.width());
        const qreal lineRight = handle->mapTo(&fixture.window, QPoint()).x()
                + strokeEnd / pixmap.devicePixelRatio();
        const auto x = [&](const QLabel *label) {
            return label->mapTo(&fixture.window, label->contentsRect().topLeft()).x();
        };
        auto *left = x(reference) < x(candidate) ? reference : candidate;
        auto *right = left == reference ? candidate : reference;
        QCOMPARE(x(left), 14);
        const qreal rightInset = x(right) - lineRight;
        const auto geometry = QString("distance=%1, line=%2, handle=%3+%4, pixels=%5/%6, "
                                      "right header=%7, label=%8, inset=%9")
                                      .arg(rightInset)
                                      .arg(lineRight)
                                      .arg(handle->mapTo(&fixture.window, QPoint()).x())
                                      .arg(handle->width())
                                      .arg(strokeEnd)
                                      .arg(pixmap.devicePixelRatio())
                                      .arg(right->parentWidget()->mapTo(&fixture.window, QPoint()).x())
                                      .arg(x(right))
                                      .arg(right->parentWidget()->layout()->contentsMargins().left());
        QVERIFY2(qAbs(rightInset - 14) <= 0.5, qPrintable(geometry));
        const auto leftInk = firstInk(left);
        const auto rightInk = firstInk(right);
        QVERIFY(leftInk >= 0 && rightInk >= 0);
        QVERIFY(qAbs((x(left) + leftInk) - (rightInset + rightInk)) <= 1.0);
    };
    QVERIFY(!fixture.candidate()->getCurrentFileDetails().isPixmapLoaded);
    verifyInsets();
    QVERIFY(fixture.select(fixture.second));
    QTRY_VERIFY(fixture.ready(fixture.second));
    for (auto *view : { fixture.reference(), fixture.candidate() }) {
        QTest::mouseClick(view->viewport(), Qt::LeftButton);
        verifyInsets();
        fixture.action("compareswap")->trigger();
        auto *handle = fixture.splitter()->handle(1);
        const QPoint point = handle->rect().center();
        QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, point);
        sendMouseMove(handle, point + QPoint(40, 0), Qt::LeftButton);
        QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, point + QPoint(40, 0));
        fixture.window.resize(961, 660);
        QCoreApplication::processEvents();
        verifyInsets();
    }
}

void WindowBehaviorTests::testCompareDividerAfterSwap()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *splitter = fixture.splitter();
    const auto *beforeSwap = splitter->handle(1);
    fixture.action("compareswap")->trigger();
    auto *handle = splitter->handle(1);
    QVERIFY(handle != beforeSwap);
    QCOMPARE(handle->focusPolicy(), Qt::StrongFocus);
    QVERIFY(!handle->accessibleName().isEmpty());
    splitter->setSizes({ 350, 600 });
    const auto before = splitter->sizes();
    QTest::keyClick(handle, Qt::Key_Right);
    QCOMPARE(splitter->sizes().first(), before.first() + 16);
    QTest::mouseDClick(handle, Qt::LeftButton, Qt::NoModifier, handle->rect().center());
    const auto reset = splitter->sizes();
    QVERIFY(qAbs(reset.first() - reset.last()) <= 1);
}

void WindowBehaviorTests::testCompareFirstLoadKeepsReference_data()
{
    QTest::addColumn<bool>("panned");
    QTest::addColumn<bool>("shortWindow");
    QTest::newRow("fit") << false << false;
    QTest::newRow("fit-short-window") << false << true;
    QTest::newRow("panned") << true << false;
}

void WindowBehaviorTests::testCompareFirstLoadKeepsReference()
{
    QFETCH(bool, panned);
    QFETCH(bool, shortWindow);
    CompareFixture fixture;
    fixture.first = fixture.writeImage("portrait.bmp", { 850, 1650 }, Qt::red);
    OPEN_COMPARISON(fixture);
    auto *reference = fixture.reference();
    if (shortWindow) {
        // Keep this within a short viewport without observing a resize below
        // AppKit's content-height floor while the drop test is in progress.
        const int height = fixture.window.minimumSizeHint().height()
                + 2 * fixture.window.fontMetrics().height();
        fixture.window.resize(fixture.window.width(), height);
        QTRY_COMPARE(fixture.window.height(),
                     nativeWindowContentSize(fixture.window.windowHandle()).height());
        QTRY_VERIFY(reference->viewport()->height() <= 128);
    }
    if (panned)
        panComparisonReference(reference);
    else
        QTRY_VERIFY(reference->isImageAtFit());
    QTest::qWait(80);
    ComparisonReferenceObserver observer(reference);

    const auto gate = std::make_shared<QSemaphore>();
    auto releaseGate = qScopeGuard([gate] { gate->release(); });
    QvAsync::schedule([gate] { gate->acquire(); }, 0, QvAsync::Lane::Comparison);
    QVERIFY(fixture.select(fixture.second));
    QTest::qWait(80);
    QVERIFY(fixture.feedback().startsWith(QStringLiteral("Loading ")));
    QVERIFY(fixture.window.findChild<QLabel *>("comparisonStatus")->isVisible());
    QVERIFY(!fixture.candidate()->getCurrentFileDetails().isPixmapLoaded);
    observer.verifyUnchanged();

    releaseGate.dismiss();
    gate->release();
    QTRY_VERIFY(fixture.ready(fixture.second));
    QTRY_VERIFY(fixture.candidate()->isImageAtFit());
    QTest::qWait(80);
    QVERIFY(fixture.feedback().isEmpty());
    observer.verifyUnchanged();
}

void WindowBehaviorTests::testCompareReplacementKeepsReference()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    const QString retry = fixture.writeImage("other/retry.bmp", { 760, 1100 }, Qt::green);
    QVERIFY(!retry.isEmpty());
    QFile invalid(fixture.directory.filePath("other/invalid.ppm"));
    QVERIFY(invalid.open(QIODevice::WriteOnly));
    const QByteArray truncated("P6\n20 10\n255\n");
    QCOMPARE(invalid.write(truncated), truncated.size());
    invalid.close();

    panComparisonReference(fixture.reference());
    QTest::qWait(80);
    ComparisonReferenceObserver observer(fixture.reference());
    QVERIFY(fixture.select(invalid.fileName()));
    QTRY_COMPARE(fixture.feedback(), QStringLiteral("Unable to display this image."));
    QVERIFY(fixture.window.findChild<QLabel *>("comparisonStatus")->isVisible());
    QVERIFY(fixture.ready(fixture.second));
    QTest::qWait(80);
    observer.verifyUnchanged();

    QVERIFY(fixture.select(retry));
    QTRY_VERIFY(fixture.ready(retry));
    QTRY_VERIFY(fixture.candidate()->isImageAtFit());
    QTest::qWait(80);
    QVERIFY(fixture.feedback().isEmpty());
    observer.verifyUnchanged();
}

void WindowBehaviorTests::testCompareDividerRefitsReference()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *reference = fixture.reference();
    QTRY_VERIFY(reference->isImageAtFit());
    const int width = reference->viewport()->width();
    const qreal zoom = reference->getZoomLevel();

    QTest::keyClick(fixture.splitter()->handle(1), Qt::Key_Left);
    QTRY_VERIFY(reference->viewport()->width() < width);
    QTRY_VERIFY(reference->getZoomLevel() < zoom);
    QVERIFY(reference->isImageAtFit());
}

void WindowBehaviorTests::testCompareZoom()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    a->zoomAbsolute(2.0);
    b->zoomAbsolute(1.0);
    a->zoomRelative(1.25);
    QCOMPARE(a->getZoomLevel(), 2.5);
    QCOMPARE(b->getZoomLevel(), 1.25);
    a->zoomRelative(100.0);
    QCOMPARE(a->getZoomLevel(), 64.0);
    QCOMPARE(b->getZoomLevel(), 32.0);
    a->zoomRelative(0.5);
    QCOMPARE(a->getZoomLevel(), 32.0);
    QCOMPARE(b->getZoomLevel(), 16.0);
}

void WindowBehaviorTests::testCompareIndependent()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    QVERIFY(fixture.action("comparezoom")->isChecked());
    fixture.action("comparezoom")->trigger();
    QVERIFY(fixture.action("comparepan")->isChecked());
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    a->zoomAbsolute(2.0);
    b->zoomAbsolute(1.0);
    const auto aTransform = a->viewportTransform();
    b->zoomRelative(2.0);
    QCOMPARE(a->viewportTransform(), aTransform);
    QCOMPARE(b->getZoomLevel(), 2.0);
}

void WindowBehaviorTests::testCompareTrackpadPan()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    for (auto *view : { a, b }) {
        view->zoomAbsolute(3.0, Qv::CalculateViewportCenterPos);
        QTRY_COMPARE_WITH_TIMEOUT(view->viewportUpdateMode(), QGraphicsView::NoViewportUpdate,
                                  5000);
    }
    QTest::qWait(100);
    const auto submissions = [](QVGraphicsView *v) {
        return v->nativePresentation()
                .nativeMetalRendererDiagnostics()
                .compositorGeometryUpdateCount;
    };
    const auto bounds = [](QVGraphicsView *view) {
        return view->nativePresentation().nativeMetalRendererDiagnostics().submittedImageBounds;
    };
    const auto initialA = bounds(a);
    const auto initialB = bounds(b);
    const auto submittedA = submissions(a);
    const auto submittedB = submissions(b);
    const QPointF delta(.25, -.125);
    QVERIFY(sendScrollSample(a->viewport(), delta, Qt::ScrollBegin));
    QVERIFY(sendScrollSample(b->viewport(), delta, Qt::ScrollUpdate));
    QVERIFY(sendScrollSample(b->viewport(), { }, Qt::ScrollEnd));
    QCOMPARE(submissions(a), submittedA);
    QCOMPARE(submissions(b), submittedB);
    QTRY_COMPARE_WITH_TIMEOUT(bounds(a).topLeft(), initialA.topLeft() + delta * 2, 500);
    QCOMPARE(submissions(a), submittedA + 1);
    QCOMPARE(submissions(b), submittedB + 1);
    QCOMPARE(bounds(b).topLeft(),
             initialB.topLeft()
                     + QPointF(.5 * initialB.width() / initialA.width(),
                               -.25 * initialB.height() / initialA.height()));
    QPointingDevice pad("trackpad", 77, QInputDevice::DeviceType::TouchPad,
                        QPointingDevice::PointerType::Finger, QInputDevice::Capability::PixelScroll,
                        5, 0);
    for (bool linked : { true, false }) {
        if (!linked)
            fixture.action("comparepan")->trigger();
        const auto beforeA = submissions(a);
        const auto beforeB = submissions(b);
        const auto pos = a->viewport()->rect().center();
        for (const auto phase :
             { Qt::ScrollBegin, Qt::ScrollUpdate, Qt::ScrollMomentum, Qt::ScrollEnd }) {
            const QPoint delta = phase == Qt::ScrollUpdate || phase == Qt::ScrollMomentum
                    ? QPoint(-22, -14)
                    : QPoint();
            QWheelEvent e(pos, a->viewport()->mapToGlobal(pos), delta, delta * 2, Qt::NoButton,
                          Qt::NoModifier, phase, false, Qt::MouseEventNotSynthesized, &pad);
            QVERIFY(QCoreApplication::sendEvent(a->viewport(), &e));
            QVERIFY(e.isAccepted());
        }
        QCOMPARE(submissions(a), beforeA + 2);
        QCOMPARE(submissions(b), beforeB + (linked ? 2 : 0));
    }
}

void WindowBehaviorTests::testComparePan()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    a->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    b->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    auto *source = a->horizontalScrollBar();
    auto *target = b->horizontalScrollBar();
    source->setValue(source->maximum() - 20);
    const int initial = target->value();
    source->triggerAction(QAbstractSlider::SliderToMaximum);
    QCOMPARE(target->value() - initial, 10);
    QTest::keyClick(a, Qt::Key_Left);
    QVERIFY(target->value() < initial + 10);
    b->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QCOMPARE(target->minimum(), target->maximum());
    const int sourceBefore = source->value();
    QTest::keyClick(b, Qt::Key_Left);
    QCOMPARE(source->value(), sourceBefore);
    b->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    fixture.action("comparepan")->trigger();
    const int unlinked = target->value();
    source->triggerAction(QAbstractSlider::SliderToMinimum);
    QCOMPARE(target->value(), unlinked);
}

void WindowBehaviorTests::testCompareSwap()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    fixture.splitter()->setSizes({ 610, 330 });
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    a->zoomAbsolute(1.25, Qv::CalculateViewportCenterPos);
    b->zoomAbsolute(1.75, Qv::CalculateViewportCenterPos);
    b->setFocus();
    QTest::keyClick(b, Qt::Key_Right);
    const QPointF old = b->mapToScene(b->viewport()->rect().center());
    fixture.action("compareswap")->trigger();
    QCOMPARE(fixture.candidate(), b);
    QCOMPARE(b->getZoomLevel(), 1.75);
    QVERIFY(b->mapToGlobal(QPoint()).x() < a->mapToGlobal(QPoint()).x());
    QVERIFY(b->hasFocus());
    fixture.action("compareswap")->trigger();
    QVERIFY(a->mapToGlobal(QPoint()).x() < b->mapToGlobal(QPoint()).x());
    QVERIFY(QLineF(old, b->mapToScene(b->viewport()->rect().center())).length() <= 1.1);
}

void WindowBehaviorTests::testCompareReplacement()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    const QString brokenPath = fixture.directory.filePath("broken.ppm");
    QFile broken(brokenPath);
    QVERIFY(broken.open(QIODevice::WriteOnly));
    const QByteArray header("P6\n20 10\n255\n");
    QCOMPARE(broken.write(header), header.size());
    broken.close();
    QCOMPARE(QImageReader(brokenPath).size(), QSize(20, 10));
    QVERIFY(fixture.select(brokenPath));
    QTRY_COMPARE(fixture.feedback(), QStringLiteral("Unable to display this image."));
    QVERIFY(fixture.ready(fixture.second));
    const QString latest = fixture.writeImage("d.bmp", { 640, 500 }, Qt::green);
    QVERIFY(fixture.select(brokenPath));
    QVERIFY(fixture.select(latest));
    fixture.action("compareswap")->trigger();
    QTRY_VERIFY(fixture.ready(latest));
    QVERIFY(fixture.candidate()->mapToGlobal(QPoint()).x()
            < fixture.reference()->mapToGlobal(QPoint()).x());
}

void WindowBehaviorTests::testCompareExitWhileLoading()
{
    CompareFixture fixture;
    OPEN_COMPARISON(fixture);
    QVERIFY(fixture.select(fixture.second));
    fixture.action("compare")->trigger();
    QTRY_VERIFY(!fixture.candidate());
    fixture.action("compare")->trigger();
    QTRY_VERIFY(fixture.candidate());
    QVERIFY(QvAsync::drain(5000));
    QCoreApplication::processEvents();
    QVERIFY(!fixture.candidate()->getCurrentFileDetails().isPixmapLoaded);
    fixture.window.openFile(fixture.second);
    QTRY_COMPARE(fixture.reference()->getCurrentFileDetails().fileInfo.absoluteFilePath(),
                 fixture.second);
    QVERIFY(!fixture.candidate());
}

void WindowBehaviorTests::testCompareLargeCandidate()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    const QString path = fixture.writeSquareSvg("other/large-candidate.svg", 80000);
    QVERIFY(!path.isEmpty());
    QVERIFY(fixture.select(path));
    QTRY_VERIFY2(fixture.ready(path), qPrintable(fixture.feedback()));
    const auto &details = fixture.candidate()->getCurrentFileDetails();
    QVERIFY(details.isVectorLoaded);
    QCOMPARE(details.loadedPixmapSize, QSize(80000, 80000));
    QVERIFY(fixture.feedback().isEmpty());
}

void WindowBehaviorTests::testCompareLargeReference()
{
    CompareFixture fixture;
    fixture.first = fixture.writeSquareSvg("large-reference.svg", 80000);
    OPEN_COMPARISON(fixture);
    QVERIFY(fixture.select(fixture.second));
    QTRY_VERIFY2(fixture.ready(fixture.second), qPrintable(fixture.feedback()));
    const auto &reference = fixture.reference()->getCurrentFileDetails();
    QCOMPARE(reference.fileInfo.absoluteFilePath(), fixture.first);
    QVERIFY(reference.isVectorLoaded);
    QCOMPARE(reference.loadedPixmapSize, QSize(80000, 80000));
    QCOMPARE(fixture.candidate()->getCurrentFileDetails().loadedPixmapSize, QSize(1000, 800));
    QVERIFY(fixture.feedback().isEmpty());
}

void WindowBehaviorTests::testCompareAnimatedCandidate()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    const QString path = QFINDTESTDATA("data/remediation.gif");
    QVERIFY(!path.isEmpty());
    QImageReader reader(path);
    QVERIFY(reader.supportsAnimation());
    QCOMPARE(reader.imageCount(), 4);
    QVERIFY(fixture.select(path));
    QTRY_VERIFY2(fixture.ready(path), qPrintable(fixture.feedback()));
    QVERIFY(!fixture.candidate()->getCurrentFileDetails().isMovieLoaded);
    QCOMPARE(fixture.candidate()->getLoadedMovie().state(), QVMovie::NotRunning);
}

void WindowBehaviorTests::testCompareAnimatedReference()
{
    CompareFixture fixture;
    fixture.first = QFINDTESTDATA("data/remediation.gif");
    QVERIFY(!fixture.first.isEmpty());
    fixture.window.openFile(fixture.first);
    auto *view = fixture.reference();
    auto &movie = view->getLoadedMovie();
    QTRY_VERIFY(movie.currentFrameNumber() >= 0);
    for (bool paused : { false, true }) {
        if (paused)
            view->setPaused(true);
        const auto previous = paused ? QVMovie::Paused : QVMovie::Running;
        QTRY_COMPARE(movie.state(), previous);
        QTRY_VERIFY(fixture.action("compare")->isEnabled());
        fixture.action("compare")->trigger();
        QTRY_VERIFY(fixture.candidate());
        QCOMPARE(movie.state(), QVMovie::Paused);
        const int frame = movie.currentFrameNumber();
        QVERIFY(!fixture.action("nextframe")->isEnabled());
        QVERIFY(fixture.select(fixture.second));
        QTRY_VERIFY(fixture.ready(fixture.second));
        QCOMPARE(movie.currentFrameNumber(), frame);
        fixture.action("compare")->trigger();
        QTRY_VERIFY(!fixture.candidate());
        QCOMPARE(movie.state(), previous);
    }
}

void WindowBehaviorTests::testLargeNefxLoadsAsNativeTiles()
{
    const QString path = qEnvironmentVariable("FOVELLE_NEFX_SAMPLE");
    if (path.isEmpty())
        QSKIP("Set FOVELLE_NEFX_SAMPLE to the Nikon Z8 monitor sample.");
    QVERIFY(QFileInfo::exists(path));

    CompareFixture fixture;
    auto *view = fixture.reference();
    QVERIFY(view);
    QElapsedTimer elapsed;
    elapsed.start();
    QTimer heartbeat;
    heartbeat.setTimerType(Qt::PreciseTimer);
    qint64 previous = 0;
    qint64 maximumGap = 0;
    int ticksBeforeLoad = 0;
    QObject::connect(&heartbeat, &QTimer::timeout, &heartbeat, [&] {
        const qint64 now = elapsed.elapsed();
        maximumGap = qMax(maximumGap, now - previous);
        previous = now;
        if (!view->getCurrentFileDetails().isPixmapLoaded)
            ++ticksBeforeLoad;
    });
    heartbeat.start(16);
    fixture.window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(view->getCurrentFileDetails().isPixmapLoaded, 30000);
    const auto &details = view->getCurrentFileDetails();
    QVERIFY(details.sourceColor.isRaw);
    QCOMPARE(details.baseImageSize, QSize(16512, 11008));
    QVERIFY(details.isNativeSDRLoaded);
    QVERIFY(ticksBeforeLoad > 0);

    auto diagnostics = [&] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    QTRY_VERIFY(diagnostics().firstFramePresented);
    QVERIFY(diagnostics().sdrTileCount > 1);
    QVERIFY(diagnostics().usesPersistentSDRTileSurface);
    view->zoomAbsolute(0.05);
    QTRY_COMPARE(diagnostics().sdrVisibleTileCount, 0);
    qInfo() << "NEFX load_ms=" << details.decodeMilliseconds
            << "max_main_thread_timer_gap_ms=" << maximumGap;

    view->zoomAbsolute(1.0);
    QTRY_VERIFY(diagnostics().sdrVisibleTileCount > 0);
    QVERIFY(diagnostics().sdrVisibleTileCount < diagnostics().sdrTileCount);

    const auto evidence = qEnvironmentVariable("FOVELLE_UI_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        nativeActivateTestWindow(fixture.window.windowHandle());
        const int number = nativeWindowNumber(fixture.window.windowHandle());
        QVERIFY(number > 0);
        auto *horizontal = view->horizontalScrollBar();
        auto *vertical = view->verticalScrollBar();
        horizontal->setValue((horizontal->minimum() + horizontal->maximum()) / 2);
        for (const int percent : { 35, 65 }) {
            vertical->setValue(vertical->minimum()
                               + (vertical->maximum() - vertical->minimum()) * percent / 100);
            QTest::qWait(200);
            const auto fileName = QString("nefx-100-percent-pan-%1.png").arg(percent);
            const auto capturePath = QDir(evidence).filePath(fileName);
            QCOMPARE(QProcess::execute("/usr/sbin/screencapture",
                                       { "-x", "-o", "-a", "-l", QString::number(number),
                                         capturePath }), 0);
            const auto luma = QImage(capturePath).convertToFormat(QImage::Format_Grayscale8);
            QVERIFY(!luma.isNull());
            const int lag = qMax(1, qRound(fixture.window.devicePixelRatio()));
            const int left = luma.width() * 15 / 100;
            const int right = luma.width() * 85 / 100;
            for (const int band : { 2, 4, 6 }) {
                const int top = luma.height() * band / 10;
                const int bottom = luma.height() * (band + 2) / 10;
                qint64 contrast = 0;
                for (int y = top; y < bottom; ++y) {
                    const auto *row = luma.constScanLine(y);
                    for (int x = left; x < right; ++x)
                        contrast += qAbs(int(row[x + lag]) - int(row[x]));
                }
                const auto mean = qreal(contrast) / ((bottom - top) * (right - left));
                // The sample shows illuminated LCD subpixels in each band.
                // The upscaled proxy loses most of their local contrast.
                QVERIFY2(mean > 4.0, qPrintable(QString("Pan %1%, band %2: contrast %3")
                                                       .arg(percent).arg(band).arg(mean)));
            }
        }
    }
}

void WindowBehaviorTests::testCompareFormatCoverage_data()
{
    QTest::addColumn<QString>("path");
    QTest::addColumn<bool>("asReference");
    const auto manifest = qEnvironmentVariable("FOVELLE_FORMAT_FIXTURES");
    if (manifest.isEmpty())
        QSKIP("The format coverage driver supplies representative file fixtures.");
    QFile file(manifest);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto entries = QJsonDocument::fromJson(file.readAll()).object();
    QVERIFY(!entries.isEmpty());
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        QTest::newRow(qPrintable(it.key() + " reference")) << it.value().toString() << true;
        QTest::newRow(qPrintable(it.key() + " candidate")) << it.value().toString() << false;
    }
}

void WindowBehaviorTests::testHdrHeifNativePlayback()
{
    ScopedOptionValues options({ { "framethumbnailhoverenabled", false } });
    ScopedHDRTestDisplay display;
    CompareFixture fixture;
    fixture.window.raise();
    fixture.window.activateWindow();
    QTRY_VERIFY(fixture.window.isActiveWindow());
    auto *view = fixture.reference();
    const auto path = QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + "/heif-display/PQ.avifs";
    const auto &movie = view->getLoadedMovie();
    const auto pauseOnSecondFrame =
            connect(&movie, &QVMovie::frameChanged, &fixture.window, [&movie, view](int index) {
                if (index == 1 && movie.state() == QVMovie::Running)
                    view->setPaused(true);
            });
    const auto disconnectOnExit = qScopeGuard([&] { disconnect(pauseOnSecondFrame); });
    fixture.window.openFile(path);
    QTRY_VERIFY(view->getCurrentFileDetails().isMovieLoaded);
    QTRY_COMPARE(movie.state(), QVMovie::Paused);
    QCOMPARE(movie.currentFrameNumber(), 1);
    disconnect(pauseOnSecondFrame);
    const auto renderState = [&] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    QTRY_VERIFY(renderState().firstFramePresented && renderState().nativeSurfacePrepared);
    QCOMPARE(observedTransition(renderState()).firstHeadroom, 1.0F);
    QVERIFY(view->getCurrentFileDetails().isNativeHDRLoaded);
    QCOMPARE(view->getCurrentFileDetails().hdrMetadata.transferFunction, QString("PQ"));
    const auto before = renderState();
    view->jumpToNextFrame();
    QTRY_COMPARE(movie.currentFrameNumber(), 2);
    QTRY_VERIFY(renderState().presentedRenderGeneration > before.presentedRenderGeneration);
    QCOMPARE(renderState().geometryGeneration, before.geometryGeneration);
    QTRY_VERIFY([&] {
        const auto state = renderState();
        return state.presentedBrightnessProgress == 1.0F && state.presentedHeadroom > 1.0F;
    }());
    QVERIFY(!renderState().holdingPreviousFrame);

    const auto collection = QStringLiteral(FOVELLE_TEST_FIXTURE_DIR)
            + "/heif-display/PQ-collection.heic";
    fixture.window.openFile(collection);
    QTRY_COMPARE(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), collection);
    QVERIFY(view->getCurrentFileDetails().isMovieLoaded);
    QVERIFY(!movie.isTimed());
    QCOMPARE(movie.currentFrameNumber(), 0);
    QCOMPARE(movie.state(), QVMovie::Paused);
    view->jumpToNextFrame();
    QTRY_COMPARE(movie.currentFrameNumber(), 1);
}

void WindowBehaviorTests::testCompareFormatCoverage()
{
    QFETCH(QString, path);
    QFETCH(bool, asReference);
    CompareFixture fixture;
    const auto control = fixture.first;
    if (asReference)
        fixture.first = path;
    // The external NEFX fixture needs a full 16512×11008 decode on a
    // separate volume before the comparison session can open.
    QVERIFY(!fixture.first.isEmpty());
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY_WITH_TIMEOUT(fixture.window.getIsPixmapLoaded(), 15000);
    QVERIFY(fixture.action("compare"));
    fixture.action("compare")->trigger();
    QTRY_VERIFY(fixture.candidate());
    const auto &reference = fixture.reference()->getCurrentFileDetails();
    QCOMPARE(reference.fileInfo.absoluteFilePath(), fixture.first);
    QVERIFY(reference.loadedPixmapSize.isValid());
    if (reference.sourceColor.isRaw)
        QVERIFY(!reference.isMovieLoaded);
    const auto candidatePath = asReference ? control : path;
    QVERIFY(fixture.select(candidatePath));
    QTRY_VERIFY2_WITH_TIMEOUT(fixture.ready(candidatePath), qPrintable(fixture.feedback()), 15000);
    const auto &candidate = fixture.candidate()->getCurrentFileDetails();
    QVERIFY(candidate.loadedPixmapSize.isValid());
    QVERIFY(!candidate.isMovieLoaded);

    auto *view = asReference ? fixture.reference() : fixture.candidate();
    view->setPaused(true);
    const auto &details = view->getCurrentFileDetails();
    const QSize sourceSize = details.loadedPixmapSize;
    const auto imageSize = view->getEffectiveOriginalSize();
    const QSize viewportSize = view->viewport()->size();
    const qreal fit = std::min(viewportSize.width() / imageSize.width(),
                               viewportSize.height() / imageSize.height());
    const qreal zoom = std::clamp(fit * 3.0, 1.25, 64.0);
    view->zoomAbsolute(zoom / 2.0, Qv::CalculateViewportCenterPos);
    const auto beforeZoom = view->viewportTransform();
    view->zoomAbsolute(zoom, Qv::CalculateViewportCenterPos);
    QTRY_COMPARE(view->getZoomLevel(), zoom);
    QVERIFY(view->viewportTransform().m11() != beforeZoom.m11());

    auto *horizontal = view->horizontalScrollBar();
    auto *vertical = view->verticalScrollBar();
    auto *scrollbar = horizontal->maximum() > horizontal->minimum() ? horizontal : vertical;
    QVERIFY(scrollbar->maximum() > scrollbar->minimum());
    const auto beforePan = view->viewportTransform();
    scrollbar->triggerAction(scrollbar->value() < scrollbar->maximum()
                                     ? QAbstractSlider::SliderSingleStepAdd
                                     : QAbstractSlider::SliderSingleStepSub);
    QTRY_VERIFY(view->viewportTransform() != beforePan);
    QCOMPARE(view->getZoomLevel(), zoom);
    QCOMPARE(details.loadedPixmapSize, sourceSize);
}

void WindowBehaviorTests::testCompareNativeLayout()
{
    CompareFixture fixture;
    const QString sample = QFINDTESTDATA("data/portable-hdr/gain-map.jpg");
    QVERIFY(!sample.isEmpty());
    OPEN_COMPARISON(fixture);
    QVERIFY(fixture.select(sample));
    QTRY_VERIFY(fixture.ready(sample));
    auto *b = fixture.candidate();
    QVERIFY(b->getCurrentFileDetails().isNativeHDRLoaded);
    QTRY_VERIFY(!b->nativePresentation().nativeMetalRendererDiagnostics().nativeViewportFrame.isEmpty());
    const auto before = b->nativePresentation().nativeMetalRendererDiagnostics();
    fixture.action("compareswap")->trigger();
    fixture.splitter()->setSizes({ 530, 410 });
    QTRY_COMPARE(b->nativePresentation().nativeMetalRendererDiagnostics().nativeViewportFrame.x(),
                 qreal(b->viewport()->mapTo(&fixture.window, QPoint()).x()));
    const auto after = b->nativePresentation().nativeMetalRendererDiagnostics();
    QVERIFY(after.imageActive);
    QVERIFY(after.nativeViewportFrame.x() < before.nativeViewportFrame.x());
    QCOMPARE(after.geometryGeneration, before.geometryGeneration);
    QVERIFY(b->mapToGlobal(QPoint()).x() < fixture.reference()->mapToGlobal(QPoint()).x());
    QVERIFY(fixture.ready(sample));
}

void WindowBehaviorTests::testCompareGestureOwnership()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    fixture.action("comparezoom")->trigger();
    a->zoomAbsolute(1.0);
    b->zoomAbsolute(1.0);
    QVERIFY(sendNativeGesture(a, Qt::BeginNativeGesture, QPoint(10, 10)));
    QVERIFY(sendNativeGesture(b, Qt::ZoomNativeGesture, QPoint(10, 10), 0.25));
    QCOMPARE(a->getZoomLevel(), 1.25);
    QCOMPARE(b->getZoomLevel(), 1.0);
    fixture.action("compareswap")->trigger();
    QVERIFY(sendNativeGesture(b, Qt::ZoomNativeGesture, QPoint(10, 10), 0.5));
    QCOMPARE(a->getZoomLevel(), 1.25);
    QCOMPARE(b->getZoomLevel(), 1.0);
    QVERIFY(sendNativeGesture(b, Qt::EndNativeGesture, QPoint(10, 10)));
    QVERIFY(sendNativeGesture(b, Qt::BeginNativeGesture, QPoint(10, 10)));
    QVERIFY(sendNativeGesture(b, Qt::ZoomNativeGesture, QPoint(10, 10), 0.5));
    QVERIFY(sendNativeGesture(b, Qt::EndNativeGesture, QPoint(10, 10)));
    QCOMPARE(a->getZoomLevel(), 1.25);
    QCOMPARE(b->getZoomLevel(), 1.5);
}

void WindowBehaviorTests::testCompareWheelOwnershipEnds()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *reference = fixture.reference();
    auto *candidate = fixture.candidate();
    auto *comparison = fixture.window.findChild<QVComparison *>();
    QVERIFY(comparison);

    QCOMPARE(comparison->wheelTarget(reference, Qt::ScrollBegin), reference);
    QCOMPARE(comparison->wheelTarget(candidate, Qt::ScrollUpdate), reference);
    QCOMPARE(comparison->wheelTarget(candidate, Qt::ScrollMomentum), reference);
    QCOMPARE(comparison->wheelTarget(candidate, Qt::ScrollEnd), reference);
    QCOMPARE(comparison->wheelTarget(candidate, Qt::ScrollUpdate), candidate);
    comparison->cancelInput();
    QCOMPARE(comparison->wheelTarget(reference, Qt::ScrollMomentum), nullptr);
    QCOMPARE(comparison->wheelTarget(reference, Qt::ScrollEnd), nullptr);
    QCOMPARE(comparison->wheelTarget(reference, Qt::ScrollUpdate), reference);
    QCOMPARE(comparison->wheelTarget(candidate, Qt::NoScrollPhase), candidate);
}

void WindowBehaviorTests::testCompareZoomHeadersCoalesce()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *reference = fixture.reference();
    auto *candidate = fixture.candidate();
    reference->zoomAbsolute(1.0);
    candidate->zoomAbsolute(1.0);
    const auto percent = [](qreal level) {
        return QLocale().toString(level * 100.0, 'f', 1) + QLatin1Char('%');
    };
    QTRY_VERIFY(reference->accessibleName().contains(percent(1.0)));
    QTRY_VERIFY(candidate->accessibleName().contains(percent(1.0)));
    const QString before = reference->accessibleName();

    for (int step = 0; step < 4; ++step)
        reference->zoomRelative(1.25);
    QCOMPARE(reference->getZoomLevel(), 2.44140625);
    QCOMPARE(candidate->getZoomLevel(), reference->getZoomLevel());
    QCOMPARE(reference->accessibleName(), before);
    QTRY_VERIFY(reference->accessibleName().contains(percent(reference->getZoomLevel())));
    QTRY_VERIFY(candidate->accessibleName().contains(percent(candidate->getZoomLevel())));
}

void WindowBehaviorTests::testCompareZoomCommands()
{
    CompareFixture fixture;
    PREPARE_PAIR(fixture);
    auto *a = fixture.reference();
    auto *b = fixture.candidate();
    a->setFocus();
    QVERIFY(a->isImageAtFit());
    QVERIFY(b->isImageAtFit());
    fixture.window.toggleFitAnd100();
    QCOMPARE(a->getZoomLevel(), 1.0);
    QCOMPARE(b->getZoomLevel(), 1.0);
    fixture.action("comparezoom")->trigger();
    b->setFocus();
    fixture.window.toggleFitAnd100();
    QCOMPARE(a->getZoomLevel(), 1.0);
    QVERIFY(b->isImageAtFit());

    b->zoomAbsolute(1.5);
    fixture.window.showFileInfo();
    auto *zoomLabel = fixture.window.findChild<QLabel *>("zoomLevelLabel");
    auto *comparison = fixture.window.findChild<QVComparison *>();
    QVERIFY(zoomLabel && comparison);
    const auto locale = fixture.window.locale();
    QTRY_COMPARE(zoomLabel->text(), locale.toString(150.0, 'f', 1) + locale.percent());
    comparison->activate(a);
    QTRY_COMPARE(zoomLabel->text(), locale.toString(100.0, 'f', 1) + locale.percent());
}

void WindowBehaviorTests::testComparisonFileActionsFollowActivePane()
{
    CompareFixture fixture;
    ReviewWindowScope scope(fixture.window);
    PREPARE_PAIR(fixture);
    QTest::mouseClick(fixture.candidate()->viewport(), Qt::LeftButton);
    QVERIFY(fixture.candidate()->accessibleName().contains("Active pane:"));

    auto *reload = fixture.action("reloadfile");
    QVERIFY(reload && reload->isEnabled());
    QVERIFY(!fixture.writeImage("other/b.bmp", { 640, 400 }, Qt::green).isEmpty());
    ActionManager::actionTriggered(reload, &fixture.window);
    QTRY_COMPARE(fixture.candidate()->getCurrentFileDetails().baseImageSize, QSize(640, 400));
    QCOMPARE(fixture.reference()->getCurrentFileDetails().baseImageSize, QSize(2000, 1250));

    auto *reveal = fixture.action("opencontainingfolder");
    QVERIFY(reveal && reveal->isEnabled());
    QVERIFY(QFile::remove(fixture.first));
    QVERIFY(QFile::remove(fixture.second));
    const bool nativeDialogsDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restoreDialogs = qScopeGuard([nativeDialogsDisabled] {
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDialogsDisabled);
    });
    ActionManager::actionTriggered(reveal, &fixture.window);
    QTRY_VERIFY(fixAlertVisible(fixture.window));
    auto *message = fixture.window.findChild<QMessageBox *>();
    QVERIFY(message);
    QVERIFY(message->text().contains(QFileInfo(fixture.second).fileName()));
}

void WindowBehaviorTests::testCompareRemove()
{
    CompareFixture fixture;
    OPEN_COMPARISON(fixture);
    auto *convert = fixture.action("convertformat");
    QVERIFY(convert && convert->isEnabled());
    QTest::mouseClick(fixture.candidate()->viewport(), Qt::LeftButton);
    const bool convertWhileEmpty = convert->isEnabled();
    QVERIFY(fixture.select(fixture.second));
    QTRY_VERIFY(fixture.ready(fixture.second));
    QTest::mouseClick(fixture.candidate()->viewport(), Qt::LeftButton);
    QVERIFY(fixture.candidate()->accessibleName().contains("Active pane:"));
    const QString latest = fixture.writeImage("d.bmp", { 640, 500 }, Qt::green);
    QVERIFY(fixture.select(latest));
    auto *remove = fixture.window.findChild<QPushButton *>("comparisonRemove");
    QVERIFY(remove && remove->isEnabled());
    remove->click();
    QVERIFY(QvAsync::drain(5000));
    QCoreApplication::processEvents();
    QVERIFY(!fixture.candidate()->getCurrentFileDetails().isPixmapLoaded);
    QVERIFY(!fixture.action("compareswap")->isEnabled());
    QVERIFY(fixture.reference()->accessibleName().contains("Active pane:"));
    QVERIFY(convert->isEnabled());
    QVERIFY(convertWhileEmpty);
    QCOMPARE(fixture.reference()->getCurrentFileDetails().fileInfo.absoluteFilePath(),
             fixture.first);
}

void WindowBehaviorTests::testCompareMaximized16KHDR()
{
    // This fixture can use over 12 GiB. Keep it off small test hosts.
    constexpr quint64 GiB = 1024ULL * 1024 * 1024;
    quint64 physicalBytes = 0;
    size_t length = sizeof(physicalBytes);
    if (sysctlbyname("hw.memsize", &physicalBytes, &length, nullptr, 0) != 0
        || physicalBytes < 32 * GiB)
        QSKIP("The two 16K HDR fixtures run on hosts with at least 32 GiB of physical memory");
    ScopedHDRTestDisplay display(2.0F);
    CompareFixture fixture;
    const auto portable = QFINDTESTDATA("data/portable-hdr/gain-map.jpg");
    QVERIFY(!portable.isEmpty());
    const QSize sourceSize(16384, 9216);
    fixture.first = fixture.directory.filePath("a-16k-hdr.jpg");
    fixture.second = fixture.directory.filePath("other/b-16k-hdr.jpg");
    QVERIFY(scaleComparisonHDRJpeg(portable, fixture.first, sourceSize));
    QVERIFY(scaleComparisonHDRJpeg(portable, fixture.second, sourceSize, true));

    fixture.window.showMaximized();
    fixture.window.raise();
    fixture.window.activateWindow();
    QTRY_VERIFY(fixture.window.isMaximized());
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY_WITH_TIMEOUT(fixture.window.getIsPixmapLoaded(), 30000);
    auto *reference = fixture.reference();
    const auto &a = reference->getCurrentFileDetails();
    QVERIFY(a.isNativeHDRLoaded);
    QCOMPARE(a.fileInfo.absoluteFilePath(), fixture.first);
    QCOMPARE(a.loadedPixmapSize, sourceSize);

    fixture.window.toggleComparison();
    QTRY_VERIFY(fixture.candidate());
    auto *candidate = fixture.candidate();
    QVERIFY(fixture.select(fixture.second));
    QTRY_VERIFY2_WITH_TIMEOUT(fixture.ready(fixture.second), qPrintable(fixture.feedback()), 30000);
    const auto &b = candidate->getCurrentFileDetails();
    QVERIFY(b.isNativeHDRLoaded);
    QCOMPARE(b.loadedPixmapSize, sourceSize);
    QCOMPARE(a.loadedPixmapSize, sourceSize);
    QVERIFY(reference->thumbnailImageCore().getLoadedHDRImage()
            != candidate->thumbnailImageCore().getLoadedHDRImage());
    QCOMPARE(a.fileInfo.absoluteFilePath(), fixture.first);
    QVERIFY(fixture.window.isMaximized());

    for (auto *view : { reference, candidate }) {
        QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(
                view->nativePresentation().nativeMetalRendererDiagnostics().persistentHDRSurfaceReady,
                30000);
        const auto diagnostics = view->nativePresentation().nativeMetalRendererDiagnostics();
        QVERIFY(diagnostics.persistentHDRSurfaceBytes > 512ULL * 1024 * 1024);
        QVERIFY(diagnostics.imageActive);
        QVERIFY(diagnostics.usesRGBA16Float);
        QVERIFY(diagnostics.wantsExtendedDynamicRangeContent);
        QVERIFY(diagnostics.contentHeadroom > 1.0F);
    }
    QVERIFY(fixture.feedback().isEmpty());
}

void WindowBehaviorTests::testCompareMaximizedHDRSameFile()
{
    CompareFixture fixture;
    const auto portable = QFINDTESTDATA("data/portable-hdr/gain-map.jpg");
    QVERIFY(!portable.isEmpty());
    const QSize fullSize(8064, 6048);
    fixture.first = fixture.directory.filePath("hdr.jpg");
    QVERIFY(scaleComparisonHDRJpeg(portable, fixture.first, fullSize));
    fixture.window.showMaximized();
    QTRY_VERIFY(fixture.window.isMaximized());

    OPEN_COMPARISON(fixture);
    QVERIFY(fixture.select(fixture.first));
    QTRY_VERIFY2_WITH_TIMEOUT(fixture.ready(fixture.first), qPrintable(fixture.feedback()), 15000);
    for (auto *view : { fixture.reference(), fixture.candidate() }) {
        const auto &details = view->getCurrentFileDetails();
        QVERIFY(details.isNativeHDRLoaded);
        QCOMPARE(details.loadedPixmapSize, fullSize);
        QCOMPARE(details.fileInfo.absoluteFilePath(), fixture.first);
    }
}

void WindowBehaviorTests::testCompareLargeEncodedFile()
{
    CompareFixture fixture;
    OPEN_COMPARISON(fixture);
    const QSize size(1600, 1200);
    const QString path = fixture.writeImage("other/full.jpg", size, Qt::blue);
    QVERIFY(!path.isEmpty());
    constexpr qint64 encodedBytes = 65 * 1024 * 1024;
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.resize(encodedBytes));
    file.close();

    QVERIFY(fixture.select(path));
    QTRY_VERIFY2(fixture.ready(path), qPrintable(fixture.feedback()));
    const auto &details = fixture.candidate()->getCurrentFileDetails();
    QVERIFY(details.isNativeSDRLoaded);
    QCOMPARE(details.loadedPixmapSize, size);
    QCOMPARE(details.sourceFileSize, encodedBytes);
    QVERIFY(fixture.feedback().isEmpty());
}

void WindowBehaviorTests::testCompareConcurrentWindows()
{
    constexpr int edge = 12500;
    CompareFixture fixtures[3];
    QString paths[3];
    for (int i = 0; i < 3; ++i) {
        auto &fixture = fixtures[i];
        OPEN_COMPARISON(fixture);
        paths[i] = fixture.writeSquareSvg("other/large-candidate.svg", edge);
        QVERIFY(!paths[i].isEmpty());
        QVERIFY(fixture.select(paths[i]));
        QTRY_VERIFY2(fixture.ready(paths[i]), qPrintable(fixture.feedback()));
    }

    for (int i = 0; i < 3; ++i) {
        auto &fixture = fixtures[i];
        QVERIFY(fixture.ready(paths[i]));
        const auto &details = fixture.candidate()->getCurrentFileDetails();
        QVERIFY(details.isVectorLoaded);
        QCOMPARE(details.loadedPixmapSize, QSize(edge, edge));
        QVERIFY(fixture.feedback().isEmpty());
    }
}

void WindowBehaviorTests::testCompareInitialEqualWidths_data()
{
    QTest::addColumn<int>("windowWidth");
    QTest::newRow("even") << 960;
    QTest::newRow("odd") << 961;
    QTest::newRow("narrow") << 690;
}

void WindowBehaviorTests::testCompareInitialEqualWidths()
{
    QFETCH(int, windowWidth);
    CompareFixture fixture;
    fixture.window.setStyleSheet("QPushButton#comparisonChoose { min-width: 295px; }");
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY(fixture.window.getIsPixmapLoaded());
    fixture.window.resize(windowWidth, 660);
    fixture.action("compare")->trigger();
    QTRY_VERIFY(fixture.candidate());
    auto *splitter = fixture.splitter();
    QTRY_VERIFY(splitter->widget(1)->minimumSizeHint().width()
                > splitter->widget(0)->minimumSizeHint().width());
    QCoreApplication::processEvents();
    const auto widths = splitter->sizes();
    QCOMPARE(widths.size(), 2);
    QCOMPARE(widths[0] + widths[1],
             splitter->contentsRect().width() - splitter->handle(1)->width());
    QVERIFY2(qAbs(widths[0] - widths[1]) <= 1,
             qPrintable(QString("%1 vs %2").arg(widths[0]).arg(widths[1])));
}

void WindowBehaviorTests::testCompareDividerCenter()
{
    CompareFixture fixture;
    OPEN_COMPARISON(fixture);
    auto *splitter = fixture.splitter();
    auto *handle = splitter->handle(1);
    const int leftEnd = splitter->widget(0)->geometry().right() + 1;
    const int rightStart = splitter->widget(1)->geometry().left();
    QCOMPARE(handle->x(), leftEnd);
    QCOMPARE(handle->x() + handle->width(), rightStart);
    QVERIFY(handle->width() >= 6);

    auto palette = handle->palette();
    const QColor stroke(34, 220, 190);
    const QColor track(10, 20, 30);
    palette.setColor(QPalette::Mid, stroke);
    palette.setColor(QPalette::Window, track);
    handle->setPalette(palette);
    const auto image = handle->grab().toImage();
    const int x = image.width() / 2;
    const int y = image.height() / 2;
    QCOMPARE(image.pixelColor(x - 1, y), stroke);
    QCOMPARE(image.pixelColor(x, y), stroke);
    QCOMPARE(image.pixelColor(0, y), track);
    QCOMPARE(image.pixelColor(image.width() - 1, y), track);
}

void WindowBehaviorTests::testCompareDividerDragLayer()
{
    CompareFixture fixture;
    fixture.first = QFINDTESTDATA("data/portable-hdr/gain-map.jpg");
    OPEN_COMPARISON(fixture);
    auto *splitter = fixture.splitter();
    auto *handle = splitter->handle(1);
    const auto initial = splitter->sizes();
    QTRY_VERIFY(fixture.reference()->nativePresentation().nativeMetalRendererDiagnostics().imageActive);
    const QRectF nativeImage =
            fixture.reference()->nativePresentation().nativeMetalRendererDiagnostics().nativeViewportFrame;
    QVERIFY(!nativeImage.isEmpty());
    const QPoint grabbed(1, handle->height() / 2);
    const QPoint moved = grabbed - QPoint(70, 0);
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, grabbed);
    sendMouseMove(handle, moved, Qt::LeftButton);
    const auto preview = nativeComparisonGuide(fixture.window.windowHandle());
    QVERIFY(!preview.frame.isEmpty());
    QVERIFY(preview.frame.intersects(nativeImage));
    QVERIFY(preview.overlappingLayers > 0);
    QVERIFY(preview.aboveOverlappingLayers);
    QCOMPARE(splitter->sizes(), initial);
    const QPoint oldOrigin = handle->mapTo(&fixture.window, QPoint());
    QCOMPARE(preview.frame.center().x(), oldOrigin.x() - 70 + handle->width() / 2.0);
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, moved);
    QVERIFY(nativeComparisonGuide(fixture.window.windowHandle()).frame.isEmpty());
    QCOMPARE(qreal(handle->mapTo(&fixture.window, QPoint()).x()) + handle->width() / 2.0,
             preview.frame.center().x());
}

void WindowBehaviorTests::testCompareDividerCancellation()
{
    CompareFixture fixture;
    OPEN_COMPARISON(fixture);
    auto *splitter = fixture.splitter();
    auto *handle = splitter->handle(1);
    splitter->setSizes({ 610, 340 });
    const auto before = splitter->sizes();
    QVERIFY(before[0] > before[1] + 20);
    const QPoint grab = handle->rect().center();
    const QPoint moved = grab - QPoint(40, 0);
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, grab);
    sendMouseMove(handle, moved, Qt::LeftButton);
    QVERIFY(!nativeComparisonGuide(fixture.window.windowHandle()).frame.isEmpty());
    QEvent canceled(QEvent::UngrabMouse);
    QApplication::sendEvent(handle, &canceled);
    QVERIFY(nativeComparisonGuide(fixture.window.windowHandle()).frame.isEmpty());
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, moved);
    QCOMPARE(splitter->sizes(), before);
    QTest::mouseDClick(handle, Qt::LeftButton, Qt::NoModifier, grab);
    const auto reset = splitter->sizes();
    QVERIFY(qAbs(reset[0] - reset[1]) <= 1);
}

void WindowBehaviorTests::testCompareExitRestoresTransform_data()
{
    QTest::addColumn<bool>("changeZoom");
    QTest::newRow("same-recorded-zoom") << false;
    QTest::newRow("different-recorded-zoom") << true;
}

void WindowBehaviorTests::testCompareExitRestoresTransform()
{
    QFETCH(bool, changeZoom);
    CompareFixture fixture;
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY(fixture.window.getIsPixmapLoaded());
    auto *view = fixture.reference();
    view->rotateImage(90);
    view->mirrorImage();
    view->zoomAbsolute(1.75, Qv::CalculateViewportCenterPos);
    view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->value() + 70);
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->value() + 50);
    QCoreApplication::processEvents();
    const QTransform expected = view->transform();
    const QPointF center = view->mapToScene(view->viewport()->rect().center());
    fixture.action("compare")->trigger();
    QTRY_VERIFY(fixture.candidate());
    QVERIFY(fixture.select(fixture.second));
    QTRY_VERIFY(fixture.ready(fixture.second));
    if (changeZoom)
        view->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    fixture.candidate()->setFocus();
    QTRY_VERIFY(fixture.candidate()->hasFocus());
    QTest::keyClick(fixture.candidate(), Qt::Key_Escape);
    QTRY_VERIFY(!fixture.candidate());
    QVERIFY(fixture.window.isVisible());
    QTRY_VERIFY(view->hasFocus());
    QCOMPARE(view->getZoomLevel(), 1.75);
    QCOMPARE(view->transform(), expected);
    QVERIFY(QLineF(center, view->mapToScene(view->viewport()->rect().center())).length() <= 1.1);
}

void WindowBehaviorTests::testCompareExitRestoresDragging()
{
    CompareFixture fixture;
    fixture.first = fixture.writeImage("small.bmp", { 500, 350 }, Qt::red);
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY(fixture.window.getIsPixmapLoaded());
    auto *view = fixture.reference();
    QVERIFY(view->viewport()->width() > 500);
    view->zoomAbsolute(3.0, Qv::CalculateViewportCenterPos);
    auto *horizontal = view->horizontalScrollBar();
    QVERIFY(horizontal->maximum() - horizontal->value() >= 64);

    fixture.action("compare")->trigger();
    QTRY_VERIFY(fixture.candidate());
    QCOMPARE(view->getZoomLevel(), 3.0);
    QTest::keyClick(view, Qt::Key_Escape);
    QTRY_VERIFY(!fixture.candidate());
    QVERIFY(fixture.window.isVisible());

    auto *canvas = view->viewport();
    const QPoint start = canvas->rect().center();
    const QPoint end = start - QPoint(64, 0);
    const int before = horizontal->value();
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
    sendMouseMove(canvas, end, Qt::LeftButton);
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end);
    QVERIFY(horizontal->value() > before);
}

void WindowBehaviorTests::testCompareExitRestoresZ()
{
    CompareFixture fixture;
    fixture.window.openFile(fixture.first);
    QTRY_VERIFY(fixture.window.getIsPixmapLoaded());
    auto *view = fixture.reference();
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit, true);
    view->fitOrConstrainImage();
    QTRY_VERIFY(view->isImageAtFit());
    const qreal fit = view->getZoomLevel();
    const QTransform fitted = view->transform();
    QVERIFY(fit < 1.0);

    fixture.action("compare")->trigger();
    QTRY_VERIFY(fixture.candidate());
    view->zoomAbsolute(fit, Qv::CalculateViewportCenterPos);
    QTest::keyClick(view, Qt::Key_Escape);
    QTRY_VERIFY(!fixture.candidate());
    QTRY_VERIFY(view->hasFocus());
    QVERIFY(fixture.action("togglefitand100")->isEnabled());

    QTest::keyClick(view, Qt::Key_Z);
    QCOMPARE(view->getZoomLevel(), 1.0);
    QVERIFY(view->transform() != fitted);
    QVERIFY(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum());
    QTest::keyClick(view, Qt::Key_Z);
    QVERIFY(view->isImageAtFit());
    QCOMPARE(view->getZoomLevel(), fit);
    QCOMPARE(view->transform(), fitted);
}

#undef OPEN_COMPARISON
#undef PREPARE_PAIR
