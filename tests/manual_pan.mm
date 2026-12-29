#include "manual_pan_report.h"
#include "cocoatrackpad.h"
#include "nativeimagepresentation.h"
#include "panreplay.h"
#include "qvapplication.h"
#include "trackpad_input.h"

#include <QCommandLineParser>
#include <QDateTime>
#include <QMessageBox>
#include <QPointer>
#include <QGraphicsItem>
#include <QSettings>
#include <QScrollBar>
#include <QShortcut>
#include <QTemporaryDir>
#include <QWindow>
#include <fstream>
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

namespace {
constexpr int maxSessionSeconds = 180;
// The default 725 MP PNG can take tens of seconds to decode from an external disk.
// The session timeout still bounds the entire run, including loading.
constexpr int imageLoadTimeoutMs = 120000;
constexpr int hdrApproachTurns = 36;

void play(QPointer<MainWindow> window, QPointer<QVGraphicsView> view, const PanReplay &trace,
          bool lateStart)
{
    const double start = NSProcessInfo.processInfo.systemUptime - 1.;
    auto send = [view, start](PanReplay::Input e) {
        if (!view)
            return;
        const auto phase = e.momentum ? Qt::ScrollMomentum
                : e.finger == 1       ? Qt::ScrollBegin
                : e.finger == 8       ? Qt::ScrollEnd
                                      : Qt::ScrollUpdate;
        const auto boundary = e.momentum == 1 ? ScrollBoundary::MomentumBegin
                : e.momentum == 8             ? ScrollBoundary::MomentumEnd
                                              : ScrollBoundary::None;
        sendScrollSample(view->viewport(), { e.dx, e.dy }, phase, false, false, true, { }, boundary,
                         start + e.eventNs * 1e-9);
    };
    // Keep the measured spacing even if the test display link skips a
    // callback. A timer can deliver a missed input, never a second copy.
    size_t next = 0;
    QTimer fallback;
    fallback.setSingleShot(true);
    fallback.setTimerType(Qt::PreciseTimer);
    double origin = 0;
    auto deliver = [&](int frame) {
        while (next < trace.inputs.size() && trace.frame(trace.inputs[next]) <= frame) {
            const auto input = trace.inputs[next++];
            if (next == 1 && lateStart && view)
                QTimer::singleShot(2, Qt::PreciseTimer, view, [=] { send(input); });
            else
                send(input);
        }
        if (next < trace.inputs.size()) {
            const auto target = origin + trace.frame(trace.inputs[next]) / 120.;
            fallback.start(qMax(0, qCeil((target - CACurrentMediaTime()) * 1000) + 1));
        } else {
            fallback.stop();
        }
    };
    QObject::connect(&fallback, &QTimer::timeout, &fallback, [&] {
        if (next < trace.inputs.size())
            deliver(trace.frame(trace.inputs[next]));
    });
    const auto wid = window->windowHandle()->winId();
    // A cold HDR layer and an idle screen can take several callbacks
    // to reach 120 Hz. Approach the recorded origin with the scrollbar,
    // then let it settle before sending the first recorded input. No
    // synthetic scroll events or pan tickets are used in this pre-roll.
    const int approach = view->getCurrentFileDetails().isNativeHDRLoaded ? hdrApproachTurns : 0;
    const int startupTurns = approach ? approach + 10 : 4;
    const int count = trace.frame(trace.inputs.back()) + 1 + startupTurns;
    PerformanceDisplayProbe::driveFrames(wid, count, [&](int i, double now) {
        if (!window || !view)
            return;
        if (approach && i <= approach) {
            view->verticalScrollBar()->setValue(-trace.top - (approach - i));
            return;
        }
        if (approach && i < approach + 5)
            return;
        if (!origin) {
            auto *screen = reinterpret_cast<NSView *>(wid).window.screen;
            const double elapsed = now - screen.lastDisplayUpdateTimestamp;
            if (i < startupTurns && elapsed > screen.minimumRefreshInterval / 9)
                return;
            origin = now;
        }
        deliver(qRound((now - origin) * 120));
    });
    if (window)
        QTimer::singleShot(250, window, &QWidget::close);
}

// Used only by --self-test. Route samples through the same native and Qt handlers
// as live input, and label the whole session synthetic, including any real input.
void exercise(MainWindow *window, QVGraphicsView *view)
{
    auto *timer = new QTimer(view);
    timer->setTimerType(Qt::PreciseTimer);
    QObject::connect(timer, &QTimer::timeout, view, [=, i = 0]() mutable {
        auto *area = view->viewport();
        if (i == 8) {
            sendScrollSample(area, { }, Qt::ScrollEnd);
            sendBoundary(area, ScrollBoundary::MomentumBegin, QPointF(-4.5, 2.25));
        } else if (i < 16) {
            const auto phase = !i ? Qt::ScrollBegin : i < 8 ? Qt::ScrollUpdate : Qt::ScrollMomentum;
            sendScrollSample(area, { -6.25, 3.125 }, phase);
        } else {
            timer->stop();
            sendBoundary(area, ScrollBoundary::MomentumEnd);
            const QPoint center = area->rect().center();
            const QPoint global = area->mapToGlobal(center);
            for (auto kind :
                 { Qt::BeginNativeGesture, Qt::ZoomNativeGesture, Qt::EndNativeGesture }) {
                const double value = kind == Qt::ZoomNativeGesture ? .15 : 0;
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
                QNativeGestureEvent event(kind, QPointingDevice::primaryPointingDevice(), 2, center,
                                          center, global, value, { });
#else
                QNativeGestureEvent event(kind, nullptr, center, center, global, value, 0, 0);
#endif
                QCoreApplication::sendEvent(area, &event);
            }
            QKeyEvent mark(QEvent::KeyPress, Qt::Key_M, Qt::NoModifier);
            QCoreApplication::sendEvent(area, &mark);
            QTimer::singleShot(300, window, &QWidget::close);
        }
        ++i;
    });
    timer->start(24);
}

class Session final : public QObject, public CocoaPanObserver
{
public:
    Session(MainWindow *window, QVGraphicsView *view, int seconds, bool sampleWindow,
            bool synthetic, const PanReplay &trace, bool lateStart)
        : window(window), view(view), trace(trace), lateStart(lateStart)
    {
        recording.records.reserve(seconds * 1024);
        recording.metadata = { { "version", VERSION_STRING },
                               { "qt", qVersion() },
                               { "os", QSysInfo::prettyProductName() },
                               { "limit_seconds", seconds },
                               { "synthetic", synthetic },
                               { "window_sampling_requested", sampleWindow },
                               { "started",
                                 QDateTime::currentDateTime().toString(Qt::ISODateWithMs) } };
        auto *marker = new QShortcut(QKeySequence(Qt::Key_M), window);
        marker->setAutoRepeat(false);
        connect(marker, &QShortcut::activated, this, [this] {
            if (ready && !stopped) {
                snapshot("mark");
                this->window->setWindowTitle(QStringLiteral("Fovelle · 已标记 %1").arg(++marks));
            }
        });
        connect(view, &QVGraphicsView::zoomLevelChanged, this, [this] {
            if (ready && !stopped)
                snapshot("zoom");
        });
        connect(view, &QVGraphicsView::fileChanged, this, [this, sampleWindow, synthetic] {
            if (stopped)
                return;
            if (ready) {
                snapshot("image_changed");
                return;
            }
            // Let postLoad finish the fit calculation before choosing the initial zoom.
            QTimer::singleShot(0, this, [this, sampleWindow, synthetic] {
                if (!stopped && !ready && this->window && this->window->getIsPixmapLoaded())
                    begin(sampleWindow, synthetic);
            });
        });
        window->installEventFilter(this);
        view->viewport()->installEventFilter(this);
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { stop("quit"); });
        recording.start = CACurrentMediaTime();
        QTimer::singleShot(seconds * 1000, Qt::PreciseTimer, this, [this] {
            stop("timeout");
            if (this->window)
                this->window->close();
        });
        QTimer::singleShot(imageLoadTimeoutMs, Qt::PreciseTimer, this, [this] {
            if (!ready)
                stop("load_failed");
        });
    }

    PanRecording recording;
    bool ready = false;

private:
    QPointer<MainWindow> window;
    QPointer<QVGraphicsView> view;
    const PanReplay &trace;
    bool lateStart;
    std::unique_ptr<PerformanceDisplayProbe> probe;
    bool stopped = false;
    int marks = 0, paints = 0;

    void begin(bool sampleWindow, bool synthetic)
    {
        const auto &file = view->getCurrentFileDetails();
        const QSizeF image = view->getEffectiveOriginalSize();
        if (image.isEmpty()) {
            stop("load_failed");
            return;
        }
        const auto size = view->viewport()->size();
        const double cover = qMax(size.width() / image.width(), size.height() / image.height());
        if (trace.inputs.empty()) {
            view->zoomAbsolute(qMax(2., 2 * cover), Qv::CalculateViewportCenterPos);
            view->centerImage();
        } else {
            view->zoomAbsolute(trace.zoom, Qv::CalculateViewportCenterPos);
            view->horizontalScrollBar()->setValue(-trace.left);
            view->verticalScrollBar()->setValue(-trace.top);
            recording.metadata["replay"] = true;
            recording.metadata["late_start"] = lateStart;
            if (file.isNativeHDRLoaded)
                recording.metadata["hdr_approach_turns"] = hdrApproachTurns;
        }
        auto &meta = recording.metadata;
        meta["image"] = file.fileInfo.fileName();
        meta["width"] = file.loadedPixmapSize.width();
        meta["height"] = file.loadedPixmapSize.height();
        meta["backend"] = file.isNativeHDRLoaded ? "HDR" : file.isNativeSDRLoaded ? "SDR" : "Qt";
        meta["movie"] = file.isMovieLoaded;
        meta["vector"] = file.isVectorLoaded;
        meta["initial_zoom"] = view->getZoomLevel();
        meta["backing_scale"] = window->devicePixelRatioF();
        const quintptr wid = window->windowHandle()->winId();
        auto *native = reinterpret_cast<NSView *>(wid);
        meta["max_hz"] = int(native.window.screen.maximumFramesPerSecond);
        if (meta.value("display_sample").toBool()) {
            auto *viewport = view->viewport();
            probe = std::make_unique<PerformanceDisplayProbe>(
                    QRect(viewport->mapToGlobal(QPoint()), viewport->size()));
        } else if (sampleWindow) {
            probe = std::make_unique<PerformanceDisplayProbe>(wid);
        }
        ready = true;
        CocoaPanObserver::active = this;
        snapshot("ready");
        // The initial native layer may not have submitted a frame yet.
        recording.records.back().bounds = paintedBounds();
        if (file.isNativeHDRLoaded) {
            window->setWindowTitle(QStringLiteral("Fovelle · 正在准备 HDR · 按 M 标记卡顿"));
            waitForHDR(synthetic);
        } else {
            startInteraction(synthetic);
        }
    }

    // The decoded RAW file can be available well before the compositor
    // surface. Live recording is already active. Only gate the test driver.
    void waitForHDR(bool synthetic)
    {
        if (stopped || !window || !view)
            return;
        const double elapsed = (CACurrentMediaTime() - recording.start) * 1000;
        if (view->nativePresentation().nativeMetalRendererDiagnostics().persistentHDRSurfaceReady)
            recording.metadata["hdr_surface_ready_ms"] = elapsed;
        else if (elapsed < 10000) {
            QTimer::singleShot(100, this, [this, synthetic] { waitForHDR(synthetic); });
            return;
        }
        startInteraction(synthetic);
    }

    void startInteraction(bool synthetic)
    {
        if (!marks)
            window->setWindowTitle(QStringLiteral("Fovelle · 平移测试 · 按 M 标记卡顿"));
        if (synthetic)
            QTimer::singleShot(700, this, [this] {
                if (stopped || !window || !view)
                    return;
                if (trace.inputs.empty())
                    exercise(window, view);
                else
                    play(window, view, trace, lateStart);
            });
    }

    void stop(const char *reason)
    {
        if (stopped)
            return;
        stopped = true;
        CocoaPanObserver::active = nullptr;
        const double end = CACurrentMediaTime();
        if (ready && view)
            snapshot("end");
        auto &meta = recording.metadata;
        meta["reason"] = reason;
        meta["loaded"] = ready;
        meta["duration_ms"] = (end - recording.start) * 1000;
        meta["viewport_paints"] = paints;
        if (ready && view && meta["backend"] == "Qt")
            meta["updates_restored"] =
                    view->viewportUpdateMode() == QGraphicsView::MinimalViewportUpdate;
        if (probe) {
            recording.frames = probe->samples();
            probe.reset();
        }
        // Close the test process even if a secondary window is still open.
        QCoreApplication::exit(ready ? 0 : 1);
    }

    PanRecord &append(const char *kind, double time)
    {
        recording.records.push_back(PanRecord{ kind, time });
        return recording.records.back();
    }

    QRectF paintedBounds() const
    {
        const auto items = view->scene()->items();
        return items.isEmpty()
                ? QRectF()
                : view->viewportTransform().mapRect(items.first()->sceneBoundingRect());
    }

    void snapshot(const char *kind)
    {
        const auto state = view->nativePresentation().nativeMetalRendererDiagnostics();
        auto &row = append(kind, CACurrentMediaTime());
        row.zoom = view->getZoomLevel();
        row.viewport = view->viewport()->size();
        row.bounds = recording.metadata["backend"] == "Qt" ? paintedBounds()
                                                           : state.submittedImageBounds;
        row.requests = state.panFrameRequests;
        row.geometry = state.compositorGeometryUpdateCount;
        row.running = state.panClockRunning;
        row.pending = state.panFramePending;
    }

    bool eventFilter(QObject *obj, QEvent *event) override
    {
        if (stopped)
            return false;
        if (obj == window && event->type() == QEvent::Close)
            stop("closed");
        else if (ready && obj == window) {
            if (event->type() == QEvent::WindowActivate)
                snapshot("active");
            if (event->type() == QEvent::WindowDeactivate)
                snapshot("inactive");
        } else if (ready && view && obj == view->viewport()) {
            if (event->type() == QEvent::Paint)
                ++paints;
            if (event->type() == QEvent::Resize)
                snapshot("resize");
            if (event->type() == QEvent::NativeGesture) {
                const auto *gesture = static_cast<QNativeGestureEvent *>(event);
                auto &row = append("gesture", CACurrentMediaTime());
                row.phase = int(gesture->gestureType());
                row.magnification = gesture->value();
                row.delta = gesture->delta();
                row.zoom = view->getZoomLevel();
            }
        }
        return false;
    }

    void input(QVGraphicsView *target, NSEvent *event, double arrival, bool shift,
               const QRectF &bounds, quint64 requests) override
    {
        if (view != target)
            return;
        auto &row = append("input", arrival);
        row.finished = CACurrentMediaTime();
        row.stamp = event.timestamp;
        row.phase = int(event.phase);
        row.momentum = int(event.momentumPhase);
        row.delta = { event.scrollingDeltaX, event.scrollingDeltaY };
        row.shift = shift;
        row.zoom = view->getZoomLevel();
        row.bounds = bounds;
        row.requests = requests;
    }

    void tick(QWidget *owner, double callback, double target, double period) override
    {
        if (window != owner)
            return;
        auto &row = append("tick", callback);
        row.target = target;
        row.period = period;
    }

    void recovery(QWidget *owner, double now, double target, double period, double refresh,
                  bool accepted) override
    {
        if (window != owner)
            return;
        auto &row = append("recovery", now);
        row.target = target;
        row.period = period;
        row.stamp = refresh;
        row.accepted = accepted;
    }

    void attempt(QWidget *owner, double arrival, double now, double target, double period,
                 bool onTick, bool accepted) override
    {
        if (window != owner)
            return;
        auto &row = append("attempt", now);
        row.arrival = arrival;
        row.target = target;
        row.period = period;
        row.onTick = onTick;
        row.accepted = accepted;
    }

    void paint(QVGraphicsView *target, const QRectF &bounds) override
    {
        if (view != target || recording.metadata["backend"] != "Qt")
            return;
        auto &row = append("paint", CACurrentMediaTime());
        row.bounds = bounds;
        row.movieFrame = view->getLoadedMovie().currentFrameNumber();
    }

    void write(QWidget *owner) override
    {
        if (window != owner || !view)
            return;
        const auto state = view->nativePresentation().nativeMetalRendererDiagnostics();
        auto &row = append("write", state.panWrite);
        row.arrival = state.panArrival;
        row.momentum = state.panMomentumPhase;
        row.afterBatch = state.panBatchEnded;
        row.target = state.panTarget;
        row.period = state.panPeriod;
        // For Qt this is the requested paint turn. Only "paint" records
        // tell us which positions made it into a viewport paint event.
        row.boundary = recording.metadata["backend"] == "Qt" ? state.panTarget : state.panSwitch;
        row.bounds = recording.metadata["backend"] == "Qt" ? paintedBounds()
                                                           : state.submittedImageBounds;
        row.zoom = view->getZoomLevel();
        row.requests = state.panFrameRequests;
        row.geometry = state.compositorGeometryUpdateCount;
    }
};
} // namespace

int main(int argc, char **argv)
{
    qputenv("FOVELLE_DISABLE_AUTO_UPDATE_CHECK", "1");
    for (auto flag : { "FOVELLE_PAN_TRACE", "FOVELLE_INTEGER_PAN", "FOVELLE_QT_TRACKPAD" })
        qunsetenv(flag);
    QCoreApplication::setOrganizationName("Fovelle");
    QCoreApplication::setApplicationName("FovellePanTest");
    QCoreApplication::setApplicationVersion(VERSION_STRING);
    QTemporaryDir settings;
    if (!settings.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QVApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({ "image", "Input image", "file" });
    parser.addOption({ "output", "Parent of the per-run directory", "directory",
                       QDir::home().filePath("Downloads/Fovelle-Pan-Tests") });
    parser.addOption({ "seconds",
                       QStringLiteral("Session timeout including image loading (1 to %1 seconds)")
                               .arg(maxSessionSeconds),
                       "seconds", QString::number(maxSessionSeconds) });
    parser.addOption({ "no-capture", "Disable window frame sampling" });
    parser.addOption({ "self-test", "Smoke test with synthetic input and early close" });
    parser.addOption({ "replay", "Replay a recorded 120 Hz pan fixture", "trace" });
    parser.addOption({ "late-start", "Begin replay after the first display callback" });
    parser.addOption({ "display-sample", "Sample the on-screen viewport center during replay" });
    parser.process(app);
    const int seconds = parser.value("seconds").toInt();
    if (seconds < 1 || seconds > maxSessionSeconds || !parser.positionalArguments().isEmpty())
        parser.showHelp(2);
    const auto fail = [&parser](const QString &message) {
        qCritical().noquote() << message;
        if (!parser.isSet("output") && !parser.isSet("self-test"))
            QMessageBox::critical(nullptr, "FovellePanTest", message);
        return 1;
    };
    // Recorded positions and zoom levels belong to the original JPEG.
    const QString defaultImage = parser.isSet("replay")
            ? QDir::home().filePath("Downloads/HZuOutKaMAAHTUC.jpeg")
            : QStringLiteral(
                      "/Volumes/CRYSTAL/画作/GALLERY/014 Muse on Pegasus - Odilon Redon 1907.png");
    const QFileInfo image(parser.isSet("image") ? parser.value("image") : defaultImage);
    if (!image.isFile() || !image.isReadable())
        return fail(QStringLiteral("无法读取图片 %1").arg(image.absoluteFilePath()));
    PanReplay trace;
    if (parser.isSet("replay")) {
        std::ifstream file(QFile::encodeName(parser.value("replay")).constData());
        if (parser.isSet("self-test") || !trace.read(file))
            return fail(QStringLiteral("无法读取回放记录"));
    } else if (parser.isSet("late-start") || parser.isSet("display-sample")) {
        parser.showHelp(2);
    }
    if (parser.isSet("display-sample") && parser.isSet("no-capture"))
        parser.showHelp(2);
    const bool synthetic = parser.isSet("self-test") || !trace.inputs.empty();
    QDir folder(parser.value("output"));
    const QString label = (synthetic ? QStringLiteral("synthetic-") : QStringLiteral("pan-"))
            + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz-")
            + QString::number(QCoreApplication::applicationPid());
    if (!folder.mkpath(".") || !folder.mkdir(label) || !folder.cd(label))
        return fail(QStringLiteral("无法创建测试目录 %1").arg(folder.absolutePath()));
    qInfo().noquote() << "FOVELLE_PAN_OUTPUT" << folder.absolutePath();
    // Match the user's sampling policy in live recordings. Keep all writes
    // in the temporary settings store and replay fixtures deterministic.
    if (!synthetic) {
        const QSettings normal(QSettings::NativeFormat, QSettings::UserScope,
                               "io.github.inostarlin-passion", "Fovelle");
        QSettings local;
        for (const auto key : { "options/smoothscalingmode", "options/smoothscalinglimitenabled",
                                "options/smoothscalinglimitpercent" })
            if (normal.contains(key))
                local.setValue(key, normal.value(key));
        app.getSettingsManager().loadSettings();
    }
    auto *window = QVApplication::newWindow();
    auto *view = window->findChild<QVGraphicsView *>("graphicsView");
    if (!view)
        return fail(QStringLiteral("无法初始化图像视口"));
    Session session(window, view, seconds, !parser.isSet("no-capture"), synthetic, trace,
                    parser.isSet("late-start"));
    const auto &options = app.getSettingsManager();
    session.recording.metadata["smooth_scaling_mode"] = options.getInteger("smoothscalingmode");
    session.recording.metadata["smooth_scaling_limit_enabled"] =
            options.getBoolean("smoothscalinglimitenabled");
    session.recording.metadata["smooth_scaling_limit_percent"] =
            options.getInteger("smoothscalinglimitpercent");
    if (!trace.inputs.empty())
        session.recording.metadata["display_sample"] = parser.isSet("display-sample");
    QVApplication::openFile(window, image.absoluteFilePath());
    window->activateWindow();
    const int code = app.exec();
    if (!session.recording.save(folder))
        return fail(QStringLiteral("无法保存全部测试结果，请检查 %1").arg(folder.absolutePath()));
    if (!session.ready)
        qWarning() << "The session ended before the image was ready.";
    return code;
}
