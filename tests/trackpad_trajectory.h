#pragma once

#include <QApplication>
#include <QGraphicsView>
#include <QPointingDevice>
#include <QScrollBar>
#include <QWheelEvent>

namespace TrackpadTrajectory {
inline QPoint position(QGraphicsView &view)
{
    return { view.horizontalScrollBar()->value(), view.verticalScrollBar()->value() };
}

inline bool scroll(QGraphicsView &view, QPoint pixels, QPoint angles, Qt::ScrollPhase phase)
{
    static const QPointingDevice touchpad("Trajectory", 42, QInputDevice::DeviceType::TouchPad,
                                          QPointingDevice::PointerType::Finger,
                                          QInputDevice::Capability::Scroll, 5, 0);
    const QPoint pivot(370, 240);
    QWheelEvent event(pivot, view.viewport()->mapToGlobal(pivot), pixels, angles, Qt::NoButton,
                      Qt::NoModifier, phase, false, Qt::MouseEventSynthesizedBySystem, &touchpad);
    return QApplication::sendEvent(view.viewport(), &event) && event.isAccepted();
}

struct Result
{
    qreal peak = 0;
    QPointF returnError;
    QPoint pan;
    qreal panPeak = 0;
    bool scaled = true;
    bool delivered = true;
};

// Keep the original image point as the reference for the entire out-and-back pinch.
template <class Zoom>
Result measure(QGraphicsView &view, QPoint pivot, Zoom zoom)
{
    Result result;
    const auto point = view.mapToScene(pivot);
    for (int i = 0; i < 240; ++i) {
        const auto before = view.transform().m11();
        const qreal factor = i < 120 ? 1.0003 : 1. / 1.0003;
        result.delivered &= zoom(factor);
        result.scaled &= qFuzzyCompare(view.transform().m11(), before * factor);
        result.returnError = view.viewportTransform().map(point) - pivot;
        result.peak =
                qMax(result.peak, qMax(qAbs(result.returnError.x()), qAbs(result.returnError.y())));
    }
    return result;
}

inline void pan(QGraphicsView &view, Result &result)
{
    const auto start = position(view);
    result.delivered &= scroll(view, { }, { }, Qt::ScrollBegin);
    for (int i = 1; i <= 64; ++i) {
        result.delivered &= scroll(view, { -1, -2 }, { -3, -5 }, Qt::ScrollUpdate);
        const QPointF error = position(view) - start - QPointF(1.5, 2.5) * i;
        result.panPeak = qMax(result.panPeak, qMax(qAbs(error.x()), qAbs(error.y())));
    }
    result.delivered &= scroll(view, { }, { }, Qt::ScrollEnd);
    result.pan = position(view) - start;
    qInfo() << "TRACKPAD_TRAJECTORY peak" << result.peak << "return" << result.returnError << "pan"
            << result.pan << "panPeak" << result.panPeak << "scaled" << result.scaled << "delivered"
            << result.delivered;
}
} // namespace TrackpadTrajectory
