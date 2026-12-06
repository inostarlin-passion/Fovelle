#include "axislocker.h"
#include <QDebug>
#include <QPoint>

AxisLocker::AxisLocker()
{
    autoResetDuration = 125;
}

QPoint AxisLocker::filterMovement(const QPoint delta, const Qt::ScrollPhase phase,
                                  const bool isUniAxis)
{
    const bool isRealMovement = phase == Qt::NoScrollPhase || phase == Qt::ScrollUpdate;
    const bool wheelChangedAxis = lastEvent.isValid() && phase == Qt::NoScrollPhase
            && ((horizontalLock && delta.x() == 0 && delta.y() != 0)
                || (verticalLock && delta.y() == 0 && delta.x() != 0));

    if (!lastEvent.isValid() || wheelChangedAxis
        || (isRealMovement && lastEvent.elapsed() >= autoResetDuration)) {
        swallowedDelta = { };
        horizontalLock = false;
        verticalLock = false;
        customData = { };
    }

    if (isRealMovement) {
        lastEvent.restart();
    }

    if (horizontalLock) {
        return { delta.x(), 0 };
    }

    if (verticalLock) {
        return { 0, delta.y() };
    }

    swallowedDelta += delta;

    const int absX = qAbs(swallowedDelta.x());
    const int absY = qAbs(swallowedDelta.y());
    const int threshold = isUniAxis ? 1 : lockMovementDistance;

    if (absX >= threshold && absX > absY) {
        horizontalLock = true;
        return { swallowedDelta.x(), 0 };
    }

    if (absY >= threshold && absY > absX) {
        verticalLock = true;
        return { 0, swallowedDelta.y() };
    }

    return { };
}

void AxisLocker::reset()
{
    lastEvent.invalidate();
}

void AxisLocker::setCustomData(const QVariant &data)
{
    customData = data;
}

QVariant AxisLocker::getCustomData() const
{
    return customData;
}
