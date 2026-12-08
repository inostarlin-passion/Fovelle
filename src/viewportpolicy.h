#ifndef VIEWPORTPOLICY_H
#define VIEWPORTPOLICY_H

#include "qvnamespace.h"
#include <QRectF>
#include <QTransform>

class AxisLocker;

namespace ZoomPolicy {
qreal containedFitScale(const QSizeF &content, const QSize &viewport);
qreal fillScale(const QSizeF &content, const QSize &viewport, int scrollBarExtent);
qreal boundedZoomLevel(qreal level);
bool zoomLevelsEquivalent(qreal lhs, qreal rhs);
bool shouldDisplaySmallImageAtOneToOne(const QSizeF &imageSize, const QSize &viewportSize,
                                       bool settingEnabled, Qv::WindowResizeMode windowResizeMode);
QPointF projectZoomAnchor(const QRectF &imageViewportRect, const QPointF &requested);
QPointF projectZoomAnchorForTarget(const QRectF &currentImageViewportRect,
                                   const QSizeF &targetImageSize,
                                   const QRectF &targetUsableViewportRect,
                                   const QPointF &requestedViewportPoint,
                                   bool centerSmallerImage = true);
} // namespace ZoomPolicy

namespace ViewportLayout {
QRectF sceneRect(const QRectF &sceneRect, const QTransform &displayTransform, QSizeF available,
                 int obscuredHeight, int extent, bool autoHorizontal, bool autoVertical);
}

namespace ViewportInput {
qreal wheelZoomFactor(int wheelDelta, qreal zoomMultiplier, bool useFractionalSteps);
qreal nativeGestureZoomFactor(qreal value);
QPointF nativeGesturePanScrollDelta(const QPointF &delta, bool isRightToLeft);

struct WheelAction
{
    Qv::ViewportScrollAction action;
    QPoint delta;
};
WheelAction wheelAction(Qv::ViewportScrollAction horizontalAction,
                        Qv::ViewportScrollAction verticalAction, const QPoint &angleDelta,
                        Qt::ScrollPhase phase, AxisLocker &axisLocker);
} // namespace ViewportInput

#endif
