#include "trackpad_input.h"
#include "cocoatrackpad.h"
#include <QWidget>
#include <QWindow>
#include <optional>
#import <AppKit/AppKit.h>

// CGEvent's pixel wheel constructor takes integers. Provide the fractional
// AppKit properties explicitly and dispatch through the real local monitor.
@interface FovelleScrollSample : NSEvent {
@public
    NSWindow *target;
    NSPoint point;
    QPointF delta;
    NSEventPhase finger, inertia;
    NSTimeInterval stamp;
    BOOL precise, shift;
    CGEventRef traceEvent;
}
@end

@implementation FovelleScrollSample
// Animation Hitches asks AppKit for the backing CGEvent during sendEvent:.
// A synthetic NSEvent has no initialized native type for AppKit to convert.
// Supply it lazily and keep the exact fractional deltas in the accessors below.
- (CGEventRef)CGEvent
{
    if (!traceEvent)
        traceEvent = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitPixel, 2,
                                                   qRound(delta.y()), qRound(delta.x()));
    return traceEvent;
}
- (void)dealloc
{
    if (traceEvent)
        CFRelease(traceEvent);
    [super dealloc];
}
- (NSEventType)type
{
    return NSEventTypeScrollWheel;
}
- (NSWindow *)window
{
    return target;
}
- (NSInteger)windowNumber
{
    return target.windowNumber;
}
- (NSPoint)locationInWindow
{
    return point;
}
- (BOOL)hasPreciseScrollingDeltas
{
    return precise;
}
- (NSEventPhase)phase
{
    return finger;
}
- (NSEventPhase)momentumPhase
{
    return inertia;
}
- (NSEventModifierFlags)modifierFlags
{
    return shift ? NSEventModifierFlagShift : 0;
}
- (CGFloat)scrollingDeltaX
{
    return delta.x();
}
- (CGFloat)scrollingDeltaY
{
    return delta.y();
}
- (NSTimeInterval)timestamp
{
    return stamp > 0 ? stamp : NSProcessInfo.processInfo.systemUptime;
}
@end

bool sendScrollSample(QWidget *widget, QPointF delta, Qt::ScrollPhase phase, bool shift,
                      bool cancel, bool precise, std::optional<QPoint> position,
                      ScrollBoundary boundary, double timestamp)
{
    auto *root = widget->window();
    NSView *view = reinterpret_cast<NSView *>(root->windowHandle()->winId());
    auto *sample = [[FovelleScrollSample alloc] init];
    sample->target = view.window;
    const QPoint p = widget->mapTo(root, position.value_or(widget->rect().center()));
    sample->point = [view convertPoint:NSMakePoint(p.x(), p.y()) toView:nil];
    sample->delta = delta;
    sample->stamp = timestamp;
    sample->precise = precise;
    sample->shift = shift;
    if (boundary == ScrollBoundary::MayBegin)
        sample->finger = NSEventPhaseMayBegin;
    else if (boundary == ScrollBoundary::MomentumBegin)
        sample->inertia = NSEventPhaseBegan;
    else if (boundary == ScrollBoundary::MomentumEnd)
        sample->inertia = NSEventPhaseEnded;
    else if (phase == Qt::ScrollMomentum)
        sample->inertia = NSEventPhaseChanged;
    else if (phase == Qt::ScrollBegin)
        sample->finger = NSEventPhaseBegan;
    else if (phase == Qt::ScrollUpdate)
        sample->finger = NSEventPhaseChanged;
    else if (phase == Qt::ScrollEnd)
        sample->finger = cancel ? NSEventPhaseCancelled : NSEventPhaseEnded;

    // Inspect rejected samples directly so a synthetic test event never
    // triggers unrelated native controls.
    bool handled = true;
    if (!precise || phase == Qt::NoScrollPhase || widget->inherits("QScrollBar"))
        handled = CocoaTrackpad().handle(sample);
    else
        [NSApp sendEvent:sample];
    [sample release];
    return handled;
}
