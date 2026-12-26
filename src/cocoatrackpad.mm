#include "cocoatrackpad.h"
#include "nativeimagepresentation.h"
#include "qvgraphicsview.h"
#include "qvcomparison.h"
#include "qvthumbnailstrip.h"
#include <QApplication>
#include <cmath>
#include <memory>
#include <utility>
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

namespace {
constexpr int panIdleMs = 100;
constexpr int panStallMs = 50;
} // namespace

@interface FovellePanClockTarget : NSObject
@property (nonatomic, copy) void (^onFrame)(void);
- (void)frame:(CADisplayLink *)sender;
@end

@implementation FovellePanClockTarget
- (void)frame:(CADisplayLink *)sender
{
    Q_UNUSED(sender);
    self.onFrame();
}
- (void)dealloc
{
    self.onFrame = nil;
    [super dealloc];
}
@end

CocoaPanClock::CocoaPanClock(QWidget *window) : QObject(window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    auto *target = [[FovellePanClockTarget alloc] init];
    const QPointer<CocoaPanClock> guard(this);
    target.onFrame = ^{
        if (guard)
            guard->tick();
    };
    link = [[view displayLinkWithTarget:target selector:@selector(frame:)] retain];
    [target release];
    link.paused = YES;
    [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];

    refreshCheck.setSingleShot(true);
    refreshCheck.setTimerType(Qt::PreciseTimer);
    connect(&refreshCheck, &QTimer::timeout, this, [this] {
        if (!running() || !hasPending())
            return;
        if (recoverRefresh()) {
            // Input dispatch has already finished for all panes.
            schedule(Dispatch::Recovery);
        } else {
            const double now = CACurrentMediaTime();
            if (const double check = timing.recheckTime(now))
                refreshCheck.start(qCeil((check - now) * 1000));
        }
    });

    // A hidden window may stop receiving ticks before the last delta drains.
    watchdog.setSingleShot(true);
    watchdog.setTimerType(Qt::PreciseTimer);
    connect(&watchdog, &QTimer::timeout, this, [this] {
        refreshCheck.stop();
        timing.reset();
        if (!hasPending())
            park();
        else
            drain();
    });
}

CocoaPanClock::~CocoaPanClock()
{
    [link invalidate];
    [link release];
    endActivity();
}

void CocoaPanClock::endActivity()
{
    if (auto *token = std::exchange(activity, nullptr)) {
        [NSProcessInfo.processInfo endActivity:token];
        [token release];
    }
}

bool CocoaPanClock::running() const
{
    return link && !link.paused;
}

void CocoaPanClock::park()
{
    watchdog.stop();
    link.paused = YES;
    endActivity();
    tickDisplay = 0;
    for (const auto &pane : std::exchange(interpolating, { }))
        if (pane && pane->panClock == this)
            pane->cancelQtPan();
    emit parked();
}

bool CocoaPanClock::hasPending()
{
    // Zoom, image changes and destruction can supersede a queued write.
    pending.removeIf([this](const auto &pane) {
        return !pane || pane->panClock != this || !pane->panFramePending;
    });
    return !pending.isEmpty();
}

CocoaPanClock *CocoaPanClock::forWindow(QWidget *window)
{
    auto *clock = window->findChild<CocoaPanClock *>(Qt::FindDirectChildrenOnly);
    return clock ? clock : new CocoaPanClock(window);
}

// A pinch or strip scroll also needs the high refresh rate until the last
// backing-store update is visible. Never change an outstanding pan deadline.
void CocoaPanClock::sustain()
{
    if (!running())
        wake();
    else if (!hasPending())
        watchdog.start(panIdleMs);
}

PanFrame CocoaPanClock::directGestureFrame() const
{
    auto *window = static_cast<QWidget *>(parent());
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSScreen *screen = view.window.screen;
    const bool current = running() && tickDisplay
            && tickDisplay == [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    const double start = current ? link.timestamp : 0;
    const double target = current ? link.targetTimestamp : 0;
    // Avoid a second display-clock query while the view's current callback
    // already brackets the event. A stale or cross-display link falls back.
    if (const auto frame = PanFrame::direct(0, 0, CACurrentMediaTime(), start, target);
        frame.period > 0)
        return frame;
    const double refresh = screen.lastDisplayUpdateTimestamp;
    return PanFrame::direct(refresh, screen.minimumRefreshInterval, CACurrentMediaTime(), start,
                            target);
}

void CocoaPanClock::wake()
{
    if (!link)
        return;
    // Keep the link warm across MayBegin, finger lift and sparse momentum.
    // A second begin must never extend the deadline for an outstanding move.
    if (!hasPending()) {
        timing.beginGesture();
        watchdog.start(panIdleMs);
    }
    if (!link.paused)
        return;
    // One signposted interaction per window, including the handoff to inertia.
    // The same watchdog that parks the display link bounds the activity even
    // when AppKit cancels tracking without delivering an end event.
    activity = [[NSProcessInfo.processInfo
            beginActivityWithOptions:NSActivityUserInteractive | NSActivityAnimationTrackingEnabled
                              reason:@"Fovelle viewport interaction"] retain];
    auto *window = static_cast<QWidget *>(parent());
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSScreen *screen = view.window.screen;
    const float hz = screen.maximumFramesPerSecond;
    if (hz > 0)
        link.preferredFrameRateRange = CAFrameRateRangeMake(hz, hz, hz);
    // A moving Began can arrive inside this refresh's input callback. Waiting
    // for the first link tick would merge it with the next refresh's delta.
    const double period = screen.minimumRefreshInterval;
    timing.wake(screen.lastDisplayUpdateTimestamp, period, CACurrentMediaTime());
    link.paused = NO;
}

void CocoaPanClock::request(NativeImagePresentation *pane)
{
    // Only a move that changed geometry can replace the pending sample.
    // A lift or a delta clamped at the edge must not retime it.
    const auto previous = pendingSample;
    pendingSample = eventSample;
    if (!pending.isEmpty() && previous.momentum && pendingSample.momentum
        && !pendingSample.beginsMomentum) {
        pendingSample.firstStamp = previous.firstStamp;
        pendingSample.beginsMomentum = previous.beginsMomentum;
    }
    if (pending.isEmpty())
        watchdog.start(panStallMs);
    if (!pending.contains(pane))
        pending.append(pane);
    schedule();
    armRefreshCheck();
}

void CocoaPanClock::armRefreshCheck()
{
    const double check = timing.checkTime(pendingSample.arrival);
    if (!check || refreshCheck.isActive())
        return;
    const double remaining = check - CACurrentMediaTime();
    // If a sparse packet already arrived past the check, waiting another
    // event-loop turn can exhaust the remaining commit budget.
    if (remaining <= 0 && recoverRefresh())
        schedule();
    else
        refreshCheck.start(qMax(0, qCeil(remaining * 1000)));
}

bool CocoaPanClock::recoverRefresh()
{
    auto *window = static_cast<QWidget *>(parent());
    auto *view = reinterpret_cast<NSView *>(window->winId());
    const double last = view.window.screen.lastDisplayUpdateTimestamp;
    const double now = CACurrentMediaTime();
#ifdef FOVELLE_PAN_TESTING
    const auto target = timing.targetTime();
#endif
    const bool recovered = timing.recover(last, now);
#ifdef FOVELLE_PAN_TESTING
    if (auto *probe = CocoaPanObserver::active)
        probe->recovery(window, now, target, timing.refreshPeriod(), last, recovered);
#endif
    return recovered;
}

void CocoaPanClock::tick()
{
    auto *view = reinterpret_cast<NSView *>(static_cast<QWidget *>(parent())->winId());
    tickDisplay = [view.window.screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    const double target = link.targetTimestamp;
    const double period = target - link.timestamp;
    const double now = CACurrentMediaTime();
    // If the screen confirms the last target, advance by a full period
    // instead of shortening an established cadence by half a frame.
    const bool restored = timing.shortTurn(target, period) && hasPending() && recoverRefresh();
    const auto turn = restored ? 0 : timing.open(target, period, now);
#ifdef FOVELLE_PAN_TESTING
    if (auto *probe = CocoaPanObserver::active)
        probe->tick(static_cast<QWidget *>(parent()), now, target, period);
#endif
    // Unlike a CALayer, the Qt backing store needs a paint request on
    // turns without new input. Never replay a pose over a pending move.
    if (turn || restored)
        interpolating.removeIf([this, target = timing.targetTime(), period](const auto &pane) {
            return !pane || pane->panClock != this
                    || (!pane->panFramePending && !pane->advanceQtPan(target + period / 4));
        });
    if (hasPending()) {
        // A delayed startup callback can describe the turn we have
        // already recovered. Check the screen now: a queued timer can
        // run too late to publish this pose before the next input.
        if (!turn && target <= now)
            recoverRefresh();
        // Both axes and comparison panes are already queued.
        schedule(Dispatch::DisplayLink);
    } else if (turn) {
        // Mark the end of this callback batch without reserving a frame.
        const QPointer<CocoaPanClock> guard(this);
        CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, ^{
            if (guard)
                guard->timing.endBatch(turn);
        });
    }
}

void CocoaPanClock::schedule(Dispatch source)
{
    if (!running())
        return;
    const auto ticket =
            timing.schedule(pendingSample.arrival, !pending.isEmpty(), !pendingSample.momentum);
    if (!ticket) {
        if (const auto expired = timing.expiredStart(pendingSample.arrival)) {
            const QPointer<CocoaPanClock> guard(this);
            CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, ^{
                if (guard && guard->running() && guard->hasPending()
                    && guard->timing.takeExpiredStart(expired, guard->pendingSample.arrival)) {
                    guard->refreshCheck.stop();
                    guard->drain();
                }
            });
        }
        return;
    }
    refreshCheck.stop();
    // A later tick can overtake this block. Only the owner of the current
    // opportunity may consume it, and only while there is still commit time.
    const QPointer<CocoaPanClock> guard(this);
    auto submit = ^{
        if (!guard || !guard->running())
            return;
        const double now = CACurrentMediaTime();
        const double boundary = guard->timing.consume(ticket, now, guard->hasPending());
#ifdef FOVELLE_PAN_TESTING
        if (auto *probe = CocoaPanObserver::active)
            probe->attempt(static_cast<QWidget *>(guard->parent()), guard->pendingSample.arrival,
                           now, guard->timing.targetTime(), guard->timing.refreshPeriod(),
                           source == Dispatch::DisplayLink, boundary != 0);
#endif
        if (boundary)
            guard->drain(boundary);
        else if (!guard->pending.isEmpty())
            guard->armRefreshCheck();
    };
    if (source != Dispatch::Input)
        submit();
    else
        CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, submit);
}

void CocoaPanClock::drain(double switchTime)
{
    if (pending.isEmpty())
        return;
    lastArrival = pendingSample.arrival;
    lastMomentumPhase = pendingSample.momentum;
    lastBatchEnded = timing.afterBatch();
    lastTarget = timing.targetTime();
    lastPeriod = timing.refreshPeriod();
    lastSwitch = switchTime;
    // A missing tick must not cut the handoff short, nor extend it by
    // another full idle interval after the stall timeout.
    const int remaining = panIdleMs - qFloor((CACurrentMediaTime() - lastArrival) * 1000);
    if (remaining > 0)
        watchdog.start(remaining);
    else
        park();
    const auto panes = std::exchange(pending, { });
    bool updated = false;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    for (const auto &pane : panes) {
        if (pane && pane->panClock == this && pane->panFramePending) {
            pane->submitPanFrame({ switchTime, lastPeriod, pendingSample.stamp,
                                   pendingSample.firstStamp, pendingSample.beginsMomentum,
                                   pendingSample.endsMomentum, pane->pendingFingerDelta,
                                   !pendingSample.momentum },
                                 CACurrentMediaTime(), lastTarget);
            if (pane->qtPanActive && !interpolating.contains(pane))
                interpolating.append(pane);
            updated |= pane->hdrActivationCompleted;
        }
    }
    [CATransaction commit];
    // Normally let AppKit commit. Only close a missed batch after all panes
    // have updated together, at most once for this display opportunity.
    if (updated && timing.needsImmediateCommit())
        [CATransaction flush];
    lastWrite = CACurrentMediaTime();
#ifdef FOVELLE_PAN_TESTING
    if (auto *probe = CocoaPanObserver::active)
        probe->write(static_cast<QWidget *>(parent()));
#endif
    static const bool trace = qEnvironmentVariableIsSet("FOVELLE_PAN_TRACE");
    if (trace)
        qInfo().nospace() << qSetRealNumberPrecision(16)
                          << "FOVELLE_PAN_FRAME arrival=" << lastArrival
                          << " momentum=" << lastMomentumPhase << " batchEnded=" << lastBatchEnded
                          << " target=" << lastTarget << " period=" << lastPeriod
                          << " switchTime=" << lastSwitch
                          << " deferred=" << (lastSwitch > lastTarget + lastPeriod)
                          << " write=" << lastWrite;
}

namespace {
QPoint windowPoint(NSEvent *event)
{
    const auto point = [event.window.contentView convertPoint:event.locationInWindow fromView:nil];
    return QPoint(qFloor(point.x), qFloor(point.y));
}

QVGraphicsView *viewportAt(NSEvent *event, QPoint &viewportPoint)
{
    NSView *content = event.window.contentView;
    auto *root = QWidget::find(reinterpret_cast<WId>(content));
    if (!root || !root->isEnabled() || !root->isVisible())
        return nullptr;
    const QPoint position = windowPoint(event);
    auto *hit = root->childAt(position);
    auto *view = hit ? qobject_cast<QVGraphicsView *>(hit->parentWidget()) : nullptr;
    if (!view || hit != view->viewport() || !hit->isEnabled())
        return nullptr;
    viewportPoint = hit->mapFrom(root, position);
    return view;
}
} // namespace

void CocoaTrackpad::install(QObject &application)
{
    if (QApplication::platformName() != "cocoa")
        return;
    const auto input = std::make_shared<CocoaTrackpad>();
    id monitor =
            [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskScrollWheel
                                                  handler:^NSEvent *(NSEvent *event) {
                                                      return input->handle(event) ? nil : event;
                                                  }];
    QObject::connect(&application, &QObject::destroyed,
                     [monitor] { [NSEvent removeMonitor:monitor]; });
}

bool CocoaTrackpad::handle(NSEvent *event)
{
    const auto phase = event.phase;
    const auto momentum = event.momentumPhase;
    if (!event.hasPreciseScrollingDeltas
        || (phase == NSEventPhaseNone && momentum == NSEventPhaseNone))
        return false;

    const double arrival = CACurrentMediaTime();
    const bool begin = phase == NSEventPhaseBegan || phase == NSEventPhaseMayBegin;
    const bool cancel = phase == NSEventPhaseCancelled || momentum == NSEventPhaseCancelled;
    const bool end = cancel || phase == NSEventPhaseEnded || momentum == NSEventPhaseEnded;
    const bool inertia = momentum != NSEventPhaseNone;
    if (QApplication::activePopupWidget() || QApplication::activeModalWidget() || !event.window
        || event.window.attachedSheet) {
        receiver.clear();
        scrolling = false;
        return false;
    }

    // Both strips are mouse-transparent children of the viewport. Resolve
    // their panel before claiming an image pan, then keep one owner through
    // pointer crossings and the gap between finger lift and momentum.
    const bool start = begin || (!scrolling && !inertia);
    QPoint position;
    if (start) {
        receiver.clear();
        auto *view = viewportAt(event, position);
        if (view && view->getUsableViewportRect().contains(position)) {
            if (view->getCurrentFileDetails().isPixmapLoaded)
                receiver = view;
            for (auto *child : view->viewport()->children()) {
                auto *strip = qobject_cast<QVThumbnailStrip *>(child);
                if (strip && strip->canBrowseAt(position)) {
                    receiver = strip;
                    break;
                }
            }
        }
    }
    scrolling = !end;
    if (!receiver || !receiver->isEnabled()
        || reinterpret_cast<NSView *>(receiver->window()->winId()).window != event.window)
        return false;
    auto *strip = qobject_cast<QVThumbnailStrip *>(receiver.data());
    // A hidden strip still consumes the tail of its own sequence.
    auto *host = strip ? strip->parentWidget() : receiver.data();
    if (!host || !host->isVisible())
        return false;

    if (!inertia)
        shift = event.modifierFlags & NSEventModifierFlagShift;
    const QPointF delta(event.scrollingDeltaX, event.scrollingDeltaY);
    if (!std::isfinite(delta.x()) || !std::isfinite(delta.y()))
        return false;
    static const bool observe = qEnvironmentVariableIsSet("FOVELLE_QT_TRACKPAD");
    static const bool trace = qEnvironmentVariableIsSet("FOVELLE_PAN_TRACE");
    if (trace)
        qInfo().nospace() << qSetRealNumberPrecision(16)
                          << "FOVELLE_NSEVENT time=" << event.timestamp
                          << " dispatch=" << CACurrentMediaTime() << " delta=" << delta
                          << " phase=" << int(phase) << " momentum=" << int(momentum)
                          << " observe=" << observe;

    if (!observe) {
        const auto stage = end ? Qt::ScrollEnd
                : begin        ? Qt::ScrollBegin
                : inertia      ? Qt::ScrollMomentum
                               : Qt::ScrollUpdate;
        if (strip) {
            if (!start)
                position = host->mapFrom(receiver->window(), windowPoint(event));
            if (!end)
                CocoaPanClock::forWindow(host->window())->sustain();
            strip->trackpadScroll(position, cancel ? QPointF() : delta,
                                  start && !end ? Qt::ScrollBegin : stage);
        } else {
            auto *view = static_cast<QVGraphicsView *>(receiver.data());
            auto *target = view->comparison ? view->comparison->wheelTarget(view, stage) : view;
            if (target && !cancel) {
                auto *window = target->window();
                if (clock && clock->parent() != window)
                    clock.clear();
                const auto &presentation = target->nativePresentation();
                const bool paced = presentation.canPacePan() || presentation.canPaceQtPan();
                if (!clock && paced)
                    clock = CocoaPanClock::forWindow(window);
                if (clock && begin && paced)
                    clock->wake();
                if (clock) {
                    const double stamp = inertia ? event.timestamp : 0;
                    clock->eventSample = { arrival, int(momentum), stamp, event.timestamp,
                                           momentum == NSEventPhaseBegan };
                }
                target->trackpadPan(delta, shift, clock);
                // The final zero-delta packet can follow the last move
                // before the tick. Finish it on time, without retiming it.
                if (clock && inertia && end && clock->pendingSample.momentum)
                    clock->pendingSample.endsMomentum = true;
            }
#ifdef FOVELLE_PAN_TESTING
            if (target && CocoaPanObserver::active)
                CocoaPanObserver::active->input(target, event, arrival, shift,
                                                target->imageViewportRect(),
                                                target->nativePresentation().panFrameRequests);
#endif
        }
    }
    if (cancel || (end && inertia))
        receiver.clear();
    return !observe;
}
