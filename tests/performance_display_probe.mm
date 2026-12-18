#include "performance_display_probe.h"

#include <AppKit/AppKit.h>
#include <CoreMedia/CoreMedia.h>
#include <ScreenCaptureKit/ScreenCaptureKit.h>
#include <atomic>
#include <QEventLoop>
#include <QTimer>
#include <QThread>
#include <mach/mach_time.h>
#import <QuartzCore/QuartzCore.h>

@interface FovellePerformanceStreamOutput : NSObject <SCStreamOutput>
@property (nonatomic, assign) std::atomic<unsigned> *frames;
- (QList<double>)changedFrameTimes;
@end

@implementation FovellePerformanceStreamOutput {
    quint64 previousHash;
    bool hasFrame;
    QList<double> times;
}

- (QList<double>)changedFrameTimes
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
    if (!status || status.integerValue != SCFrameStatusComplete)
        return;
    auto pixels = CMSampleBufferGetImageBuffer(sample);
    if (!pixels
        || CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
        return;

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
    if (hasFrame && hash != previousHash) {
        self.frames->fetch_add(1);
        NSNumber *displayTime = attachments.firstObject[SCStreamFrameInfoDisplayTime];
        if (displayTime) {
            mach_timebase_info_data_t scale;
            mach_timebase_info(&scale);
            const double seconds =
                    displayTime.unsignedLongLongValue * 1e-9 * scale.numer / scale.denom;
            @synchronized(self) {
                if (times.size() < 2048)
                    times.append(seconds);
            }
        }
    }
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
    return state->output ? [state->output changedFrameTimes] : QList<double>();
}

@interface FovellePanDriver : NSObject
@property (nonatomic, copy) void (^step)(void);
- (void)tick:(CADisplayLink *)link;
@end

@implementation FovellePanDriver
- (void)tick:(CADisplayLink *)link
{
    Q_UNUSED(link);
    self.step();
}
@end

bool PerformanceDisplayProbe::driveFrames(quintptr windowId, int count,
                                          const std::function<void(int, double)> &input)
{
    NSView *view = reinterpret_cast<NSView *>(windowId);
    int index = 0;
    QEventLoop loop;
    const auto mode = qgetenv("FOVELLE_TRACKPAD_PACING");
    const float hz = mode == "native60" ? 60 : view.window.screen.maximumFramesPerSecond;
    const bool busy = mode == "busy";
    auto step = [&] {
        // Queue other main-thread work ahead of any zero timers armed by the input.
        if (busy && hz > 0 && index % 12 == 6)
            QTimer::singleShot(0, &loop, [hz] { QThread::usleep(qRound(650000. / hz)); });
        if (index < count)
            input(index++, CACurrentMediaTime());
        if (index == count)
            loop.quit();
    };
    QTimer::singleShot(12000, &loop, &QEventLoop::quit);
    if (mode == "timer" && hz > 0) {
        NSTimer *timer = [NSTimer timerWithTimeInterval:1. / hz
                                                repeats:YES
                                                  block:^(NSTimer *) { step(); }];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
        loop.exec();
        [timer invalidate];
    } else {
        FovellePanDriver *driver = [[FovellePanDriver alloc] init];
        CADisplayLink *link = [view displayLinkWithTarget:driver selector:@selector(tick:)];
        driver.step = ^{ step(); };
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
