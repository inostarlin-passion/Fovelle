#include "manual_pan_report.h"
#include "cocoatrackpad.h"
#include "nativeimagepresentation.h"
#include "qvapplication.h"
#include "trackpad_input.h"

#include <QCommandLineParser>
#include <QDateTime>
#include <QMessageBox>
#include <QPointer>
#include <QGraphicsItem>
#include <QSettings>
#include <QShortcut>
#include <QTemporaryDir>
#include <QWindow>
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

namespace {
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
            bool synthetic)
        : window(window), view(view)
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
        QTimer::singleShot(10000, this, [this] {
            if (!ready)
                stop("load_failed");
        });
    }

    PanRecording recording;
    bool ready = false;

private:
    QPointer<MainWindow> window;
    QPointer<QVGraphicsView> view;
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
        view->zoomAbsolute(qMax(2., 2 * cover), Qv::CalculateViewportCenterPos);
        view->centerImage();
        auto &meta = recording.metadata;
        meta["image"] = file.fileInfo.fileName();
        meta["width"] = file.loadedPixmapSize.width();
        meta["height"] = file.loadedPixmapSize.height();
        meta["backend"] = file.isNativeHDRLoaded ? "HDR" : file.isNativeSDRLoaded ? "SDR" : "Qt";
        meta["initial_zoom"] = view->getZoomLevel();
        meta["backing_scale"] = window->devicePixelRatioF();
        const quintptr wid = window->windowHandle()->winId();
        auto *native = reinterpret_cast<NSView *>(wid);
        meta["max_hz"] = int(native.window.screen.maximumFramesPerSecond);
        if (sampleWindow)
            probe = std::make_unique<PerformanceDisplayProbe>(wid);
        ready = true;
        CocoaPanObserver::active = this;
        snapshot("ready");
        // The initial native layer may not have submitted a frame yet.
        const auto items = view->scene()->items();
        if (!items.isEmpty())
            recording.records.back().bounds =
                    view->viewportTransform().mapRect(items.first()->sceneBoundingRect());
        window->setWindowTitle(QStringLiteral("Fovelle · 平移测试 · 按 M 标记卡顿"));
        if (synthetic)
            QTimer::singleShot(700, this, [this] {
                if (!stopped && window && view)
                    exercise(window, view);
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

    void snapshot(const char *kind)
    {
        const auto state = view->nativePresentation().nativeMetalRendererDiagnostics();
        auto &row = append(kind, CACurrentMediaTime());
        row.zoom = view->getZoomLevel();
        row.viewport = view->viewport()->size();
        row.bounds = state.submittedImageBounds;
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
        row.boundary = state.panSwitch;
        row.bounds = state.submittedImageBounds;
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
    parser.addOption({ "image", "Input image", "file",
                       QDir::home().filePath("Downloads/HZuOutKaMAAHTUC.jpeg") });
    parser.addOption({ "output", "Parent of the per-run directory", "directory",
                       QDir::home().filePath("Downloads/Fovelle-Pan-Tests") });
    parser.addOption({ "seconds", "Session timeout (1 to 120 seconds)", "seconds", "120" });
    parser.addOption({ "no-capture", "Disable window frame sampling" });
    parser.addOption({ "self-test", "Smoke test with synthetic input and early close" });
    parser.process(app);
    const int seconds = parser.value("seconds").toInt();
    if (seconds < 1 || seconds > 120 || !parser.positionalArguments().isEmpty())
        parser.showHelp(2);
    const auto fail = [&parser](const QString &message) {
        qCritical().noquote() << message;
        if (!parser.isSet("output") && !parser.isSet("self-test"))
            QMessageBox::critical(nullptr, "FovellePanTest", message);
        return 1;
    };
    const QFileInfo image(parser.value("image"));
    if (!image.isFile() || !image.isReadable())
        return fail(QStringLiteral("无法读取图片 %1").arg(image.absoluteFilePath()));
    const bool synthetic = parser.isSet("self-test");
    QDir folder(parser.value("output"));
    const QString label = (synthetic ? QStringLiteral("synthetic-") : QStringLiteral("pan-"))
            + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz-")
            + QString::number(QCoreApplication::applicationPid());
    if (!folder.mkpath(".") || !folder.mkdir(label) || !folder.cd(label))
        return fail(QStringLiteral("无法创建测试目录 %1").arg(folder.absolutePath()));
    qInfo().noquote() << "FOVELLE_PAN_OUTPUT" << folder.absolutePath();
    auto *window = QVApplication::newWindow();
    auto *view = window->findChild<QVGraphicsView *>("graphicsView");
    if (!view)
        return fail(QStringLiteral("无法初始化图像视口"));
    Session session(window, view, seconds, !parser.isSet("no-capture"), synthetic);
    QVApplication::openFile(window, image.absoluteFilePath());
    window->activateWindow();
    const int code = app.exec();
    if (!session.recording.save(folder))
        return fail(QStringLiteral("无法保存全部测试结果，请检查 %1").arg(folder.absolutePath()));
    if (!session.ready)
        qWarning() << "The session ended before the image was ready.";
    return code;
}
