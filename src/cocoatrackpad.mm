#include "cocoatrackpad.h"
#include "qvgraphicsview.h"
#include "qvcomparison.h"
#include "qvthumbnailstrip.h"
#include <QApplication>
#include <cmath>
#include <memory>
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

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
            strip->trackpadScroll(position, cancel ? QPointF() : delta,
                                  start && !end ? Qt::ScrollBegin : stage);
        } else {
            auto *view = static_cast<QVGraphicsView *>(receiver.data());
            auto *target = view->comparison ? view->comparison->wheelTarget(view, stage) : view;
            if (target && !cancel)
                target->trackpadPan(delta, shift);
        }
    }
    if (cancel || (end && inertia))
        receiver.clear();
    return !observe;
}
