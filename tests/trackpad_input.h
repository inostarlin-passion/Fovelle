#pragma once

#include <QPointF>
#include <optional>

class QWidget;

enum class ScrollBoundary { None, MayBegin, MomentumBegin, MomentumEnd };

bool sendScrollSample(QWidget *widget, QPointF delta, Qt::ScrollPhase phase, bool shift = false,
                      bool cancel = false, bool precise = true,
                      std::optional<QPoint> position = { },
                      ScrollBoundary boundary = ScrollBoundary::None, double timestamp = 0);

inline bool sendBoundary(QWidget *widget, ScrollBoundary boundary, QPointF delta = { })
{
    return sendScrollSample(widget, delta, Qt::ScrollMomentum, false, false, true, { }, boundary);
}
