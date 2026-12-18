#include "cocoatrackpad.h"
#include "qvgraphicsview.h"
#include "qvcomparison.h"
#include <QApplication>
#include <cmath>
#include <memory>
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

namespace {
QVGraphicsView *imageAt(NSEvent *event, QPoint &viewportPoint)
{
    NSView *content = event.window.contentView;
    auto *root = QWidget::find(reinterpret_cast<WId>(content));
    if (!root || !root->isEnabled() || !root->isVisible())
        return nullptr;
    const auto point = [content convertPoint:event.locationInWindow fromView:nil];
    const QPoint position(qFloor(point.x), qFloor(point.y));
    auto *hit = root->childAt(position);
    auto *view = hit ? qobject_cast<QVGraphicsView *>(hit->parentWidget()) : nullptr;
    if (!view || hit != view->viewport() || !hit->isEnabled()
        || !view->getCurrentFileDetails().isPixmapLoaded)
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

    // Keep the original viewport across pane crossings and the gap between
    // finger lift and momentum. A gesture starting on a control stays there.
    if (begin || (!scrolling && !inertia)) {
        QPoint position;
        receiver = imageAt(event, position);
        if (receiver && !receiver->getUsableViewportRect().contains(position))
            receiver.clear();
    }
    scrolling = !end;
    if (!receiver || !receiver->isVisible() || !receiver->isEnabled()
        || reinterpret_cast<NSView *>(receiver->window()->winId()).window != event.window)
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
        auto *target = receiver->comparison ? receiver->comparison->wheelTarget(receiver, stage)
                                            : receiver.data();
        if (target && !cancel)
            target->trackpadPan(delta, shift);
    }
    if (cancel || (end && inertia))
        receiver.clear();
    return !observe;
}
