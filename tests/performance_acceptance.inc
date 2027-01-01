#include "cocoatrackpad.h"
#include "performance_display_probe.h"
#include "trackpad_trajectory.h"
#include "trackpad_start.h"
#include <sys/resource.h>

namespace {
class InteractionPaintCounter final : public QObject
{
public:
    int paints = 0;
    int wheels = 0;

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Paint)
            ++paints;
        if (event->type() == QEvent::Wheel)
            ++wheels;
        return QObject::eventFilter(object, event);
    }
};

double interactionPercentile95(QList<double> samples)
{
    std::sort(samples.begin(), samples.end());
    return samples.at(qCeil(samples.size() * 0.95) - 1);
}

template <typename Input>
QJsonObject measureInteraction(QVGraphicsView &view, InteractionPaintCounter &counter,
                               const PerformanceDisplayProbe &display, Input input)
{
    constexpr qint64 duration = 1000000000;
    constexpr qint64 inputInterval = 3125000;
    const auto presentation = [&view] {
        return view.nativePresentation().nativeMetalRendererDiagnostics();
    };
    const auto before = presentation();
    const int paintStart = counter.paints;
    const auto displayStart = display.frameCount();
    QElapsedTimer clock;
    clock.start();
    QList<double> inputMilliseconds;
    int samples = 0;
    for (int next = 0; clock.nsecsElapsed() < duration;) {
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        const qint64 now = clock.nsecsElapsed();
        if (now < next * inputInterval) {
            QThread::usleep(200);
            continue;
        }
        next = int(now / inputInterval) + 1;
        input(samples++);
        inputMilliseconds.append((clock.nsecsElapsed() - now) / 1000000.0);
    }
    const double elapsed = clock.nsecsElapsed() / 1000000000.0;
    const auto after = presentation();
    const auto presentedFrames = after.presentedFrameCount - before.presentedFrameCount;
    return { { "input_hz", samples / elapsed },
             { "input_p95_ms", interactionPercentile95(inputMilliseconds) },
             { "qt_paint_hz", (counter.paints - paintStart) / elapsed },
             { "display_capture_fps",
               display.available() ? QJsonValue((display.frameCount() - displayStart) / elapsed)
                                   : QJsonValue() },
             { "native_drawable_feedback_hz",
               after.imageActive && !after.usesPersistentSDRTileSurface
                       ? QJsonValue(presentedFrames / elapsed)
                       : QJsonValue() },
             { "compositor_submit_hz",
               after.imageActive ? QJsonValue((after.compositorInteractiveSubmissionCount
                                               - before.compositorInteractiveSubmissionCount)
                                              / elapsed)
                                 : QJsonValue() },
             { "native_render_max_ms", after.maximumInteractiveRenderMilliseconds },
             { "native_gpu_max_ms", after.maximumInteractiveGPUExecutionMilliseconds } };
}
} // namespace

void WindowBehaviorTests::testGestureBursts_data()
{
    QTest::addColumn<QString>("backend");
    for (const auto *name : { "svg", "eps", "qt", "sdr", "hdr" })
        QTest::newRow(name) << QString::fromLatin1(name);
}

static void checkInteractionFrames(MainWindow &window, QVGraphicsView &view, const QString &backend,
                                   QPoint pivot)
{
    const bool native = backend == "sdr" || backend == "hdr";
    const auto state = [&] { return view.nativePresentation().nativeMetalRendererDiagnostics(); };
    const bool paced = qEnvironmentVariableIsSet("FOVELLE_MEASURE_FRAMES");
    std::unique_ptr<PerformanceDisplayProbe> display;
    if (paced) {
        display = std::make_unique<PerformanceDisplayProbe>(
                QRect(view.viewport()->mapToGlobal(QPoint()), view.viewport()->size()));
        QTRY_VERIFY_WITH_TIMEOUT(display->available(), 3000);
        QTest::qWait(350);
    }
    const auto position = [&] {
        return QPoint(view.horizontalScrollBar()->value(), view.verticalScrollBar()->value());
    };
    const QRectF sourceRect(QPointF(), view.getCurrentFileDetails().loadedPixmapSize);
    InteractionPaintCounter counter;
    view.viewport()->installEventFilter(&counter);
    int late = 0;
    int extra = 0;
    for (bool zoom : { false, true }) {
        QVERIFY(sendNativeGesture(&view, Qt::BeginNativeGesture, pivot));
        counter.paints = 0;
        QList<double> inputs;
        QList<double> costs;
        const auto initial = state().compositorGeometryUpdateCount;
        int missed = 0;
        bool correct = true;
        const auto initialPoint = view.mapToScene(pivot);
        const auto step = [&](int index, double time) {
            inputs.append(time);
            const int sign = index % 48 < 24 ? 1 : -1;
            const QPoint delta(6 * sign, 3 * sign);
            const double factor = sign > 0 ? 1.006 : 1.0 / 1.006;
            const auto start = position();
            const auto level = view.getZoomLevel();
            const auto scene = view.mapToScene(pivot);
            const auto generation = state().compositorGeometryUpdateCount;
            QElapsedTimer timer;
            timer.start();
            correct &= zoom ? sendNativeGesture(&view, Qt::ZoomNativeGesture, pivot, factor - 1)
                            : sendNativeGesture(&view, Qt::PanNativeGesture, pivot, 0, delta);
            costs.append(timer.nsecsElapsed() / 1000.);
            const QPointF error = view.viewportTransform().map(scene) - pivot;
            if (zoom) {
                const QPointF drift = view.viewportTransform().map(initialPoint) - pivot;
                correct &= qAbs(drift.x()) <= 0.500001 && qAbs(drift.y()) <= 0.500001;
            }
            correct &= qFuzzyCompare(view.getZoomLevel(), zoom ? level * factor : level);
            correct &= zoom ? qAbs(error.x()) <= 1 && qAbs(error.y()) <= 1
                            : position() == start - delta;
            if (native) {
                const auto after = state();
                missed += after.compositorGeometryUpdateCount != generation + 1
                        || after.submittedImageBounds
                                != view.viewportTransform().mapRect(sourceRect);
            }
        };
        if (paced) {
            QVERIFY(PerformanceDisplayProbe::driveFrames(window.windowHandle()->winId(), 192,
                                                         step));
        } else {
            for (int i = 0; i < 48; ++i)
                step(i, 0);
        }
        QVERIFY(correct);
        late += missed;
        const int motionPaints = counter.paints;
        const auto submitted = state().compositorGeometryUpdateCount;
        QVERIFY(sendNativeGesture(&view, Qt::EndNativeGesture, pivot));
        QVERIFY(view.viewport()->updatesEnabled());
        QTest::qWait(150);
        const auto redundant = int(state().compositorGeometryUpdateCount - submitted);
        extra += redundant;
        if (!native)
            QVERIFY(counter.paints > 0);
        QJsonObject row{ { "backend", backend },
                         { "operation", zoom ? "zoom" : "pan" },
                         { "late", missed },
                         { "motion_paints", motionPaints },
                         { "submissions", qint64(submitted - initial) },
                         { "extra", redundant },
                         { "paints", counter.paints },
                         { "p99_us", vectorPercentile(costs, .99) } };
        if (paced) {
            // Keep movement on both sides of the measurement interval.
            const auto relative = [&](const QList<double> &times) {
                QJsonArray offsets;
                for (double t : times)
                    if (t >= inputs[16] - 1. / 240 && t < inputs[176] - 1. / 240)
                        offsets.append(qRound64((t - inputs[16]) * 1e9));
                return offsets;
            };
            QList<double> repeated, idle, other;
            for (const auto &sample : display->samples()) {
                if (sample.status == PerformanceDisplayProbe::Status::Repeated)
                    repeated.append(sample.time);
                if (sample.status == PerformanceDisplayProbe::Status::Idle)
                    idle.append(sample.time);
                if (sample.status == PerformanceDisplayProbe::Status::Other)
                    other.append(sample.time);
            }
            row.insert("repeated", relative(repeated));
            row.insert("idle", relative(idle));
            row.insert("other", relative(other));
            row.insert("hz", display->maximumFramesPerSecond());
            row.insert("duration_us", qRound64((inputs[176] - inputs[16]) * 1e6));
            row.insert("input_ns", relative(inputs));
            row.insert("capture_ns", relative(display->changedFrameTimes()));
        }
        qInfo().noquote() << "INTERACTION_FRAMES"
                          << QJsonDocument(row).toJson(QJsonDocument::Compact);
    }
    QCOMPARE(late, 0);
    QCOMPARE(extra, 0);
}

static void checkPinchProxy(QVGraphicsView &view, QPoint pivot)
{
    // Missing EndNativeGesture must not leave the Qt proxy suspended.
    QVERIFY(sendNativeGesture(&view, Qt::BeginNativeGesture, pivot));
    QVERIFY(sendNativeGesture(&view, Qt::ZoomNativeGesture, pivot, 0.01));
    QVERIFY(!view.viewport()->updatesEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(view.viewport()->updatesEnabled(), 1000);
    QVERIFY(sendNativeGesture(&view, Qt::EndNativeGesture, pivot));

    // A suspension owned by the window must survive the gesture.
    view.viewport()->setUpdatesEnabled(false);
    QVERIFY(sendNativeGesture(&view, Qt::BeginNativeGesture, pivot));
    QVERIFY(sendNativeGesture(&view, Qt::ZoomNativeGesture, pivot, 0.01));
    QVERIFY(sendNativeGesture(&view, Qt::EndNativeGesture, pivot));
    QVERIFY(!view.viewport()->updatesEnabled());
    view.viewport()->setUpdatesEnabled(true);

    // Image replacement can interrupt a pinch before EndNativeGesture.
    QVERIFY(sendNativeGesture(&view, Qt::BeginNativeGesture, pivot));
    QVERIFY(sendNativeGesture(&view, Qt::ZoomNativeGesture, pivot, 0.01));
    QVERIFY(!view.viewport()->updatesEnabled());
    QImage replacement(320, 240, QImage::Format_RGB32);
    replacement.fill(Qt::green);
    QMimeData data;
    data.setImageData(replacement);
    QVERIFY(view.loadMimeData(&data));
    QVERIFY(view.viewport()->updatesEnabled());
    QVERIFY(sendNativeGesture(&view, Qt::EndNativeGesture, pivot));
}

void WindowBehaviorTests::testDualHDRInteraction_data()
{
    QTest::addColumn<bool>("activateFirst");
    QTest::newRow("dng") << false;
    QTest::newRow("jpeg-reactivated") << true;
}

void WindowBehaviorTests::testDualHDRInteraction()
{
    QFETCH(bool, activateFirst);
    ScopedHDRTestDisplay display;
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "thumbnailhoverenabled", false },
              { "navresetszoom", true },
              { "onetoonepixelsizing", false } });
    MainWindow jpeg, raw;
    const auto open = [](MainWindow &window, const QString &path) {
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.showMaximized();
        QVERIFY(showActiveHDRTestViewport(window));
        window.openFile(path);
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 15000);
        auto *view = window.findChild<QVGraphicsView *>();
        QVERIFY(view && view->getCurrentFileDetails().isNativeHDRLoaded);
        QTRY_COMPARE_WITH_TIMEOUT(view->viewportUpdateMode(), QGraphicsView::NoViewportUpdate,
                                  5000);
    };
    open(jpeg,
         qEnvironmentVariable(
                 "FOVELLE_HDR_JPEG_SAMPLE",
                 QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg")));
    if (QTest::currentTestFailed())
        return;
    open(raw,
         qEnvironmentVariable("FOVELLE_HDR_RAW_SAMPLE",
                              QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/bayer.dng")));
    if (QTest::currentTestFailed())
        return;
    MainWindow &front = activateFirst ? jpeg : raw;
    auto *view = front.findChild<QVGraphicsView *>();
    auto *other = (activateFirst ? raw : jpeg).findChild<QVGraphicsView *>();
    const auto state = [&] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    const auto background = [&] {
        return other->nativePresentation().nativeMetalRendererDiagnostics();
    };
    QVERIFY(showActiveHDRTestViewport(front));
    QTRY_VERIFY_WITH_TIMEOUT(
            state().presentationActiveRequested && !background().presentationActiveRequested, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHDRBlend, 1.0F, 6000);
    QCOMPARE(state().isRaw, !activateFirst);
    QVERIFY(state().usesRGBA16Float && state().presentedHeadroom > 1);
    view->zoomAbsolute(view->getCurrentFileDetails().loadedPixmapSize.width() < 1024 ? 24.0 : 1.0,
                       Qv::CalculateViewportCenterPos);
    for (auto *bar : { view->horizontalScrollBar(), view->verticalScrollBar() })
        bar->setValue((bar->minimum() + bar->maximum()) / 2);
    // Collect measurements even on a baseline that never reaches the fast path.
    const bool ready = QTest::qWaitFor([&] { return state().persistentHDRSurfaceReady; }, 4000);
    QTest::qWait(200);
    const auto before = state();
    const auto otherTransform = other->viewportTransform();
    checkInteractionFrames(front, *view, "hdr", view->viewport()->rect().center());
    QVERIFY(ready);
    QCOMPARE(state().submittedFrameCount, before.submittedFrameCount);
    QCOMPARE(state().geometryGeneration, before.geometryGeneration);
    QCOMPARE(other->viewportTransform(), otherTransform);
    QTRY_VERIFY_WITH_TIMEOUT(background().persistentHDRSurfaceReady, 5000);
    QCOMPARE(background().presentedHDRBlend, 0.0F);
    QCOMPARE(background().layerContentsHeadroom, 1.0F);
    const auto cached = background().compositorGeometryUpdateCount;
    other->zoomRelative(1.5, Qv::CalculateViewportCenterPos);
    QCOMPARE(background().compositorGeometryUpdateCount, cached + 1);
}

void WindowBehaviorTests::testInteractionFrames_data()
{
    testGestureBursts_data();
}

void WindowBehaviorTests::testTrackpadTrajectory_data()
{
    testGestureBursts_data();
}

static void checkTrackpadTrajectory(QVGraphicsView &view)
{
    using namespace TrackpadTrajectory;
    auto *x = view.horizontalScrollBar();
    auto *y = view.verticalScrollBar();
    x->setValue(800);
    y->setValue(480);
    const QPoint pivot(370, 240);
    const auto level = view.getZoomLevel();
    QVERIFY(sendNativeGesture(&view, Qt::BeginNativeGesture, pivot));
    auto result = measure(view, pivot, [&](qreal factor) {
        return sendNativeGesture(&view, Qt::ZoomNativeGesture, pivot, factor - 1);
    });
    QVERIFY(sendNativeGesture(&view, Qt::EndNativeGesture, pivot));
    pan(view, result);
    QVERIFY(result.delivered);
    QVERIFY(result.scaled);
    QVERIFY(result.panPeak <= 0.5);
    QCOMPARE(view.getZoomLevel(), level);
    QVERIFY(result.peak <= 0.500001);
    QVERIFY(QLineF(QPointF(), result.returnError).length() < 0.000001);
    QCOMPARE(result.pan, QPoint(96, 160));

    const auto start = position(view);
    QVERIFY(scroll(view, { }, { }, Qt::ScrollBegin));
    for (int i = 0; i < 32; ++i)
        QVERIFY(scroll(view, { 0, 2 }, { 1, 5 }, Qt::ScrollMomentum));
    QCOMPARE(position(view), start - QPoint(16, 80));
    QVERIFY(scroll(view, { 2, -3 }, { 120, 9 }, Qt::ScrollUpdate));
    QVERIFY(scroll(view, { }, { }, Qt::ScrollEnd));
    QCOMPARE(position(view), start - QPoint(18, 77));

    // A manual displacement and a changed focal point both start new trajectories.
    QVERIFY(sendNativeGesture(&view, Qt::BeginNativeGesture, pivot));
    QVERIFY(sendNativeGesture(&view, Qt::ZoomNativeGesture, pivot, 0.0003));
    x->setValue(x->value() + 17);
    for (const QPoint anchor : { pivot, pivot + QPoint(31, -23) }) {
        const auto next = measure(view, anchor, [&](qreal factor) {
            return sendNativeGesture(&view, Qt::ZoomNativeGesture, anchor, factor - 1);
        });
        QVERIFY(next.delivered && next.scaled);
        QVERIFY(next.peak <= 0.500001);
    }
    QVERIFY(sendNativeGesture(&view, Qt::EndNativeGesture, pivot));
}

enum class GestureCase { Burst, Frames, Trajectory, Start };

static void runGestureCase(const QString &backend, GestureCase mode)
{
    const bool frames = mode == GestureCase::Frames || mode == GestureCase::Start;
    ScopedHDRTestDisplay display;
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "thumbnailhoverenabled", false },
              { "navresetszoom", true },
              { "onetoonepixelsizing", false },
              { "titlebarhidden", false } });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const bool vector = backend == "svg" || backend == "eps";
    const bool native = backend == "sdr" || backend == "hdr";
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 560);
    QVERIFY(showActiveHDRTestViewport(window));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QImage pattern;
    if (frames && (backend == "qt" || backend == "sdr")) {
        pattern = QImage(2400, 1600, QImage::Format_RGB32);
        for (int y = 0; y < pattern.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(pattern.scanLine(y));
            for (int x = 0; x < pattern.width(); ++x)
                row[x] = qRgb((x * 3 + y) % 256, (y * 7 + x) % 256, (x ^ y) % 256);
        }
    }
    if (backend == "qt") {
        // Even Qt-decoded XPM files are promoted to native SDR by QVImageLoader.
        if (pattern.isNull()) {
            pattern = QImage(2400, 1600, QImage::Format_RGB32);
            pattern.fill(Qt::darkBlue);
        }
        QMimeData data;
        data.setImageData(pattern);
        QVERIFY(view->loadMimeData(&data));
    } else {
        const QString png = directory.filePath("motion.png");
        if (!pattern.isNull())
            QVERIFY(pattern.save(png));
        const QString path = vector ? writePerformanceVector(directory, backend == "eps")
                : backend == "hdr"
                ? QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg")
                : frames ? png
                         : createTestImage(directory, backend, Qt::darkBlue, QSize(3600, 2400));
        QVERIFY(!path.isEmpty());
        window.openFile(path);
    }
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 10000);
    const auto &details = view->getCurrentFileDetails();
    QCOMPARE(details.isVectorLoaded, vector);
    QCOMPARE(details.isNativeSDRLoaded, backend == "sdr");
    QCOMPARE(details.isNativeHDRLoaded, backend == "hdr");
    const auto state = [&] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    if (native) {
        QTRY_COMPARE_WITH_TIMEOUT(view->viewportUpdateMode(), QGraphicsView::NoViewportUpdate,
                                  5000);
        QVERIFY(state().firstFramePresented);
        QCOMPARE(state().sdrImageActive, backend == "sdr");
        if (backend == "hdr")
            QVERIFY(state().hasGainMap && state().usesRGBA16Float);
    }

    view->zoomAbsolute(backend == "hdr" ? 12.0 : 1.25, Qv::CalculateViewportCenterPos);
    auto *x = view->horizontalScrollBar();
    auto *y = view->verticalScrollBar();
    for (auto *bar : { x, y }) {
        QVERIFY(bar->maximum() - bar->minimum() > 500);
        bar->setValue((bar->minimum() + bar->maximum()) / 2);
    }
    if (mode == GestureCase::Start) {
        if (native)
            QTRY_VERIFY_WITH_TIMEOUT(backend == "hdr" ? state().persistentHDRSurfaceReady
                                                      : state().usesPersistentSDRTileSurface,
                                     5000);
        const auto level = view->getZoomLevel();
        const QRectF source(QPointF(), details.loadedPixmapSize);
        const auto itemBounds = [&] {
            return view->viewportTransform().mapRect(
                    view->scene()->items().first()->sceneBoundingRect());
        };
        const auto bounds = [&] { return native ? state().submittedImageBounds : itemBounds(); };
        if (native)
            QTRY_COMPARE_WITH_TIMEOUT(bounds(), itemBounds(), 1000);
        auto *port = view->viewport();
        const auto origin = view->viewportTransform().mapRect(source).topLeft();
        const auto generation = state().compositorGeometryUpdateCount;
        QVERIFY(!sendScrollSample(port, { 1, 1 }, Qt::NoScrollPhase));
        QVERIFY(!sendScrollSample(port, { 1, 1 }, Qt::ScrollBegin, false, false, false));
        QVERIFY(!sendScrollSample(x, { 1, 1 }, Qt::ScrollBegin));
        InteractionPaintCounter deliveries;
        port->installEventFilter(&deliveries);
        const QPointF step(.4, -.1);
        for (int i = 1; i <= 6; ++i) {
            QVERIFY(sendScrollSample(port, step, i == 1 ? Qt::ScrollBegin : Qt::ScrollUpdate,
                                     true));
            QCOMPARE(itemBounds().topLeft(), origin + step.transposed() * i);
            if (native)
                QCOMPARE(state().compositorGeometryUpdateCount, generation);
        }
        QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd, true));
        QTRY_COMPARE_WITH_TIMEOUT(bounds().topLeft(), origin + step.transposed() * 6, 500);
        if (native)
            QCOMPARE(state().compositorGeometryUpdateCount, generation + 1);
        QVERIFY(sendScrollSample(port, -step * 6, Qt::ScrollMomentum));
        QCOMPARE(itemBounds().topLeft(), origin);
        QVERIFY(sendScrollSample(port, { 9, 3 }, Qt::ScrollEnd, false, true));
        QTRY_COMPARE_WITH_TIMEOUT(bounds().topLeft(), origin, 500);
        if (native)
            QCOMPARE(state().compositorGeometryUpdateCount, generation + 2);
        QCOMPARE(view->getZoomLevel(), level);
        // Allow the delayed constraint and vector refinement to run with a
        // non-integral final position, then reverse it on the next gesture.
        const QPointF tail(.25, -.25);
        QVERIFY(sendScrollSample(port, tail, Qt::ScrollBegin));
        QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
        QTest::qWait(550);
        QCOMPARE(bounds().topLeft(), origin + tail);
        QVERIFY(sendScrollSample(port, -tail, Qt::ScrollBegin));
        QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
        QTRY_COMPARE_WITH_TIMEOUT(bounds().topLeft(), origin, 500);
        QCOMPARE(deliveries.wheels, 0);
        if (native) {
            QTRY_VERIFY_WITH_TIMEOUT(!state().panClockRunning, 500);
            QVERIFY(!state().panFramePending);
            QCOMPARE(state().compositorGeometryUpdateCount, generation + 4);

            // A momentum packet pushing against the same edge has no
            // effect. It must not take ownership of the queued finger move.
            const auto requests = state().panFrameRequests;
            const QPointF outward(-50000, -50000);
            QVERIFY(sendScrollSample(port, outward, Qt::ScrollBegin));
            QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
            QVERIFY(sendBoundary(port, ScrollBoundary::MomentumBegin, outward));
            QVERIFY(sendBoundary(port, ScrollBoundary::MomentumEnd));
            QCOMPARE(state().panFrameRequests, requests + 1);
            QTRY_VERIFY_WITH_TIMEOUT(!state().panFramePending, 500);
            QCOMPARE(state().panMomentumPhase, 0);
            QCOMPARE(state().compositorGeometryUpdateCount, generation + 5);
            const auto back = origin - bounds().topLeft();
            QVERIFY(sendScrollSample(port, back, Qt::ScrollBegin));
            QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
            QTRY_COMPARE_WITH_TIMEOUT(bounds().topLeft(), origin, 500);
        }
        if (backend == "sdr") {
            QCOMPARE(state().presentedFrameCount, 0ULL);
            QCOMPARE(state().submittedFrameCount, 0ULL);
        }
        const auto submitted = [&] {
            return view->getZoomLevel() == level && (!native || bounds() == itemBounds());
        };
        QVERIFY(TrackpadStart::run(*view, backend, submitted));
        if (native) {
            // The host may resume the test after the entire 100 ms handoff.
            // Observe the first actual pause, including a premature pause
            // followed by a wake, instead of inferring its time from a poll.
            const auto *clock = window.findChild<CocoaPanClock *>(Qt::FindDirectChildrenOnly);
            QVERIFY(clock);
            QElapsedTimer gap;
            qint64 parkedAt = -1;
            QObject observer;
            QObject::connect(clock, &CocoaPanClock::parked, &observer, [&] {
                if (parkedAt < 0)
                    parkedAt = gap.elapsed();
            });
            const auto startGap = [&] {
                parkedAt = -1;
                gap.start();
            };
            const auto stayedWarm = [&](int ms) {
                qInfo() << "PAN_HANDOFF" << ms << gap.elapsed() << parkedAt
                        << clock->watchdogInterval();
                return parkedAt < 0 ? clock->running() : parkedAt >= ms;
            };
            const auto start = bounds();
            const auto writes = state().compositorGeometryUpdateCount;
            startGap();
            QVERIFY(sendBoundary(port, ScrollBoundary::MayBegin));
            QVERIFY(clock->running());
            QCOMPARE(clock->watchdogInterval(), 100);
            TrackpadStart::dispatchFor(70);
            QVERIFY(stayedWarm(70));
            QCOMPARE(state().compositorGeometryUpdateCount, writes);
            startGap();
            QVERIFY(sendScrollSample(port, tail * 8, Qt::ScrollBegin));
            QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
            QCOMPARE(clock->watchdogInterval(), 50);
            TrackpadStart::dispatchFor(75);
            QTRY_VERIFY_WITH_TIMEOUT(!state().panFramePending, 500);
            QVERIFY(stayedWarm(75));
            QCOMPARE(bounds(), start.translated(tail * 8));
            QCOMPARE(state().compositorGeometryUpdateCount, writes + 1);
            startGap();
            QVERIFY(sendBoundary(port, ScrollBoundary::MomentumBegin, tail * 4));
            QCOMPARE(itemBounds(), start.translated(tail * 12));
            QVERIFY(state().panFramePending);
            QCOMPARE(clock->watchdogInterval(), 50);
            TrackpadStart::dispatchFor(65);
            QTRY_VERIFY_WITH_TIMEOUT(!state().panFramePending, 500);
            QVERIFY(stayedWarm(65));
            QCOMPARE(bounds(), start.translated(tail * 12));
            QCOMPARE(state().compositorGeometryUpdateCount, writes + 2);
            QVERIFY(sendScrollSample(port, tail * 2, Qt::ScrollMomentum));
            QVERIFY(sendBoundary(port, ScrollBoundary::MomentumEnd, tail));
            QTRY_VERIFY_WITH_TIMEOUT(!state().panClockRunning, 500);
            QVERIFY(!state().panFramePending);
            QCOMPARE(bounds(), start.translated(tail * 15));
            QCOMPARE(state().compositorGeometryUpdateCount, writes + 3);

            // Simulate a stalled main loop crossing the pending timeout.
            // Draining the last move must preserve the remaining handoff time.
            const auto beforeStall = state();
            startGap();
            QVERIFY(sendScrollSample(port, -tail, Qt::ScrollBegin));
            QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
            QCOMPARE(clock->watchdogInterval(), 50);
            QTest::qSleep(60);
            TrackpadStart::dispatchFor(15);
            QTRY_VERIFY_WITH_TIMEOUT(!state().panFramePending, 500);
            QVERIFY(stayedWarm(75));
            QVERIFY(clock->watchdogInterval() <= 40);
            QCOMPARE(bounds(), beforeStall.submittedImageBounds.translated(-tail));
            QTRY_VERIFY_WITH_TIMEOUT(!state().panClockRunning, 500);
            QVERIFY(parkedAt >= 99);
            QCOMPARE(state().compositorGeometryUpdateCount,
                     beforeStall.compositorGeometryUpdateCount + 1);

            // A zoom supersedes queued pan geometry, even if no tick has fired.
            const auto lastPanWrite = state().panWrite;
            QVERIFY(sendScrollSample(port, tail, Qt::ScrollBegin));
            QVERIFY(state().panFramePending);
            view->zoomAbsolute(level * 1.125, Qv::CalculateViewportCenterPos);
            QVERIFY(!state().panFramePending);
            const auto zoomed = bounds();
            QCOMPARE(zoomed, itemBounds());
            QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
            QTRY_VERIFY_WITH_TIMEOUT(!state().panClockRunning, 500);
            QCOMPARE(bounds(), zoomed);
            QCOMPARE(state().panWrite, lastPanWrite);

            // Hiding the window can suppress the very next display tick.
            QVERIFY(sendScrollSample(port, -tail, Qt::ScrollBegin));
            QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
            QVERIFY(state().panFramePending);
            const auto last = itemBounds();
            QVERIFY(last != zoomed);
            window.hide();
            QTRY_VERIFY_WITH_TIMEOUT(!state().panFramePending && !state().panClockRunning, 500);
            QCOMPARE(bounds(), last);
        }
        return;
    }
    if (mode == GestureCase::Trajectory)
        return checkTrackpadTrajectory(*view);
    const QPoint pivot = view->viewport()->rect().center() + QPoint(43, -27);
    // Exercise the gesture boundary before measuring subsequent interactions.
    QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, pivot));
    QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, pivot, 0, QPointF(2, 3)));
    QVERIFY(sendNativeGesture(view, Qt::ZoomNativeGesture, pivot, 0.01));
    QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, pivot));
    QTest::qWait(150);
    if (frames) {
        if (native)
            QTRY_VERIFY_WITH_TIMEOUT(backend == "hdr" ? state().persistentHDRSurfaceReady
                                                      : state().usesPersistentSDRTileSurface,
                                     5000);
        checkInteractionFrames(window, *view, backend, pivot);
        if (native && !QTest::currentTestFailed())
            checkPinchProxy(*view, pivot);
        return;
    }
    InteractionPaintCounter counter;
    view->viewport()->installEventFilter(&counter);
    const auto idle =
            native ? QGraphicsView::NoViewportUpdate : QGraphicsView::MinimalViewportUpdate;
    bool correctMode = view->viewportUpdateMode() == idle;
    for (bool zoom : { false, true }) {
        const auto before = state();
        counter.paints = 0;
        QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, pivot));
        QVector<double> samples;
        constexpr int groups = 24;
        constexpr int steps = 32;
        samples.reserve(groups * steps);
        for (int group = 0; group < groups; ++group) {
            const int sign = group % 2 ? -1 : 1;
            const double factor = sign > 0 ? 1.003 : 1.0 / 1.003;
            const QPoint shift(sign * 2, sign);
            for (int step = 0; step < steps; ++step) {
                const QPoint position(x->value(), y->value());
                const double level = view->getZoomLevel();
                const QPointF source = view->mapToScene(pivot);
                QElapsedTimer timer;
                timer.start();
                const bool delivered = zoom
                        ? sendNativeGesture(view, Qt::ZoomNativeGesture, pivot, factor - 1)
                        : sendNativeGesture(view, Qt::PanNativeGesture, pivot, 0, shift);
                samples.append(timer.nsecsElapsed() / 1000.0);
                QVERIFY(delivered);
                if (zoom) {
                    QCOMPARE(view->getZoomLevel(), level * factor);
                    const QPointF error = view->viewportTransform().map(source) - pivot;
                    QVERIFY(qAbs(error.x()) <= 1 && qAbs(error.y()) <= 1);
                } else {
                    QCOMPARE(view->getZoomLevel(), level);
                    QCOMPARE(QPoint(x->value(), y->value()), position - shift);
                }
            }
            if (vector)
                QCOMPARE(view->viewportUpdateMode(), QGraphicsView::FullViewportUpdate);
            QTest::qWait(6);
        }
        QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, pivot));
        correctMode &= view->viewportUpdateMode() == idle;
        QTest::qWait(60);
        const auto after = state();
        const auto submissions =
                after.compositorGeometryUpdateCount - before.compositorGeometryUpdateCount;
        const auto frames = after.presentedFrameCount - before.presentedFrameCount;
        const auto untimed = after.zeroPresentedTimeCount - before.zeroPresentedTimeCount;
        const QJsonObject metrics{ { "backend", backend },
                                   { "operation", zoom ? "zoom" : "pan" },
                                   { "samples", samples.size() },
                                   { "median_us", vectorPercentile(samples, .5) },
                                   { "p95_us", vectorPercentile(samples, .95) },
                                   { "paints", counter.paints },
                                   { "geometry", qint64(submissions) },
                                   { "untimed_callbacks", qint64(untimed) },
                                   { "frames", qint64(frames) } };
        qInfo().noquote() << "GESTURE_BURST"
                          << QJsonDocument(metrics).toJson(QJsonDocument::Compact);
        if (native)
            QVERIFY(submissions || drawableAdvanced(before, after));
        else
            QVERIFY(counter.paints > 0);
    }
    QVERIFY2(correctMode, "Gesture completion changed the backend's idle update mode");
    if (vector) {
        // Scrollbar input has no explicit end event. Its idle timeout must still work.
        x->setValue(x->value() + 1);
        QTest::qWait(30);
        x->setValue(x->value() + 1);
        QTest::qWait(25);
        QCOMPARE(view->viewportUpdateMode(), QGraphicsView::FullViewportUpdate);
        QTRY_COMPARE(view->viewportUpdateMode(), QGraphicsView::MinimalViewportUpdate);
    }
}

void WindowBehaviorTests::testGestureBursts()
{
    QFETCH(QString, backend);
    runGestureCase(backend, GestureCase::Burst);
}

void WindowBehaviorTests::testInteractionFrames()
{
    QFETCH(QString, backend);
    runGestureCase(backend, GestureCase::Frames);
}

void WindowBehaviorTests::testTrackpadStart_data()
{
    testGestureBursts_data();
}

void WindowBehaviorTests::testTrackpadStart()
{
    QFETCH(QString, backend);
    runGestureCase(backend, GestureCase::Start);
}

void WindowBehaviorTests::testQtPanLifecycle()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "loopfoldersenabled", false },
              { "thumbnailhoverenabled", false } });
    QTemporaryDir directory;
    const auto svg = createSVGVectorImage(directory, "01-vector");
    const auto neighbor = createTestImage(directory, "02-neighbor", Qt::green);
    QVERIFY(!svg.isEmpty() && !neighbor.isEmpty());
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 560);
    QVERIFY(showActiveHDRTestViewport(window));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    auto *loader = view->findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy starts(loader, &QVImageLoader::loadStarted);
    const auto state = [&] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    const auto preloaded = [&] { return starts.contains({ neighbor, 1 }); };
    window.openFile(svg);
    QTRY_VERIFY(view->getCurrentFileDetails().isVectorLoaded);
    view->zoomAbsolute(48, Qv::CalculateViewportCenterPos);
    view->centerImage();
    auto *port = view->viewport();
    const auto origin = [&] {
        return view->viewportTransform()
                .mapRect(view->scene()->items().first()->sceneBoundingRect())
                .topLeft();
    };
    const auto initial = origin();
    const QPointF step(1.25, -.5);
    // Pan beyond the cold-open grace period. The model must respond to
    // every input, including fractional changes, before any paint occurs.
    for (int i = 0; i < 24; ++i) {
        QVERIFY(sendScrollSample(port, step, i ? Qt::ScrollUpdate : Qt::ScrollBegin));
        QCOMPARE(origin(), initial + (i + 1) * step);
        QCOMPARE(view->viewportUpdateMode(), QGraphicsView::NoViewportUpdate);
        QVERIFY(!preloaded());
        QTest::qWait(50);
    }
    QVERIFY(sendScrollSample(port, step, Qt::ScrollUpdate));
    QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
    QVERIFY(sendBoundary(port, ScrollBoundary::MomentumBegin, step * 4));
    QCOMPARE(origin(), initial + 29 * step);
    QVERIFY(state().panFramePending);
    view->zoomAbsolute(50, Qv::CalculateViewportCenterPos);
    QVERIFY(!state().panFramePending);
    const auto zoomed = origin();
    QVERIFY(sendBoundary(port, ScrollBoundary::MomentumEnd));
    QTRY_VERIFY(!state().panClockRunning);
    QTRY_COMPARE(view->viewportUpdateMode(), QGraphicsView::MinimalViewportUpdate);
    QCOMPARE(origin(), zoomed);
    QTRY_VERIFY(preloaded());
    QVERIFY(sendScrollSample(port, -step, Qt::ScrollBegin));
    QVERIFY(sendScrollSample(port, { }, Qt::ScrollEnd));
    view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->minimum());
    QVERIFY(!state().panFramePending);
    QTRY_VERIFY(!state().panClockRunning);
    QTRY_COMPARE(view->viewportUpdateMode(), QGraphicsView::MinimalViewportUpdate);
    QCOMPARE(view->horizontalScrollBar()->value(), view->horizontalScrollBar()->minimum());
}

void WindowBehaviorTests::testTrackpadTrajectory()
{
    QFETCH(QString, backend);
    runGestureCase(backend, GestureCase::Trajectory);
}

namespace {
using Probe = PerformanceDisplayProbe;

QJsonObject trackpadIntervals(const QList<double> &times, const QList<Probe::Tick> &ticks,
                              double fallback, const QList<Probe::Sample> &samples = { },
                              const QList<double> &refreshPeriods = { })
{
    QList<double> intervals;
    QJsonArray gaps;
    int catchUps = 0;
    int tick = 0;
    for (int i = 1; i < times.size(); ++i) {
        const double start = times[i - 1];
        while (tick + 1 < ticks.size() && ticks[tick + 1].input <= start)
            ++tick;
        const double period = ticks[tick].period > 0 ? ticks[tick].period : fallback;
        const double elapsed = times[i] - start;
        intervals.append(elapsed * 1000);
        // Keep the original threshold. On a stable display also reject a
        // missed refresh just below it and the following short catch-up.
        const double refresh = refreshPeriods.value(i - 1);
        const int expected = refresh > 0 ? qRound(period / refresh) : 0;
        const int actual = refresh > 0 ? qRound(elapsed / refresh) : 0;
        if (elapsed <= 1.5 * period && (!expected || actual == expected))
            continue;
        QJsonObject gap{ { "index", i },
                         { "ms", elapsed * 1000 },
                         { "period_ms", period * 1000 },
                         { "tick", tick },
                         { "start", start } };
        gap.insert("expected_refreshes", expected);
        gap.insert("actual_refreshes", actual);
        if (actual < expected)
            ++catchUps;
        if (!samples.isEmpty()) {
            int repeats = 0, idle = 0, other = 0;
            for (const auto &sample : samples) {
                if (sample.time <= start || sample.time >= times[i])
                    continue;
                repeats += sample.status == Probe::Status::Repeated;
                idle += sample.status == Probe::Status::Idle;
                other += sample.status == Probe::Status::Other;
            }
            gap.insert("repeated", repeats);
            gap.insert("idle", idle);
            gap.insert("other", other);
            gap.insert("no_sample", repeats + idle + other == 0);
            if (refresh > 0)
                gap.insert("missing_samples", qMax(0, actual - 1 - repeats - idle - other));
        }
        gaps.append(gap);
    }
    QJsonObject result{ { "intervals", intervals.size() },
                        { "long_gaps", gaps.size() - catchUps },
                        { "catch_ups", catchUps },
                        { "gaps", gaps } };
    if (!intervals.isEmpty()) {
        result.insert("p50_ms", vectorPercentile(intervals, .5));
        result.insert("p95_ms", vectorPercentile(intervals, .95));
        result.insert("max_ms", vectorPercentile(intervals, 1));
    }
    return result;
}
} // namespace

void WindowBehaviorTests::testTrackpadEvidence()
{
    const double refresh = 1. / 120;
    const QList<Probe::Tick> sparse{ { 0, 2 * refresh, 2 * refresh, .001 } };
    for (double dt : { .024999917, .025, .025000083 }) {
        const auto result = trackpadIntervals({ 0, dt, dt + refresh, dt + 3 * refresh }, sparse,
                                              2 * refresh, { }, { refresh, refresh, refresh });
        QCOMPARE(result["long_gaps"].toInt(), 1);
        QCOMPARE(result["catch_ups"].toInt(), 1);
        const auto gaps = result["gaps"].toArray();
        QCOMPARE(gaps.at(0).toObject()["actual_refreshes"].toInt(), 3);
        QCOMPARE(gaps.at(1).toObject()["actual_refreshes"].toInt(), 1);
    }
    const QList<Probe::Tick> ticks{ { 0, .008, .008, .001 }, { .016, .016, .032, .017 } };
    const QList<double> changes{ 0, .016, .032 };
    for (auto kind : { Probe::Status::Repeated, Probe::Status::Idle, Probe::Status::Changed }) {
        QList<Probe::Sample> samples{ { .016, Probe::Status::Changed } };
        if (kind != Probe::Status::Changed)
            samples.prepend(Probe::Sample{ .008, kind });
        const auto result = trackpadIntervals(changes, ticks, .008, samples);
        QCOMPARE(result["long_gaps"].toInt(), 1);
        const auto gap = result["gaps"].toArray().first().toObject();
        QCOMPARE(gap["index"].toInt(), 1);
        QCOMPARE(gap["no_sample"].toBool(), kind == Probe::Status::Changed);
        QCOMPARE(gap["repeated"].toInt(), int(kind == Probe::Status::Repeated));
        QCOMPARE(gap["idle"].toInt(), int(kind == Probe::Status::Idle));
    }
}

void WindowBehaviorTests::testTrackpadPan_data()
{
    QTest::addColumn<bool>("hdr");
    QTest::newRow("sdr") << false;
    QTest::newRow("hdr") << true;
}

void WindowBehaviorTests::testTrackpadPan()
{
    QFETCH(bool, hdr);
    ScopedHDRTestDisplay display;
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "navresetszoom", true },
              { "onetoonepixelsizing", false } });
    QTemporaryDir directory;
    QString path = QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg");
    if (!hdr) {
        path = directory.filePath("pattern.png");
        QImage pattern(4096, 2304, QImage::Format_RGB32);
        for (int y = 0; y < pattern.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(pattern.scanLine(y));
            for (int x = 0; x < pattern.width(); ++x)
                row[x] = qRgb((x * 3 + y) % 256, (y * 7 + x) % 256, (x ^ y) % 256);
        }
        QVERIFY(pattern.save(path));
    }

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(960, 690);
    QVERIFY(showActiveHDRTestViewport(window));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    const auto state = [&] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 10000);
    QCOMPARE(view->getCurrentFileDetails().isNativeHDRLoaded, hdr);
    QCOMPARE(view->getCurrentFileDetails().isNativeSDRLoaded, !hdr);
    QTRY_COMPARE_WITH_TIMEOUT(view->viewportUpdateMode(), QGraphicsView::NoViewportUpdate, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(
            hdr ? state().persistentHDRSurfaceReady : state().usesPersistentSDRTileSurface, 5000);
    const double zoom = hdr ? 32.0 : 2.0;
    view->zoomAbsolute(zoom, Qv::CalculateViewportCenterPos);
    auto *x = view->horizontalScrollBar();
    auto *y = view->verticalScrollBar();
    for (auto *bar : { x, y })
        bar->setValue((bar->minimum() + bar->maximum()) / 2);
    QTest::qWait(120);

    const auto position = [&] { return QPoint(x->value(), y->value()); };
    const auto pivot = view->viewport()->rect().center();
    const auto global = view->viewport()->mapToGlobal(pivot);
    const auto wheel = [&](Qt::ScrollPhase phase, QPoint delta,
                           Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QWheelEvent event(pivot, global, delta, delta * 2, Qt::NoButton, modifiers, phase, false,
                          Qt::MouseEventSynthesizedBySystem);
        return QCoreApplication::sendEvent(view->viewport(), &event) && event.isAccepted();
    };

    // Opt in to real display ticks and screen sampling only for local measurements.
    const bool paced = qEnvironmentVariableIsSet("FOVELLE_TRACKPAD_PACING");
    std::unique_ptr<PerformanceDisplayProbe> probe;
    if (paced) {
        probe = std::make_unique<PerformanceDisplayProbe>(
                QRect(view->viewport()->mapToGlobal(QPoint()), view->viewport()->size()));
        QTest::qWait(600);
    }
    InteractionPaintCounter counter;
    view->viewport()->installEventFilter(&counter);
    const bool fractional = qgetenv("FOVELLE_TRACKPAD_PACING").startsWith("native");
    const auto gesture = qgetenv("FOVELLE_PAN_GESTURE");
    const bool handoff = fractional && gesture == "handoff";
    const bool decelerate = handoff
            || (fractional
                && (gesture == "cold" || gesture == "warm" || gesture == "earlyDeadline"));
    const int steps = paced ? 108 : 24;
    const auto initial = state();
    const auto origin = initial.submittedImageBounds;
    QPointF displacement;
    int late[2] = { };
    QList<double> inputs[2];
    QList<Probe::Tick> ticks;
    QList<double> dispatchMs;
    QList<double> refreshPeriods;
    QList<double> switches;
    QJsonArray decisions;
    QJsonArray writes;
    bool inputsMatch = true;
    refreshPeriods.reserve(steps * 2);
    const auto recordWrite = [&](const auto &state) {
        const auto &tick = ticks.at(writes.size());
        inputsMatch &= state.panArrival >= tick.input && state.panArrival <= tick.finished
                && bool(state.panMomentumPhase) == (writes.size() >= steps);
        if (handoff && (writes.size() == steps - 1 || writes.size() == steps))
            inputsMatch &= state.panBatchEnded;
        refreshPeriods.append(state.panPeriod);
        switches.append(state.panSwitch);
        decisions.append(QJsonArray{ state.panArrival, state.panMomentumPhase, state.panBatchEnded,
                                     state.panSwitch > state.panTarget + state.panPeriod });
        writes.append(QJsonArray{ state.panTarget, state.panPeriod, state.panSwitch, state.panWrite,
                                  state.submittedImageBounds.x(), state.submittedImageBounds.y() });
    };
    bool moved = true;
    bool boundsMatch = true;
    const auto sourceRect = QRectF(QPointF(), view->getCurrentFileDetails().loadedPixmapSize);
    const auto input = [&](int i, double time) {
        const int phase = i >= steps;
        inputs[phase].append(time);
        const int speed = phase ? 18 - (i - steps) * 18 / steps : 18;
        const QPoint delta(-speed, -qMax(1, speed / 3));
        const auto start = position();
        const auto before = state();
        if (fractional && i > 0) {
            recordWrite(before);
            late[phase] += before.compositorGeometryUpdateCount
                    != initial.compositorGeometryUpdateCount + i;
            boundsMatch &= before.submittedImageBounds == origin.translated(displacement);
        }
        const auto stage = phase ? Qt::ScrollMomentum : Qt::ScrollUpdate;
        QElapsedTimer timer;
        timer.start();
        if (fractional) {
            QPointF precise = phase ? QPointF(-.5, .25) : QPointF(-.25, -.5);
            // Revisit the same nine positions so a captured frame hash
            // identifies the first visible step back after each reversal.
            if (!phase && gesture == "reverse")
                precise = QPointF((i / 9) % 2 ? 4 : -4, 0);
            if (decelerate) {
                // Binary fractions keep the reference displacement exact through the tail.
                const int units = phase ? 1 + (2 * steps - 1 - i) / 12 : 9;
                precise = QPointF(-units / 8., -units / 16.);
            }
            if (decelerate && i == steps) {
                moved &= sendScrollSample(view->viewport(), { }, Qt::ScrollEnd);
                moved &= sendBoundary(view->viewport(), ScrollBoundary::MomentumBegin, precise);
            } else {
                moved &= sendScrollSample(view->viewport(), precise,
                                          decelerate && !i ? Qt::ScrollBegin : stage);
            }
            displacement += precise;
        } else {
            moved &= wheel(stage, delta);
            moved &= position() == start - delta;
        }
        dispatchMs.append(timer.nsecsElapsed() / 1e6);
        moved &= view->getZoomLevel() == zoom;
        const auto after = state();
        if (fractional) {
            moved &= after.panFramePending && after.panFrameRequests == before.panFrameRequests + 1;
            boundsMatch &= view->viewportTransform().mapRect(
                                   view->scene()->items().first()->sceneBoundingRect())
                    == origin.translated(displacement);
        } else {
            late[phase] +=
                    after.compositorGeometryUpdateCount != before.compositorGeometryUpdateCount + 1;
            boundsMatch &=
                    after.submittedImageBounds == view->viewportTransform().mapRect(sourceRect);
        }
    };
    if (decelerate) {
        if (gesture == "warm") {
            QVERIFY(sendBoundary(view->viewport(), ScrollBoundary::MayBegin));
            // Keep dispatching display callbacks throughout the touch-down gap.
            QEventLoop warmup;
            QTimer::singleShot(65, Qt::PreciseTimer, &warmup, &QEventLoop::quit);
            warmup.exec();
            // The pane only acquires its clock on the first nonzero move.
            const auto *clock = window.findChild<CocoaPanClock *>(Qt::FindDirectChildrenOnly);
            QVERIFY(clock && clock->running());
        }
    } else if (fractional)
        QVERIFY(sendScrollSample(view->viewport(), { }, Qt::ScrollBegin));
    else
        QVERIFY(wheel(Qt::ScrollBegin, { }));
    if (paced) {
        QVERIFY(PerformanceDisplayProbe::driveFrames(window.windowHandle()->winId(), steps * 2,
                                                     input, &ticks));
    } else {
        for (int i = 0; i < steps * 2; ++i)
            input(i, 0);
    }
    const auto finalPosition = position();
    const auto submitted = initial.compositorGeometryUpdateCount + 2 * steps;
    if (decelerate)
        QVERIFY(sendBoundary(view->viewport(), ScrollBoundary::MomentumEnd));
    else if (fractional)
        QVERIFY(sendScrollSample(view->viewport(), { }, Qt::ScrollEnd));
    else
        QVERIFY(wheel(Qt::ScrollEnd, { }));
    QTest::qWait(120);
    QCOMPARE(position(), finalPosition);
    const auto settled = state();
    if (fractional)
        boundsMatch &= settled.submittedImageBounds == origin.translated(displacement);
    QJsonObject metrics{
        { "hdr", hdr },
        { "steps_per_phase", steps },
        { "pan_requests", qint64(settled.panFrameRequests - initial.panFrameRequests) },
        { "geometry_writes",
          qint64(settled.compositorGeometryUpdateCount - initial.compositorGeometryUpdateCount) },
        { "clock_running", settled.panClockRunning },
        { "bounds_match", boundsMatch },
        { "late_update", late[0] },
        { "late_momentum", late[1] },
        { "paints", counter.paints },
        { "extra_submissions", qint64(settled.compositorGeometryUpdateCount - submitted) }
    };
    bool continuous = true;
    if (paced) {
        QCOMPARE(ticks.size(), steps * 2);
        const auto samples = probe->samples();
        QList<double> times;
        int missingTime = 0;
        for (const auto &sample : samples) {
            if (sample.time <= 0)
                ++missingTime;
            else if (sample.status == Probe::Status::Changed)
                times.append(sample.time);
        }
        metrics.insert("untimed_samples", missingTime);
        metrics.insert("dispatch_p50_ms", vectorPercentile(dispatchMs, .5));
        metrics.insert("dispatch_p95_ms", vectorPercentile(dispatchMs, .95));
        metrics.insert("dispatch_p99_ms", vectorPercentile(dispatchMs, .99));
        QList<double> periods;
        QList<double> offsets;
        QJsonArray lateTicks;
        for (int i = 0; i < ticks.size(); ++i) {
            const auto &tick = ticks.at(i);
            if (tick.period <= 0)
                continue;
            periods.append(tick.period * 1000);
            const double offset = (tick.input - tick.target + tick.period) * 1000;
            offsets.append(offset);
            if (tick.finished > tick.target)
                lateTicks.append(
                        QJsonObject{ { "index", i },
                                     { "offset_ms", offset },
                                     { "finish_ms", (tick.finished - tick.target) * 1000 } });
        }
        metrics.insert("past_target", lateTicks.size());
        metrics.insert("late_ticks", lateTicks);
        if (!offsets.isEmpty())
            metrics.insert("phase_p50_ms", vectorPercentile(offsets, .5));
        if (!periods.isEmpty())
            metrics.insert("period_p50_ms", vectorPercentile(periods, .5));
        const double hz = qgetenv("FOVELLE_TRACKPAD_PACING") == "native60"
                ? 60
                : settled.displayMaximumFramesPerSecond;
        metrics.insert("display_hz", settled.displayMaximumFramesPerSecond);
        metrics.insert("driver_hz", hz);
        metrics.insert("phase_ms",
                       qBound(0, qEnvironmentVariableIntValue("FOVELLE_PAN_PHASE_MS"), 8));
        // Include the update/momentum boundary and allow the final changes to
        // drain. Order matching is only a proxy, never pair across lost samples.
        QList<double> motion;
        for (double time : std::as_const(times))
            if (time >= ticks.first().input)
                motion.append(time);
        QList<double> inputTimes;
        for (const auto &tick : ticks)
            inputTimes.append(tick.input);
        // Verify the same ordered images across phases, even if a skipped
        // position and an extra screen change would cancel in the count.
        quint64 initialHash = 0;
        QSet<quint64> distinct;
        quint64 fingerprint = 14695981039346656037ULL;
        for (const auto &sample : samples) {
            if (sample.time < ticks.first().input && sample.hash)
                initialHash = sample.hash;
            if (sample.time >= ticks.first().input && sample.status == Probe::Status::Changed) {
                distinct.insert(sample.hash);
                fingerprint = (fingerprint ^ sample.hash) * 1099511628211ULL;
            }
        }
        metrics.insert("initial_image", QString::number(initialHash, 16));
        metrics.insert("distinct_images", distinct.size());
        metrics.insert("ordered_images", QString::number(fingerprint, 16));
        const auto fullInput = trackpadIntervals(inputTimes, ticks, 1. / hz);
        metrics.insert("input", fullInput);
        if (!motion.isEmpty())
            metrics.insert("first_change_ms", (motion.first() - ticks.first().input) * 1000);
        if (fractional) {
            recordWrite(settled);
            metrics.insert("timed_writes", refreshPeriods.size() - refreshPeriods.count(0.));
            metrics.insert("inputs_match", inputsMatch);
            metrics.insert("plan",
                           trackpadIntervals(switches, ticks, 1. / hz, { }, refreshPeriods));
            QJsonArray events, frames;
            for (const auto &tick : ticks)
                events.append(QJsonArray{ tick.input, tick.target, tick.finished });
            for (const auto &sample : samples)
                frames.append(QJsonArray{ sample.time, int(sample.status),
                                          QString::number(sample.hash, 16) });
            const QJsonObject timeline{ { "events", events },
                                        { "decisions", decisions },
                                        { "writes", writes },
                                        { "frames", frames } };
            qInfo().noquote() << "PAN_TIMELINE"
                              << QJsonDocument(timeline).toJson(QJsonDocument::Compact);
        }
        const auto all = trackpadIntervals(motion, ticks, 1. / hz, samples, refreshPeriods);
        metrics.insert("motion", all);
        continuous = motion.size() == ticks.size() && !all["long_gaps"].toInt()
                && !all["catch_ups"].toInt() && !fullInput["long_gaps"].toInt();
        if (motion.size() == ticks.size()) {
            QList<double> delay;
            for (int i = 0; i < ticks.size(); ++i)
                delay.append((motion[i] - ticks[i].input) * 1000);
            if (*std::min_element(delay.begin(), delay.end()) >= 0) {
                metrics.insert("ordered_capture_p50_ms", vectorPercentile(delay, .5));
                metrics.insert("ordered_capture_p95_ms", vectorPercentile(delay, .95));
                metrics.insert("ordered_capture_p99_ms", vectorPercentile(delay, .99));
            } else {
                continuous = false;
            }
        }
        metrics.insert("fractional", fractional);
        metrics.insert("capture_available", probe->available());
        for (int phase : { 0, 1 }) {
            const QString key = phase ? "momentum" : "update";
            // Only measure steady motion, allowing the preceding phase to drain.
            QList<double> captured;
            for (double time : times)
                if (time >= inputs[phase][4] && time <= inputs[phase].last())
                    captured.append(time);
            const auto driver = trackpadIntervals(inputs[phase], ticks, 1. / hz);
            const auto screen = trackpadIntervals(captured, ticks, 1. / hz, samples);
            continuous &= captured.size() >= steps - 6 && !driver["long_gaps"].toInt()
                    && !screen["long_gaps"].toInt();
            metrics.insert(key + "_input", driver);
            metrics.insert(key + "_capture", screen);
        }
    }
    qInfo().noquote() << "TRACKPAD_PAN" << QJsonDocument(metrics).toJson(QJsonDocument::Compact);
    if (paced && qEnvironmentVariableIsSet("FOVELLE_STRICT_PAN"))
        QVERIFY2(continuous, "Insufficient coverage or a long interval in TRACKPAD_PAN");
    QVERIFY(moved);
    QCOMPARE(late[0], 0);
    QCOMPARE(late[1], 0);
    QVERIFY(boundsMatch);
    QCOMPARE(settled.compositorGeometryUpdateCount, submitted);
    QCOMPARE(counter.paints, 0);
    if (fractional) {
        QVERIFY(inputsMatch);
        QVERIFY(!settled.panFramePending);
        QVERIFY(!settled.panClockRunning);
        QCOMPARE(counter.wheels, 0);
        QVERIFY(probe->available());
        QVERIFY(!probe->changedFrameTimes().isEmpty());
    }

    // Some Cocoa sequences start a separate phase for momentum.
    QVERIFY(wheel(Qt::ScrollBegin, { }));
    QVERIFY(wheel(Qt::ScrollMomentum, { 3, 7 }, Qt::ShiftModifier));
    QCOMPARE(position(), finalPosition - QPoint(7, 3));
    QCOMPARE(state().compositorGeometryUpdateCount, submitted + 1);
    QVERIFY(wheel(Qt::ScrollMomentum, { -50000, -50000 }));
    const auto atEdge = state().compositorGeometryUpdateCount;
    QCOMPARE(position(), QPoint(x->maximum(), y->maximum()));
    QVERIFY(wheel(Qt::ScrollMomentum, { -20, -30 }));
    QVERIFY(wheel(Qt::ScrollEnd, { }));
    QCOMPARE(state().compositorGeometryUpdateCount, atEdge);
}

void WindowBehaviorTests::testInteractionPerformance()
{
    const bool verifyNativeBudget = qEnvironmentVariableIsSet("FOVELLE_VERIFY_NATIVE_ZOOM_BUDGET");
    QTemporaryDir generated;
    QString path = qEnvironmentVariable("FOVELLE_PERFORMANCE_IMAGE");
    if (path.isEmpty() && verifyNativeBudget) {
        QVERIFY(generated.isValid());
        path = createTestImage(generated, "native-zoom", Qt::darkBlue, QSize(1800, 1200));
        QVERIFY(!path.isEmpty());
    }
    if (path.isEmpty())
        QSKIP("Provide an image through the performance matrix driver.");

    ScopedOptionValues options({ { "thumbnailhoverenabled", false }, { "navresetszoom", true } });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(960, 690);
    window.show();
    window.raise();
    window.activateWindow();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    window.openFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), path,
                              10000);
    QVERIFY(view->getCurrentFileDetails().isPixmapLoaded);
    view->setPaused(true);

    const auto &details = view->getCurrentFileDetails();
    const bool native = details.isNativeHDRLoaded || details.isNativeSDRLoaded;
    if (native) {
        QTRY_VERIFY_WITH_TIMEOUT(
                view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented,
                5000);
    }
    QVERIFY(window.windowHandle()->screen());
    if (qEnvironmentVariableIsSet("FOVELLE_MEASURE_FRAMES")) {
        const auto state = [&] {
            return view->nativePresentation().nativeMetalRendererDiagnostics();
        };
        if (native) {
            QTRY_VERIFY_WITH_TIMEOUT(state().persistentHDRSurfaceReady
                                             || state().usesPersistentSDRTileSurface,
                                     10000);
        }
        const auto size = details.loadedPixmapSize;
        const auto pivot = view->viewport()->rect().center();
        const qreal scale = std::max({ 1., (view->viewport()->width() + 400.) / size.width(),
                                       (view->viewport()->height() + 220.) / size.height() });
        view->zoomAbsolute(scale, Qv::CalculateViewportCenterPos);
        for (auto *bar : { view->horizontalScrollBar(), view->verticalScrollBar() })
            bar->setValue((bar->minimum() + bar->maximum()) / 2);
        QTest::qWait(450);
        const QString backend = details.isNativeHDRLoaded ? "hdr"
                : details.isNativeSDRLoaded               ? "sdr"
                : details.isVectorLoaded                  ? "vector"
                                                          : "qt";
        return checkInteractionFrames(window, *view, backend, pivot);
    }
    const double reportedDisplayHz = native ? view->nativePresentation()
                                                      .nativeMetalRendererDiagnostics()
                                                      .displayMaximumFramesPerSecond
                                            : window.windowHandle()->screen()->refreshRate();
    const double fit = view->getZoomLevel();
    const qreal initialZoom =
            qMin(0.87 * Qv::MaximumZoomLevel, QVGraphicsView::boundedZoomLevel(fit * 5));
    const QPoint pivot = view->viewport()->rect().center();
    view->zoomAbsolute(initialZoom, pivot);
    QTest::qWait(160);

    PerformanceDisplayProbe display(
            QRect(view->viewport()->mapToGlobal(QPoint()), view->viewport()->size()));
    QElapsedTimer probeDeadline;
    probeDeadline.start();
    while (!display.available() && probeDeadline.elapsed() < 700)
        QTest::qWait(10);
    const double displayHz = display.maximumFramesPerSecond() > 0 ? display.maximumFramesPerSecond()
                                                                  : reportedDisplayHz;
    InteractionPaintCounter counter;
    view->viewport()->installEventFilter(&counter);
    int zoomChanges = 0;
    const auto zoom = measureInteraction(*view, counter, display, [&](int step) {
        const auto factor = 1.0 + ((step % 48 < 24) ? (step % 24) : (23 - step % 24)) * 0.004;
        const auto before = view->getZoomLevel();
        view->zoomAbsolute(initialZoom * factor, pivot);
        zoomChanges += before != view->getZoomLevel();
    });
    QVERIFY(zoomChanges > 10);
    QTest::qWait(100);
    auto *bar = view->horizontalScrollBar();
    if (bar->maximum() <= bar->minimum())
        bar = view->verticalScrollBar();
    QVERIFY(bar->maximum() > bar->minimum());
    const int panCenter = qBound(bar->minimum(), bar->value(), bar->maximum());
    int moves = 0;
    const auto pan = measureInteraction(*view, counter, display, [&](int step) {
        const int before = bar->value();
        const int offset = step % 64 < 32 ? step % 32 : 31 - step % 32;
        const int sign = panCenter < (bar->maximum() + bar->minimum()) / 2 ? 1 : -1;
        bar->setValue(panCenter + sign * offset * 2);
        moves += bar->value() != before;
    });
    QVERIFY(moves > 10);
    const QJsonObject metrics{ { "display_hz", displayHz },
                               { "backend",
                                 native ? (details.isNativeHDRLoaded ? "hdr" : "sdr")
                                        : (details.isVectorLoaded ? "vector" : "qt") },
                               { "zoom", zoom },
                               { "pan", pan } };
    qInfo().noquote() << "FOVELLE_INTERACTION_METRICS"
                      << QJsonDocument(metrics).toJson(QJsonDocument::Compact);
    if (verifyNativeBudget) {
        QVERIFY(native);
        if (metrics.value("backend") == "sdr")
            QVERIFY(zoom.value("compositor_submit_hz").toDouble() > 0);
        QVERIFY(view->viewportUpdateMode() == QGraphicsView::NoViewportUpdate);
        QVERIFY(zoom.value("input_p95_ms").toDouble() <= 1000.0 / 240.0);
    }
    if (qEnvironmentVariableIsSet("FOVELLE_REQUIRE_240HZ")) {
        QVERIFY2(displayHz >= 240.0, "240 Hz output is required for strict presentation gating");
        QVERIFY2(display.available(), "Display capture is required for strict presentation gating");
        QVERIFY(zoom.value("display_capture_fps").toDouble() >= 240.0);
        QVERIFY(pan.value("display_capture_fps").toDouble() >= 240.0);
    }
}

void WindowBehaviorTests::testNavigationPreloadWindow()
{
    ScopedOptionValues options(
            { { "loopfoldersenabled", false }, { "thumbnailhoverenabled", false } });
    QTemporaryDir directory;
    QStringList paths;
    for (int index = 0; index < 10; ++index) {
        const auto path = createTestImage(directory, QString::number(index), Qt::blue);
        QVERIFY(!path.isEmpty());
        paths.append(path);
    }
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(700, 500);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    auto *loader = view->findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy starts(loader, &QVImageLoader::loadStarted);
    const auto started = [&](int index, int priority) {
        return starts.contains({ paths.at(index), priority });
    };
    const auto onFile = [&](int index) {
        return view->getCurrentFileDetails().fileInfo.absoluteFilePath() == paths.at(index);
    };

    window.openFile(paths.at(0));
    QTRY_VERIFY(onFile(0));
    QTRY_VERIFY(started(1, 1));
    QTRY_VERIFY(started(9, 1));
    QVERIFY(!started(2, 2));
    view->goToFile(Qv::GoToFileMode::Next);
    QTRY_VERIFY(onFile(1));
    QTRY_VERIFY(started(2, 1));
    QVERIFY(!started(3, 2));
    view->goToFile(Qv::GoToFileMode::Next);
    QTRY_VERIFY(onFile(2));
    QTRY_VERIFY(started(3, 1));
    QTRY_VERIFY(started(4, 2));

    starts.clear();
    view->goToFile(Qv::GoToFileMode::Constant, 8);
    QTRY_VERIFY(onFile(8));
    QVERIFY(started(8, 0));
    QCOMPARE(starts.size(), 1);
    QTRY_VERIFY(started(9, 1));
    QTRY_VERIFY(started(7, 1));
    QCOMPARE(starts.size(), 3);

    view->goToFile(Qv::GoToFileMode::Previous);
    QTRY_VERIFY(onFile(7));
    QTRY_VERIFY(started(6, 1));
    QVERIFY(!started(5, 2));

    ScopedOptionValues loopOptions({ { "loopfoldersenabled", true } });
    QTemporaryDir smallFolder;
    const auto first = createTestImage(smallFolder, "0", Qt::red);
    const auto second = createTestImage(smallFolder, "1", Qt::green);
    QVERIFY(!first.isEmpty() && !second.isEmpty());
    starts.clear();
    window.openFile(first);
    QTRY_COMPARE(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), first);
    QTRY_VERIFY(starts.contains({ second, 1 }));
    view->goToFile(Qv::GoToFileMode::Next);
    QTRY_COMPARE(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), second);
    view->goToFile(Qv::GoToFileMode::Next);
    QTRY_COMPARE(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), first);
    QCOMPARE(starts.size(), 2);
}

void WindowBehaviorTests::testAdjacentPreloadThroughput()
{
    // Keep file creation outside the measurement. Each trial has a fresh
    // loader and the same two distinct, non-overlapping pairs of neighbors.
    QTemporaryDir folder;
    QImage pattern(4096, 2304, QImage::Format_RGB32);
    for (int y = 0; y < pattern.height(); ++y) {
        auto *row = reinterpret_cast<QRgb *>(pattern.scanLine(y));
        for (int x = 0; x < pattern.width(); ++x)
            row[x] = qRgb((19 * x + y) % 256, (x + y * 11) % 256, (x ^ y) % 256);
    }
    QStringList paths;
    for (int i = 0; i < 6; ++i) {
        pattern.setPixel(0, 0, qRgb(32 * i, 0, 0));
        paths << folder.filePath(QString::number(i) + ".jpg");
        QVERIFY(pattern.save(paths.last(), "JPEG", 90));
    }
    for (int trial = -1; trial < 7; ++trial) {
        QVImageCore core;
        auto *loader = core.findChild<QVImageLoader *>();
        QVERIFY(loader);
        QSet<QString> cached;
        QElapsedTimer clock;
        double foreground = -1;
        connect(&core, &QVImageCore::fileChanged, &core, [&] {
            if (core.getCurrentFileDetails().isPixmapLoaded)
                foreground = clock.nsecsElapsed() / 1.e6;
        });
        connect(loader, &QVImageLoader::preloadReady, &core,
                [&](const QString &path) { cached.insert(path); });
        for (int index : { 0, 3 }) {
            cached.clear();
            foreground = -1;
            clock.start();
            if (!index)
                core.loadFile(paths.first());
            else
                QVERIFY(core.openThumbnail(index, paths.at(index), core.thumbnailListVersion(),
                                           QVImageLoader::fileVersion(paths.at(index))));
            while (cached.size() < 2 && clock.elapsed() < 6000) {
                QCoreApplication::processEvents();
                QThread::usleep(250);
            }
            const double elapsed = clock.nsecsElapsed() / 1.e6;
            QVERIFY(foreground > 0 && foreground < elapsed);
            QCOMPARE(core.getCurrentFileDetails().loadedIndexInFolder, index);
            QVERIFY(cached.contains(paths.at((index + 5) % 6)));
            QVERIFY(cached.contains(paths.at(index + 1)));
            qInfo() << "PRELOAD_PAIR" << trial << index << foreground << elapsed;
        }
    }
}

void WindowBehaviorTests::testPreloadVisibleLatency()
{
    const auto mode = qEnvironmentVariable("FOVELLE_PRELOAD_VISIBILITY_PROBE");
    if (mode.isEmpty()) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        const auto &executable = QCoreApplication::applicationFilePath();
        for (const auto &variant : { QString("off"), QString("on") }) {
            environment.insert("FOVELLE_PRELOAD_VISIBILITY_PROBE", variant);
            if (variant == "off")
                environment.insert("FOVELLE_DISABLE_IMAGE_PRELOADS", "1");
            else
                environment.remove("FOVELLE_DISABLE_IMAGE_PRELOADS");
            QProcess child;
            child.setProcessEnvironment(environment);
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(executable, { "testPreloadVisibleLatency", "-v1" });
            QVERIFY(child.waitForStarted());
            QVERIFY(child.waitForFinished(35000));
            const QByteArray output = child.readAll();
            qInfo().noquote() << output;
            QCOMPARE(child.exitCode(), 0);
        }
        return;
    }

    ScopedOptionValues options(
            { { "loopfoldersenabled", false }, { "thumbnailhoverenabled", false } });
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    QStringList paths;
    QImage pattern(2600, 1600, QImage::Format_RGB32);
    for (int y = 0; y < pattern.height(); ++y) {
        auto *pixels = reinterpret_cast<QRgb *>(pattern.scanLine(y));
        for (int x = 0; x < pattern.width(); ++x)
            pixels[x] = qRgb((x * 19 + y) % 256, (x + y * 11) % 256, (x ^ y) % 256);
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    const QImage flipped = pattern.flipped(Qt::Horizontal);
#else
    const QImage flipped = pattern.mirrored(true, false);
#endif
    for (int i = 0; i < 8; ++i) {
        const QString path = folder.filePath(QString::number(i) + ".jpg");
        QVERIFY((i % 2 ? flipped : pattern).save(path, "JPEG", 90));
        paths.append(path);
    }

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(960, 690);
    window.show();
    window.raise();
    window.activateWindow();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    auto *loader = view->findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy starts(loader, &QVImageLoader::loadStarted);

    const auto waitForVisible = [&](const QString &path, const QElapsedTimer &clock) {
        do {
            QCoreApplication::processEvents(QEventLoop::AllEvents);
            if (view->getCurrentFileDetails().fileInfo.absoluteFilePath() == path
                && view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented)
                return clock.nsecsElapsed() / 1000000.0;
            QThread::usleep(500);
        } while (clock.elapsed() < 5000);
        return -1.0;
    };
    QList<double> visibilityTimes;
    struct rusage initialUse = { };
    QVERIFY(getrusage(RUSAGE_SELF, &initialUse) == 0);
    QElapsedTimer first;
    first.start();
    window.openFile(paths.first());
    const double firstVisible = waitForVisible(paths.first(), first);
    QVERIFY(firstVisible >= 0.0);
    QTRY_COMPARE(view->getCurrentFileDetails().folderFileInfoList.size(), paths.size());

    int stalls = 0;
    for (qsizetype i = 1; i < paths.size(); ++i) {
        QTest::qWait(240);
        QElapsedTimer navigation;
        navigation.start();
        view->goToFile(Qv::GoToFileMode::Next);
        const double elapsed = waitForVisible(paths.at(i), navigation);
        QVERIFY(elapsed >= 0.0);
        visibilityTimes.append(elapsed);
        stalls += elapsed > 50;
    }
    std::sort(visibilityTimes.begin(), visibilityTimes.end());
    int preloadStarts = 0;
    for (const auto &start : starts)
        preloadStarts += start.at(1).toInt() > 0;
    QCOMPARE(preloadStarts > 0, mode == "on");
    struct rusage finalUse = { };
    QVERIFY(getrusage(RUSAGE_SELF, &finalUse) == 0);
    const auto cpuMilliseconds = [](const rusage &usage) {
        const auto toMilliseconds = [](const timeval &time) {
            return time.tv_sec * 1000.0 + time.tv_usec / 1000.0;
        };
        return toMilliseconds(usage.ru_utime) + toMilliseconds(usage.ru_stime);
    };
    const QJsonObject metrics{ { "mode", mode },
                               { "first_ms", firstVisible },
                               { "p50_ms", visibilityTimes.at(visibilityTimes.size() / 2) },
                               { "p95_ms", interactionPercentile95(visibilityTimes) },
                               { "stalls", stalls },
                               { "preload_starts", preloadStarts },
                               { "process_peak_rss_bytes", qint64(finalUse.ru_maxrss) },
                               { "process_cpu_ms",
                                 cpuMilliseconds(finalUse) - cpuMilliseconds(initialUse) } };
    qInfo().noquote() << "FOVELLE_PRELOAD_VISIBLE"
                      << QJsonDocument(metrics).toJson(QJsonDocument::Compact);
}

void WindowBehaviorTests::testThumbnailPreloadWindow()
{
    QTemporaryDir folder;
    QImage pattern(2600, 1600, QImage::Format_RGB32);
    for (int y = 0; y < pattern.height(); ++y) {
        auto *pixels = reinterpret_cast<QRgb *>(pattern.scanLine(y));
        for (int x = 0; x < pattern.width(); ++x)
            pixels[x] = qRgb((x * 19 + y) % 256, (x + y * 11) % 256, (x ^ y) % 256);
    }
    QStringList paths;
    for (int i = 0; i < 9; ++i) {
        const QString path = folder.filePath(QString::number(i) + ".jpg");
        QVERIFY(pattern.save(path, "JPEG", 90));
        paths.append(path);
    }
    QVImageCore core;
    auto *loader = core.findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy starts(loader, &QVImageLoader::loadStarted);
    core.loadFile(paths.first());
    const auto &details = core.getCurrentFileDetails();
    QTRY_COMPARE(details.loadedIndexInFolder, 0);
    QTRY_COMPARE(details.folderFileInfoList.size(), paths.size());
    QList<double> waits;
    int early = 0;
    const auto activate = [&](int index) {
        const auto path = paths.at(index);
        const auto version = QVImageLoader::fileVersion(path);
        QElapsedTimer timer;
        timer.start();
        if (!core.openThumbnail(index, path, core.thumbnailListVersion(), version))
            return false;
        while (core.thumbnailNavigationBusy() && timer.elapsed() < 5000) {
            QCoreApplication::processEvents();
            QThread::usleep(250);
        }
        waits.append(timer.nsecsElapsed() / 1e6);
        return details.loadedIndexInFolder == index && details.isPixmapLoaded;
    };
    QList<int> startOffsets{ 0 };
    for (int i = 1; i < paths.size(); ++i) {
        QTest::qWait(15);
        startOffsets.append(starts.size());
        QVERIFY(activate(i));
        if (i + 2 < paths.size() && starts.contains({ paths.at(i + 2), 2 }))
            ++early;
    }
    startOffsets.append(starts.size());
    std::sort(waits.begin(), waits.end());
    qInfo() << "Thumbnail navigation ms" << waits << "early" << early << "starts" << starts.size();
    // A file evicted during the traversal can re-enter the preload window
    // across the seam. Each ordinary and each wrapped load is unique.
    QSet<int> ordinary, wrapped;
    for (int i = 0; i < paths.size(); ++i) {
        for (int j = startOffsets.at(i); j < startOffsets.at(i + 1); ++j) {
            const auto &start = starts.at(j);
            const int index = paths.indexOf(start.at(0).toString());
            QVERIFY(index >= 0);
            const int distance = index - i;
            if (qAbs(distance) > 2) {
                const int offset = distance < 0 ? distance + paths.size() : distance - paths.size();
                QVERIFY(offset == -1 || offset == 1 || offset == 2);
                QCOMPARE(start.at(1).toInt(), offset == 2 ? 2 : 1);
                QVERIFY(!wrapped.contains(index));
                wrapped.insert(index);
            } else {
                QVERIFY(!ordinary.contains(index));
                ordinary.insert(index);
            }
        }
    }
    QCOMPARE(ordinary.size(), paths.size());
    if (details.decodeMilliseconds >= 250 || QvImage::speculativeHeadroom() <= 512ULL * 1024 * 1024)
        QSKIP("Look-ahead requires fast decodes and sufficient headroom");
    QVERIFY(early > 0);
    starts.clear();
    QVERIFY(activate(7));
    QVERIFY(!starts.contains({ paths.at(5), 2 }));
    QVERIFY(activate(6));
    QTRY_VERIFY(starts.contains({ paths.at(4), 2 }));
    starts.clear();
    QVERIFY(activate(1));
    QCOMPARE(starts.size(), 1);
    QVERIFY(starts.contains({ paths.at(1), 0 }));
}

void WindowBehaviorTests::testInteractionCadence()
{
    const auto root = qEnvironmentVariable("FOVELLE_CADENCE_IMAGES");
    const auto file = qEnvironmentVariable("FOVELLE_CADENCE_FILE");
    if (root.isEmpty() && file.isEmpty())
        QSKIP("Opt-in foreground measurement on a 120 Hz display");
    const auto mode = qgetenv("FOVELLE_CADENCE_CASE");
    const bool strip = mode == "strip", step = mode == "step", eps = mode == "eps";
    const bool pinch = eps || mode == "zoom";
    QVERIFY(step || strip || pinch || mode == "pan" || mode == "lift");
    const bool quality = qEnvironmentVariableIsSet("FOVELLE_CADENCE_QUALITY");
    const bool sweep = qEnvironmentVariableIsSet("FOVELLE_CADENCE_SWEEP");
    const bool largeWindow = qEnvironmentVariableIsSet("FOVELLE_CADENCE_LARGE_WINDOW");
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "smoothscalingmode",
                static_cast<int>(quality ? Qv::SmoothScalingMode::Expensive
                                         : Qv::SmoothScalingMode::Bilinear) },
              { "loopfoldersenabled", true },
              { "navresetszoom", true },
              { "onetoonepixelsizing", false } });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(largeWindow ? QSize(1728, 984) : QSize(1280, 840));
    QVERIFY(showActiveHDRTestViewport(window));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    const int imageWidth = qEnvironmentVariableIntValue("FOVELLE_CADENCE_WIDTH");
    // A transaction may spend much longer importing pixels on the next run-loop
    // turn than it takes to submit geometry. Include that turn in the probe.
    QElapsedTimer gap;
    QTimer heartbeat;
    qint64 worstGap = 0;
    if (imageWidth > 0) {
        heartbeat.setTimerType(Qt::PreciseTimer);
        connect(&heartbeat, &QTimer::timeout, &window, [&] {
            worstGap = std::max(worstGap, gap.nsecsElapsed());
            gap.restart();
        });
        gap.start();
        heartbeat.start(4);
    }
    const auto source = file.isEmpty() ? QDir(root).filePath(strip || step ? "07.gif"
                                                                     : eps ? "04.eps"
                                                                           : "08.png")
                                       : file;
    const auto suffix = QFileInfo(source).suffix().toLower();
    const bool vector = suffix == "eps" || suffix == "svg" || suffix == "svgz";
    window.openFile(source);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), imageWidth ? 60000 : 15000);
    auto *viewport = view->viewport();
    const auto &movie = view->getLoadedMovie();
    auto *bar = window.findChild<QVThumbnailStrip *>();
    if (step) {
        QTRY_COMPARE(movie.frameCount(), 840);
        view->seekFrame(0);
        QTRY_COMPARE(movie.currentFrameNumber(), 0);
        QTest::qWait(1000);
        QMap<int, QImage> seen;
        auto jump = [&](int target, int dir) {
            QElapsedTimer t;
            t.start();
            if (dir == 0)
                view->seekFrame(target);
            else if (dir > 0)
                view->jumpToNextFrame();
            else
                view->jumpToPreviousFrame();
            if (movie.currentFrameNumber() != target) {
                QEventLoop loop;
                connect(&movie, &QVMovie::frameChanged, &loop, &QEventLoop::quit);
                QTimer::singleShot(5000, &loop, &QEventLoop::quit);
                loop.exec();
            }
            qInfo() << "STEP" << dir << target << t.nsecsElapsed() / 1.e6;
            QCOMPARE(movie.currentFrameNumber(), target);
            seen.insert(target, movie.currentImage());
            QTest::qWait(12);
        };
        for (int i = 1; i <= 16; ++i)
            jump(i, 1);
        jump(0, 0);
        for (int i = 839; i >= 824; --i)
            jump(i, -1);
        QImageReader sequential(QDir(root).filePath("07.gif"));
        for (int i = 0; i < 840; ++i) {
            const auto reference = sequential.read();
            QVERIFY(!reference.isNull());
            if (seen.contains(i))
                QCOMPARE(seen.value(i), QPixmap::fromImage(reference).toImage());
        }
        QVERIFY(movie.cachedBytes() <= 64ULL * 1024 * 1024);
        return;
    }
    QRect area = viewport->rect();
    if (strip) {
        QVERIFY(bar);
        QTRY_VERIFY(bar->available());
        bar->focusStrip();
        QTRY_COMPARE(bar->opacity(), 1.);
        area = bar->panelRect();
        QVERIFY(area.center().y() > viewport->height() / 2);
        QCOMPARE(movie.state(), QVMovie::Running);
    } else {
        QCOMPARE(view->getCurrentFileDetails().isVectorLoaded, vector);
        const auto size = view->getCurrentFileDetails().loadedPixmapSize;
        const double zoom = imageWidth > 0 ? double(imageWidth) / size.width()
                : eps                      ? view->getZoomLevel() * 1.35
                                           : 2.;
        view->zoomAbsolute(zoom, Qv::CalculateViewportCenterPos);
        if (imageWidth > 0) {
            const auto info = view->nativePresentation().nativeMetalRendererDiagnostics();
            if (file.isEmpty())
                QVERIFY(info.usesPersistentSDRTileSurface);
            qInfo() << "CADENCE_SOURCE" << size << viewport->size() << view->getZoomLevel()
                    << viewport->devicePixelRatioF() << info.sdrTileCount
                    << info.sdrMaterializedBytes;
        }
        for (auto *axis : { view->horizontalScrollBar(), view->verticalScrollBar() })
            axis->setValue((axis->minimum() + axis->maximum()) / 2);
    }
    // Instruments can also trace the unobserved workload. Keep those runs
    // distinct: they supply neither screen samples nor a cadence verdict.
    const bool profileOnly =
            !file.isEmpty() && qEnvironmentVariableIsSet("FOVELLE_CADENCE_PROFILE");
    std::unique_ptr<Probe> screenProbe, windowProbe;
    if (!profileOnly)
        screenProbe =
                std::make_unique<Probe>(QRect(viewport->mapToGlobal(area.topLeft()), area.size()));
    if (!profileOnly && !strip && qEnvironmentVariableIsSet("FOVELLE_CADENCE_WINDOW"))
        windowProbe = std::make_unique<Probe>(window.windowHandle()->winId());
    TrackpadStart::dispatchFor(imageWidth > 0 ? 4000 : 1400);
    if (imageWidth > 0) {
        heartbeat.stop();
        qInfo() << "CADENCE_OPEN_GAP_MS" << worstGap / 1.e6;
    }
    if (windowProbe)
        QVERIFY(windowProbe->available());
    if (screenProbe) {
        QVERIFY(screenProbe->available());
        QCOMPARE(screenProbe->maximumFramesPerSecond(), 120.);
    }
    const auto diagnostics = view->nativePresentation().nativeMetalRendererDiagnostics();
    const auto &details = view->getCurrentFileDetails();
    const QString backend = vector                                                  ? suffix
            : details.isNativeHDRLoaded && diagnostics.persistentHDRSurfaceReady    ? "hdr"
            : details.isNativeSDRLoaded && diagnostics.usesPersistentSDRTileSurface ? "sdr"
                                                                                    : "other";
    qInfo() << "CADENCE_BACKEND" << backend << diagnostics.displayCurrentHeadroom
            << diagnostics.persistentHDRSurfaceBytes << diagnostics.sdrTileCount << "overview"
            << diagnostics.sdrOverviewSize << diagnostics.usesSDROverview << "activeTiles"
            << diagnostics.sdrActiveTileCount;
    struct MotionPaint : QObject
    {
        std::function<qreal()> position;
        int paints = 0;
        int changes = 0;
        qreal last = 0;
        bool eventFilter(QObject *, QEvent *e) override
        {
            if (e->type() == QEvent::Paint) {
                ++paints;
                const auto current = position();
                changes += current != last;
                last = current;
            }
            return false;
        }
    } counter;
    counter.position = [&] {
        return strip    ? bar->browseIndex()
                : pinch ? view->getZoomLevel()
                        : view->horizontalScrollBar()->value();
    };
    (strip ? static_cast<QWidget *>(bar) : viewport)->installEventFilter(&counter);
    // Keep the same decoded image, window, captures and input clock for a
    // matched series. Allow the animations and display link to park between runs.
    const bool series = imageWidth == 1920 && qEnvironmentVariableIsSet("FOVELLE_CADENCE_SERIES");
    const int passes = series ? (pinch ? 18 : 15) : 3;
    for (int run = 0; run < passes; ++run) {
        const int pass = run % 3;
        const int group = run / 3;
        const int width = !series            ? imageWidth
                : group == 5                 ? 1080
                : (group == 1 || group == 3) ? 3200
                                             : 1920;
        if (series && run && !pass) {
            const auto size = view->getCurrentFileDetails().loadedPixmapSize;
            view->zoomAbsolute(double(width) / size.width(), Qv::CalculateViewportCenterPos);
            for (auto *axis : { view->horizontalScrollBar(), view->verticalScrollBar() })
                axis->setValue((axis->minimum() + axis->maximum()) / 2);
            TrackpadStart::dispatchFor(4000);
        }
        TrackpadStart::dispatchFor(450);
        const auto pivot = area.center();
        const int frame = movie.currentFrameNumber();
        const auto writes = [&] {
            return view->nativePresentation()
                    .nativeMetalRendererDiagnostics()
                    .compositorGeometryUpdateCount;
        };
        const auto initialWrites = writes();
        counter.paints = counter.changes = 0;
        counter.last = counter.position();
        const bool contact = !strip && !pinch && qEnvironmentVariableIsSet("FOVELLE_CADENCE_TOUCH");
        if (contact) {
            QVERIFY(sendBoundary(viewport, ScrollBoundary::MayBegin));
            TrackpadStart::dispatchFor(65);
        }
        QList<Probe::Tick> ticks;
        int moved = 0;
        // Repeat the same travel without lifting to isolate sustained motion.
        const bool sustained = series
                ? group == 2
                : imageWidth > 0 && qEnvironmentVariableIsSet("FOVELLE_CADENCE_LONG");
        const int count = sustained ? 720 : 120;
        const auto input = [&](int i, double) {
            if (i >= count)
                return;
            if (pinch) {
                if (!i)
                    sendNativeGesture(view, Qt::BeginNativeGesture, pivot);
                const auto zoom = view->getZoomLevel();
                sendNativeGesture(view, Qt::ZoomNativeGesture, pivot,
                                  i % 120 < 60 ? .009 : 1. / 1.009 - 1.);
                moved += view->getZoomLevel() != zoom;
            } else {
                const auto before =
                        strip ? bar->browseIndex() : view->horizontalScrollBar()->value();
                const bool lift = i == 10 && mode == "lift";
                if (lift)
                    sendScrollSample(viewport, { }, Qt::ScrollEnd, false, false, true, pivot);
                const int distance = sweep ? 18 : imageWidth > 0 ? 2 : 6;
                const bool positive = (pass == 1) != (i / 120 % 2 == 1);
                sendScrollSample(viewport, QPointF(positive ? distance : -distance, 0),
                                 !i ? Qt::ScrollBegin
                                         : mode == "lift" && i >= 10 ? Qt::ScrollMomentum
                                                                     : Qt::ScrollUpdate,
                                 false, false, true, pivot,
                                 lift ? ScrollBoundary::MomentumBegin : ScrollBoundary::None);
                moved += before
                        != (strip ? bar->browseIndex() : view->horizontalScrollBar()->value());
            }
        };
        QVERIFY(Probe::driveFrames(window.windowHandle()->winId(), count + 6, input, &ticks));
        // Let the final paint reach the screen on the same run loop.
        ticks.resize(count);
        TrackpadStart::dispatchFor(65);
        QJsonArray changes, targets, costs, arrivals;
        const auto start = ticks.first().input;
        QJsonArray samples;
        if (screenProbe) {
            for (auto sample : screenProbe->samples()) {
                if (sample.time <= start || sample.time >= ticks.last().input + .055)
                    continue;
                const auto us = qRound((sample.time - start) * 1e6);
                samples.append(QJsonArray{ us, int(sample.status) });
                if (sample.status == Probe::Status::Changed)
                    changes.append(us);
            }
        }
        for (auto t : ticks) {
            arrivals.append(qRound((t.input - start) * 1e6));
            targets.append(qRound((t.target - start) * 1e6));
            costs.append(qRound((t.finished - t.input) * 1e6));
        }
        QJsonObject row{ { "mode", QString::fromLatin1(mode) },
                         { "profileOnly", profileOnly },
                         { "quality", quality },
                         { "sweep", sweep },
                         { "largeWindow", largeWindow },
                         { "backend", backend },
                         { "start", start },
                         { "arrivals", arrivals },
                         { "width", width },
                         { "run", run },
                         { "changes", changes },
                         { "targets", targets },
                         { "input_us", costs },
                         { "moves", moved },
                         { "paints", counter.paints },
                         { "paintMoves", counter.changes },
                         { "writes", qint64(writes() - initialWrites) },
                         { "samples", samples },
                         { "contact", contact } };
        if (windowProbe) {
            QJsonArray windowChanges;
            for (auto t : windowProbe->changedFrameTimes())
                if (t > start && t < ticks.last().input + .055)
                    windowChanges.append(qRound((t - start) * 1e6));
            row.insert("window", windowChanges);
        }
        qInfo().noquote() << "CADENCE" << QJsonDocument(row).toJson(QJsonDocument::Compact);
        QCOMPARE(moved, count);
        if (strip) {
            QVERIFY(movie.currentFrameNumber() != frame);
            QCOMPARE(movie.state(), QVMovie::Running);
        }
        if (pinch)
            sendNativeGesture(view, Qt::EndNativeGesture, pivot);
        else
            sendScrollSample(viewport, { }, Qt::ScrollEnd, false, false, true, pivot,
                             mode == "lift" ? ScrollBoundary::MomentumEnd : ScrollBoundary::None);
    }
}

void WindowBehaviorTests::testHeldFrameKey()
{
    const auto path = qEnvironmentVariable("FOVELLE_HOLD_IMAGE");
    if (path.isEmpty())
        QSKIP("Opt-in key repeat test with a long animation");
    const int direction = qEnvironmentVariableIntValue("FOVELLE_HOLD_DIRECTION");
    QVERIFY(direction == 1 || direction == -1);
    const int period = qEnvironmentVariableIntValue("FOVELLE_HOLD_MS");
    QVERIFY(period > 0);
    const int start = qEnvironmentVariableIntValue("FOVELLE_HOLD_FROM");
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1000, 720);
    QVERIFY(showActiveHDRTestViewport(window));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    window.openFile(path);
    const auto &movie = view->getLoadedMovie();
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsMovieLoaded() && movie.currentFrameNumber() >= 0, 10000);
    const int count = movie.frameCount();
    QVERIFY(count > 1 && start >= 0 && start < count);
    const int requested = qEnvironmentVariableIntValue("FOVELLE_HOLD_COUNT");
    const int steps = requested > 0 ? requested : count + 60;
    view->seekFrame(start);
    QTRY_COMPARE(movie.currentFrameNumber(), start);
    QTest::qWait(1100);
    QCOMPARE(movie.state(), QVMovie::Paused);
    const int turn = qEnvironmentVariableIntValue("FOVELLE_HOLD_TURN");
    QVERIFY(turn == 0 || (turn > 1 && turn + 1 < steps));
    auto *previous = windowMenuAction(window, "previousframe");
    auto *next = windowMenuAction(window, "nextframe");
    for (auto *action : { previous, next })
        QVERIFY(action && action->isEnabled() && action->autoRepeat());
    QSignalSpy backward(previous, &QAction::triggered);
    QSignalSpy forward(next, &QAction::triggered);
    const auto target = [&](int step) {
        const int delta = turn && step > turn ? 2 * turn - step : step;
        return (start + direction * delta % count + count) % count;
    };
    struct PaintProbe final : QObject
    {
        std::function<void()> observe;
        bool eventFilter(QObject *, QEvent *event) override
        {
            if (event->type() == QEvent::Paint)
                observe();
            return false;
        }
    } probe;
    QElapsedTimer clock;
    clock.start();
    QJsonArray inputs, published, paints;
    quint64 peak = 0;
    int lastPainted = start;
    const auto fingerprint = [](const QImage &image) {
        return qHashBits(image.constBits(), image.sizeInBytes());
    };
    QList<QPair<int, size_t>> pixels;
    QEventLoop loop;
    connect(&movie, &QVMovie::frameChanged, &loop, [&](int frame) {
        published.append(QJsonArray{ int(inputs.size()), frame, clock.nsecsElapsed() / 1000 });
        peak = qMax(peak, movie.cachedBytes());
        pixels.append({ frame, fingerprint(movie.currentImage()) });
    });
    probe.observe = [&] {
        const int frame = movie.currentFrameNumber();
        if (frame != lastPainted) {
            paints.append(QJsonArray{ int(inputs.size()), frame, clock.nsecsElapsed() / 1000 });
            lastPainted = frame;
        }
    };
    view->viewport()->installEventFilter(&probe);
    QTimer repeat;
    repeat.setTimerType(Qt::PreciseTimer);
    connect(&repeat, &QTimer::timeout, &loop, [&] {
        const int pressed = inputs.size();
        const bool held = pressed != 0 && pressed != turn;
        const bool reverse = (direction < 0) != (turn && pressed >= turn);
        const int key = reverse ? Qt::Key_Comma : Qt::Key_Period;
        const QString text = reverse ? "," : ".";
        QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, text, held);
        inputs.append(clock.nsecsElapsed() / 1000);
        QApplication::sendEvent(view, &event);
        if (inputs.size() == steps || inputs.size() == turn) {
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, text);
            QApplication::sendEvent(view, &release);
        }
        if (inputs.size() == steps) {
            repeat.stop();
            QTimer::singleShot(1800, &loop, &QEventLoop::quit);
        } else if (!held) {
            repeat.start(417);
        } else if (repeat.interval() != period) {
            repeat.start(period);
        }
    });
    if (qEnvironmentVariableIsSet("FOVELLE_HOLD_SERIAL")) {
        // Separate the time to publication from OS key repeat and window painting.
        QSignalSpy ready(&movie, &QVMovie::frameChanged);
        const int key = direction < 0 ? Qt::Key_Comma : Qt::Key_Period;
        for (int i = 0; i < steps; ++i) {
            inputs.append(clock.nsecsElapsed() / 1000);
            QTest::keyClick(view, Qt::Key(key), Qt::NoModifier, 0);
            if (ready.isEmpty())
                QVERIFY(ready.wait(30000));
            QCOMPARE(ready.size(), 1);
            QCOMPARE(ready.takeFirst().at(0).toInt(), target(i + 1));
            view->viewport()->repaint();
            QCoreApplication::processEvents();
        }
    } else {
        repeat.start(0);
        loop.exec();
    }
    view->viewport()->removeEventFilter(&probe);
    const int triggers = backward.size() + forward.size();
    const QJsonObject row{ { "direction", direction }, { "start", start },
                           { "count", count },         { "period", period },
                           { "inputs", inputs },       { "published", published },
                           { "paints", paints },       { "peak", qint64(peak) },
                           { "triggers", triggers },   { "turn", turn } };
    qInfo().noquote() << "HELD" << QJsonDocument(row).toJson(QJsonDocument::Compact);
    QCOMPARE(inputs.size(), steps);
    QCOMPARE(triggers, steps);
    QCOMPARE(movie.state(), QVMovie::Paused);
    QVERIFY(peak <= 64ULL * 1024 * 1024);
    QCOMPARE(movie.currentFrameNumber(), target(steps));
    QImageReader reference(path);
    const auto native = QVMovie::probePlayback(path, reference).native;
    QList<size_t> hashes;
    for (int i = 0; i < count; ++i) {
        const auto image = native ? native->frame(i) : reference.read();
        QVERIFY(!image.isNull());
        hashes.append(fingerprint(QPixmap::fromImage(image).toImage()));
    }
    for (auto [frame, hash] : pixels)
        QCOMPARE(hash, hashes.at(frame));
    QCOMPARE(published.size(), steps);
    QCOMPARE(paints.size(), steps);
    for (int i = 0; i < steps; ++i) {
        const int expected = target(i + 1);
        QCOMPARE(published.at(i).toArray().at(1).toInt(), expected);
        QCOMPARE(paints.at(i).toArray().at(1).toInt(), expected);
    }
}

void WindowBehaviorTests::testFramePreviewLatency()
{
    const auto path = qEnvironmentVariable("FOVELLE_HOLD_IMAGE");
    if (path.isEmpty())
        QSKIP("Opt-in frame strip measurement with a long animation");
    ScopedOptionValues options({ { "thumbnailhoverenabled", false },
                                 { "framethumbnailhoverenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1440, 820);
    QVERIFY(showActiveHDRTestViewport(window));
    auto *view = window.findChild<QVGraphicsView *>();
    window.openFile(path);
    auto *strip = window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(view && strip);
    const auto &movie = view->getLoadedMovie();
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsMovieLoaded() && movie.currentFrameNumber() >= 0, 10000);
    const int start = qEnvironmentVariableIntValue("FOVELLE_HOLD_FROM");
    const bool playing = qEnvironmentVariableIsSet("FOVELLE_STRIP_PLAYING");
    if (!playing) {
        view->seekFrame(start);
        QTRY_COMPARE(movie.currentFrameNumber(), start);
    }
    QTRY_VERIFY(strip->available());
    if (!qEnvironmentVariableIsSet("FOVELLE_STRIP_COLD"))
        QTest::qWait(1100);
    QCOMPARE(movie.state(), playing ? QVMovie::Running : QVMovie::Paused);
    const int anchor = movie.currentFrameNumber();
    QElapsedTimer elapsed;
    elapsed.start();
    strip->focusStrip();
    qint64 first = -1;
    qint64 nextReady = -1;
    int total = 0;
    for (;;) {
        int ready = 0;
        total = 0;
        for (const auto &cell : strip->cells()) {
            if (cell.index < 0)
                continue;
            ++total;
            if (!cell.preview.isNull() && cell.completedPreviewSize == cell.requestedPreviewSize) {
                ++ready;
                if (cell.index == (anchor + 1) % movie.frameCount() && nextReady < 0)
                    nextReady = elapsed.nsecsElapsed() / 1000;
            }
        }
        if (ready && first < 0)
            first = elapsed.nsecsElapsed() / 1000;
        if (total > 1 && ready == total)
            break;
        QVERIFY(elapsed.elapsed() < 10000);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
    }
    const auto all = elapsed.nsecsElapsed() / 1000;
    qInfo() << "STRIP" << anchor << total << first << all << "next_us" << nextReady;
    QCOMPARE(total, qMin(movie.frameCount(), int(strip->cells().size())));
    QVERIFY(nextReady >= 0);
    QCOMPARE(movie.currentFrameNumber(), anchor);
    QImageReader reference(path);
    const auto native = QVMovie::probePlayback(path, reference).native;
    // Screen order can cross zero. Read the reference decoder only forwards.
    auto cells = strip->cells();
    std::sort(cells.begin(), cells.end(),
              [](const auto &a, const auto &b) { return a.index < b.index; });
    int index = 0;
    for (const auto &cell : std::as_const(cells)) {
        if (cell.index < 0)
            continue;
        QImage expected;
        while (index <= cell.index) {
            expected = native ? native->frame(index) : reference.read();
            ++index;
        }
        QVERIFY(!expected.isNull());
        if (cell.index == anchor)
            expected = QPixmap::fromImage(expected).toImage();
        const QSize size = cell.requestedPreviewSize;
        if (expected.width() > size.width() || expected.height() > size.height())
            expected = expected.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (expected.colorSpace().isValid())
            expected.convertToColorSpace(QColorSpace::SRgb);
        else
            expected.setColorSpace(QColorSpace::SRgb);
        QCOMPARE(cell.preview, expected.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    }
    // Neighbor decoding can still be active after measuring an early
    // frame. Finish it outside the timed section before Qt teardown.
    window.shutdownBackgroundWork();
    QVERIFY(QvAsync::drain(5000));
}

void WindowBehaviorTests::testFramePreviewReverse()
{
    const auto path = qEnvironmentVariable("FOVELLE_HOLD_IMAGE");
    if (path.isEmpty())
        QSKIP("Opt-in long animation reverse strip measurement");
    ScopedOptionValues options({ { "thumbnailhoverenabled", false },
                                 { "framethumbnailhoverenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1440, 820);
    QVERIFY(showActiveHDRTestViewport(window));
    auto *view = window.findChild<QVGraphicsView *>();
    window.openFile(path);
    auto *strip = window.findChild<QVThumbnailStrip *>("frameThumbnailStrip");
    QVERIFY(view && strip);
    const auto &movie = view->getLoadedMovie();
    QTRY_VERIFY(window.getIsMovieLoaded() && movie.currentFrameNumber() >= 0);
    view->seekFrame(0);
    QTRY_COMPARE(movie.currentFrameNumber(), 0);
    QTRY_VERIFY(strip->available());
    const int count = movie.frameCount();
    QVERIFY(count >= 64);
    QSignalSpy changes(&movie, &QVMovie::frameChanged);
    QMultiMap<int, QImage> samples;
    QSize bounds;
    const bool immediate = qEnvironmentVariableIsSet("FOVELLE_STRIP_IMMEDIATE");
    QElapsedTimer elapsed;
    elapsed.start();
    strip->focusStrip();
    const auto ready = [&] {
        const auto &cells = strip->cells();
        return cells.size() == 9 && std::all_of(cells.cbegin(), cells.cend(), [](const auto &cell) {
                   return cell.index >= 0 && !cell.preview.isNull()
                           && cell.completedPreviewSize == cell.requestedPreviewSize;
               });
    };
    if (!immediate) {
        while (!ready() && elapsed.elapsed() < 10000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        QVERIFY(ready());
        qInfo() << "OPEN_US" << elapsed.nsecsElapsed() / 1000;
    }
    QTRY_COMPARE(strip->opacity(), 1.0);
    const auto at = strip->panelRect().center();
    const auto pitch = strip->cells().at(1).rect.x() - strip->cells().first().rect.x();
    int center = 0;
    for (int steps : { 1, 1, 1, 1, 1, 4, 9, 18 }) {
        elapsed.restart();
        strip->trackpadScroll(at, { steps * pitch, 0 }, Qt::ScrollBegin);
        strip->trackpadScroll(at, { }, Qt::ScrollEnd);
        center = (center - steps + count) % count;
        QCOMPARE(strip->browseIndex(), qreal(center));
        while (!ready() && elapsed.elapsed() < 10000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        const auto us = elapsed.nsecsElapsed() / 1000;
        QVERIFY(ready());
        qInfo() << "LEFT_US" << center << us;
        int offset = -4;
        for (const auto &cell : strip->cells()) {
            QCOMPARE(cell.index, (center + offset++ + count) % count);
            samples.insert(cell.index, cell.preview);
            bounds = cell.requestedPreviewSize;
        }
    }
    QVERIFY(changes.isEmpty());
    QCOMPARE(movie.currentFrameNumber(), 0);
    QCOMPARE(movie.state(), QVMovie::Paused);

    // Decode the reference just once, outside the measured interval.
    QImageReader reader(path);
    for (int i = 0; i < count; ++i) {
        auto reference = reader.read();
        QVERIFY(!reference.isNull());
        if (!samples.contains(i))
            continue;
        if (i == 0)
            reference = QPixmap::fromImage(reference).toImage();
        if (reference.width() > bounds.width() || reference.height() > bounds.height())
            reference = reference.scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        reference.setColorSpace(QColorSpace::SRgb);
        reference = reference.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (const auto &image : samples.values(i))
            QCOMPARE(image, reference);
    }
    window.shutdownBackgroundWork();
    QVERIFY(QvAsync::drain(5000));
}
