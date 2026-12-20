#include "performance_display_probe.h"

#include <AppKit/AppKit.h>
#include <CoreMedia/CoreMedia.h>
#include <ScreenCaptureKit/ScreenCaptureKit.h>
#include <atomic>
#include <QEventLoop>
#include <QPointer>
#include <QTimer>
#include <QThread>
#include <mach/mach_time.h>
#import <QuartzCore/QuartzCore.h>

using Sample = PerformanceDisplayProbe::Sample;
using Status = PerformanceDisplayProbe::Status;

@interface FovellePerformanceStreamOutput : NSObject <SCStreamOutput>
@property (nonatomic, assign) std::atomic<unsigned> *frames;
- (QList<Sample>)samples;
@end

@implementation FovellePerformanceStreamOutput {
    quint64 previousHash;
    bool hasFrame;
    QList<Sample> times;
}

- (QList<Sample>)samples
{
    @synchronized(self) {
        return times;
    }
}

- (void)stream:(SCStream *)stream
        didOutputSampleBuffer:(CMSampleBufferRef)sample
                       ofType:(SCStreamOutputType)type
{
    Q_UNUSED(stream);
    if (type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample))
        return;
    NSArray *attachments = (NSArray *)CMSampleBufferGetSampleAttachmentsArray(sample, false);
    NSNumber *status = attachments.firstObject[SCStreamFrameInfoStatus];
    NSNumber *displayTime = attachments.firstObject[SCStreamFrameInfoDisplayTime];
    mach_timebase_info_data_t scale;
    mach_timebase_info(&scale);
    const double seconds = displayTime.unsignedLongLongValue * 1e-9 * scale.numer / scale.denom;
    const auto record = [&](Status kind, quint64 hash = 0) {
        @synchronized(self) {
            if (times.size() < 2048)
                times.append(Sample{ seconds, kind, hash });
        }
    };
    if (!status || status.integerValue != SCFrameStatusComplete) {
        record(status && status.integerValue == SCFrameStatusIdle ? Status::Idle : Status::Other);
        return;
    }
    auto pixels = CMSampleBufferGetImageBuffer(sample);
    if (!pixels
        || CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        record(Status::Other);
        return;
    }

    const auto *data = static_cast<const uchar *>(CVPixelBufferGetBaseAddress(pixels));
    const auto stride = CVPixelBufferGetBytesPerRow(pixels);
    const auto height = CVPixelBufferGetHeight(pixels);
    const auto width = CVPixelBufferGetWidth(pixels);
    quint64 hash = 14695981039346656037ULL;
    for (size_t y = 0; y < height; ++y) {
        const auto *row = data + y * stride;
        for (size_t x = 0; x < width * 4; ++x) {
            hash ^= row[x];
            hash *= 1099511628211ULL;
        }
    }
    CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
    if (hasFrame && hash != previousHash)
        self.frames->fetch_add(1);
    record(!hasFrame                      ? Status::Other
                   : hash == previousHash ? Status::Repeated
                                          : Status::Changed,
           hash);
    previousHash = hash;
    hasFrame = true;
}
@end

struct PerformanceDisplayProbe::State
{
    SCStream *stream = nil;
    FovellePerformanceStreamOutput *output = nil;
    dispatch_queue_t queue =
            dispatch_queue_create("FovellePerformanceCapture", DISPATCH_QUEUE_SERIAL);
    std::atomic<unsigned> frames{ 0 };
    std::atomic<double> maximumHz{ 0 };
    std::atomic<bool> running{ false };
    bool closed = false;

    static void start(std::shared_ptr<State> probe, SCShareableContent *content,
                      const QRect &captureRect)
    {
        if (probe->closed)
            return;

        const auto center = captureRect.center();
        SCDisplay *display = nil;
        for (SCDisplay *available in content.displays) {
            if (CGRectContainsPoint(available.frame, CGPointMake(center.x(), center.y()))) {
                display = available;
                break;
            }
        }
        if (!display)
            return;

        for (NSScreen *screen in NSScreen.screens) {
            if ([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue]
                == display.displayID) {
                probe->maximumHz = screen.maximumFramesPerSecond;
                break;
            }
        }

        auto *filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
        auto *configuration = [[SCStreamConfiguration alloc] init];
        configuration.width = 192;
        configuration.height = 128;
        configuration.minimumFrameInterval = CMTimeMake(1, 320);
        configuration.queueDepth = 3;
        configuration.showsCursor = NO;
        configuration.pixelFormat = kCVPixelFormatType_32BGRA;
        // Select the middle of the viewport, away from navigation and the title bar.
        configuration.sourceRect =
                CGRectMake(captureRect.x() - display.frame.origin.x + captureRect.width() / 4,
                           captureRect.y() - display.frame.origin.y + captureRect.height() / 4,
                           captureRect.width() / 2, captureRect.height() / 2);
        probe->output = [[FovellePerformanceStreamOutput alloc] init];
        probe->output.frames = &probe->frames;
        probe->stream = [[SCStream alloc] initWithFilter:filter
                                           configuration:configuration
                                                delegate:nil];
        [configuration release];
        [filter release];
        if (![probe->stream addStreamOutput:probe->output
                                       type:SCStreamOutputTypeScreen
                         sampleHandlerQueue:probe->queue
                                      error:nil])
            return;
        [probe->stream startCaptureWithCompletionHandler:^(NSError *error) {
            probe->running = error == nil;
        }];
    }

    ~State()
    {
        [stream release];
        [output release];
        dispatch_release(queue);
    }
};

PerformanceDisplayProbe::PerformanceDisplayProbe(const QRect &globalViewport)
    : state(std::make_shared<State>())
{
    if (!CGPreflightScreenCaptureAccess())
        return;

    const auto probe = state;
    const QRect captureRect = globalViewport;
    [SCShareableContent
            getShareableContentExcludingDesktopWindows:NO
                                   onScreenWindowsOnly:YES
                                     completionHandler:^(SCShareableContent *content, NSError *) {
                                         dispatch_async(dispatch_get_main_queue(), ^{
                                             State::start(probe, content, captureRect);
                                         });
                                     }];
}

PerformanceDisplayProbe::~PerformanceDisplayProbe()
{
    state->closed = true;
    const auto probe = state;
    [probe->stream stopCaptureWithCompletionHandler:^(NSError *) {
        dispatch_async(probe->queue, ^{ probe->running = false; });
    }];
}

bool PerformanceDisplayProbe::available() const
{
    return state->running;
}

unsigned PerformanceDisplayProbe::frameCount() const
{
    return state->frames;
}

double PerformanceDisplayProbe::maximumFramesPerSecond() const
{
    return state->maximumHz;
}

QList<double> PerformanceDisplayProbe::changedFrameTimes() const
{
    QList<double> times;
    const auto frames = samples();
    for (const auto &sample : frames)
        if (sample.status == Status::Changed && sample.time > 0)
            times.append(sample.time);
    return times;
}

QList<Sample> PerformanceDisplayProbe::samples() const
{
    return state->output ? [state->output samples] : QList<Sample>();
}

@interface FovellePanDriver : NSObject
@property (nonatomic, copy) void (^step)(CADisplayLink *);
- (void)tick:(CADisplayLink *)link;
@end

@implementation FovellePanDriver
- (void)tick:(CADisplayLink *)link
{
    self.step(link);
}
@end

bool PerformanceDisplayProbe::driveFrames(quintptr windowId, int count,
                                          const std::function<void(int, double)> &input,
                                          QList<Tick> *ticks)
{
    NSView *view = reinterpret_cast<NSView *>(windowId);
    int index = 0;
    QEventLoop loop;
    const auto mode = qgetenv("FOVELLE_TRACKPAD_PACING");
    const float hz = mode == "native60" ? 60 : view.window.screen.maximumFramesPerSecond;
    const bool busy = mode == "busy";
    const auto gesture = qgetenv("FOVELLE_PAN_GESTURE");
    const bool handoff = ticks && gesture == "handoff";
    const bool deadline = ticks && gesture == "deadline";
    const int phaseMs =
            ticks ? qBound(0, qEnvironmentVariableIntValue("FOVELLE_PAN_PHASE_MS"), 8) : 0;
    if (ticks)
        ticks->reserve(count);
    auto step = [&](CADisplayLink *link) {
        // Queue other main-thread work ahead of any zero timers armed by the input.
        if (busy && hz > 0 && index % 12 == 6)
            QTimer::singleShot(0, &loop, [hz] { QThread::usleep(qRound(650000. / hz)); });
        const double target = link.targetTimestamp;
        const double period = target - link.timestamp;
        auto deliver = [&, target, period] {
            if (index >= count)
                return;
            const double start = CACurrentMediaTime();
            input(index++, start);
            if (ticks)
                ticks->append(Tick{ start, period, target, CACurrentMediaTime() });
            if (index == count)
                loop.quit();
        };
        // Delay the input without holding up the run-loop commit or next tick.
        // Move exactly the last finger sample and the first momentum sample
        // to the next run-loop turn. Keep the rest in the display callback.
        const bool atLift = index == count / 2 - 1 || index == count / 2;
        if ((!phaseMs && !deadline) || !link || (handoff && !atLift)) {
            deliver();
            return;
        }
        const QPointer<QEventLoop> active(&loop);
        // Straddle 5.56 ms on a 120 Hz screen, with both isolated and
        // consecutive misses. Leave some slack for actual timer delivery.
        double phase = phaseMs / 1000.;
        if (deadline)
            phase = (index % 7 == 1 || index % 7 == 2 || index % 7 == 5) ? .00584 : .0048;
        const double delay = link.timestamp + phase - CACurrentMediaTime();
        NSTimer *timer = [NSTimer timerWithTimeInterval:qMax(0., delay)
                                                repeats:NO
                                                  block:^(NSTimer *) {
                                                      if (active)
                                                          deliver();
                                                  }];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    };
    QTimer::singleShot(12000, &loop, &QEventLoop::quit);
    if ((mode == "timer" || mode == "nativeTimer") && hz > 0) {
        NSTimer *timer = [NSTimer timerWithTimeInterval:1. / hz
                                                repeats:YES
                                                  block:^(NSTimer *) { step(nil); }];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
        loop.exec();
        [timer invalidate];
    } else {
        FovellePanDriver *driver = [[FovellePanDriver alloc] init];
        CADisplayLink *link = [view displayLinkWithTarget:driver selector:@selector(tick:)];
        driver.step = ^(CADisplayLink *tick) { step(tick); };
        if (hz > 0)
            link.preferredFrameRateRange = CAFrameRateRangeMake(hz, hz, hz);
        [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
        loop.exec();
        [link invalidate];
        driver.step = nil;
        [driver release];
    }
    return index == count;
}
