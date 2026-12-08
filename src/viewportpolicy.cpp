#include "viewportpolicy.h"
#include "axislocker.h"
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <limits>

namespace ZoomPolicy {
// QGraphicsView compares floating-point scene bounds before computing
// integer scrollbar ranges. Leave room for transform and inset rounding.
constexpr qreal roundingMargin = 1.0 - 8.0 * std::numeric_limits<qreal>::epsilon();

qreal containedFitScale(const QSizeF &content, const QSize &viewport)
{
    return qMin(viewport.width() / content.width(), viewport.height() / content.height())
            * roundingMargin;
}

qreal fillScale(const QSizeF &content, const QSize &viewport, const int scrollBarExtent)
{
    const qreal widthScale = viewport.width() / content.width();
    const qreal heightScale = viewport.height() / content.height();

    // The shorter image axis fits the space left by the other axis's bar.
    // Near matching aspect ratios can fit without enough overflow for a bar.
    if (heightScale > widthScale)
        return qMax(widthScale, (viewport.height() - scrollBarExtent) / content.height())
                * roundingMargin;
    return qMax(heightScale, (viewport.width() - scrollBarExtent) / content.width())
            * roundingMargin;
}

qreal boundedZoomLevel(const qreal requestedLevel)
{
    if (std::isnan(requestedLevel))
        return Qv::MinimumZoomLevel;
    return std::clamp(requestedLevel, Qv::MinimumZoomLevel, Qv::MaximumZoomLevel);
}

bool zoomLevelsEquivalent(const qreal lhs, const qreal rhs)
{
    const qreal tolerance = qMax(1.0, qMax(qAbs(lhs), qAbs(rhs))) * 1e-9;
    return qAbs(lhs - rhs) <= tolerance;
}

bool shouldDisplaySmallImageAtOneToOne(const QSizeF &imageSize, const QSize &viewportSize,
                                       const bool settingEnabled,
                                       const Qv::WindowResizeMode windowResizeMode)
{
    return settingEnabled && windowResizeMode == Qv::WindowResizeMode::Never && !imageSize.isEmpty()
            && !viewportSize.isEmpty() && imageSize.width() <= viewportSize.width()
            && imageSize.height() <= viewportSize.height();
}

QPointF projectZoomAnchor(const QRectF &imageViewportRect, const QPointF &requestedViewportPoint)
{
    if (!imageViewportRect.isValid() || imageViewportRect.isEmpty())
        return requestedViewportPoint;

    return QPointF(
            qBound(imageViewportRect.left(), requestedViewportPoint.x(), imageViewportRect.right()),
            qBound(imageViewportRect.top(), requestedViewportPoint.y(),
                   imageViewportRect.bottom()));
}

QPointF projectZoomAnchorForTarget(const QRectF &currentImageViewportRect,
                                   const QSizeF &targetImageSize,
                                   const QRectF &targetUsableViewportRect,
                                   const QPointF &requestedViewportPoint,
                                   const bool centerSmallerImage)
{
    const QPointF requested = projectZoomAnchor(currentImageViewportRect, requestedViewportPoint);
    if (!currentImageViewportRect.isValid() || currentImageViewportRect.isEmpty()
        || targetImageSize.isEmpty() || !targetUsableViewportRect.isValid()
        || targetUsableViewportRect.isEmpty())
        return requested;

    const auto projectAxis =
            [centerSmallerImage](const qreal oldOrigin, const qreal oldSize, const qreal targetSize,
                                 const qreal viewportOrigin, const qreal viewportSize,
                                 const qreal requestedAnchor) {
                if (oldSize <= 0.0 || targetSize <= 0.0 || viewportSize <= 0.0)
                    return requestedAnchor;

                const qreal ratio = targetSize / oldSize;
                if (qFuzzyCompare(ratio, 1.0))
                    return requestedAnchor;

                qreal minimumOrigin;
                qreal maximumOrigin;
                if (targetSize > viewportSize) {
                    minimumOrigin = viewportOrigin + viewportSize - targetSize;
                    maximumOrigin = viewportOrigin;
                } else if (centerSmallerImage) {
                    const qreal centeredOrigin = viewportOrigin + (viewportSize - targetSize) / 2.0;
                    minimumOrigin = centeredOrigin;
                    maximumOrigin = centeredOrigin;
                } else {
                    minimumOrigin = viewportOrigin;
                    maximumOrigin = viewportOrigin + viewportSize - targetSize;
                }

                // If a is the old viewport coordinate of the scene point to preserve,
                // the target image origin is
                //   o1 = (1 - target/old) * a + (target/old) * o0.
                // Invert that affine map and clamp the requested point to its
                // feasible interval. This is the Euclidean projection onto a box.
                const qreal slope = 1.0 - ratio;
                if (qFuzzyIsNull(slope))
                    return requestedAnchor;
                const qreal first = (minimumOrigin - ratio * oldOrigin) / slope;
                const qreal second = (maximumOrigin - ratio * oldOrigin) / slope;
                return qBound(qMin(first, second), requestedAnchor, qMax(first, second));
            };

    return QPointF(projectAxis(currentImageViewportRect.left(), currentImageViewportRect.width(),
                               targetImageSize.width(), targetUsableViewportRect.left(),
                               targetUsableViewportRect.width(), requested.x()),
                   projectAxis(currentImageViewportRect.top(), currentImageViewportRect.height(),
                               targetImageSize.height(), targetUsableViewportRect.top(),
                               targetUsableViewportRect.height(), requested.y()));
}
} // namespace ZoomPolicy

namespace ViewportLayout {
QRectF sceneRect(const QRectF &sceneRect, const QTransform &displayTransform, QSizeF available,
                 int obscuredHeight, int extent, bool autoHorizontal, bool autoVertical)
{
    const QSizeF image = displayTransform.mapRect(sceneRect).size();
    available.rheight() -= obscuredHeight;

    // Qt calculates ranges with space reserved for a cross-axis scrollbar,
    // but AlignCenter still uses the full size. Center any fitting axis
    // ourselves so the far edge cannot end up outside the real viewport.
    const bool needsHorizontal = autoHorizontal && image.width() > available.width();
    const bool needsVertical = autoVertical && image.height() > available.height();
    if (needsHorizontal)
        available.rheight() -= extent;
    if (needsVertical)
        available.rwidth() -= extent;

    // If a bar induces overflow in the other direction, neither axis has
    // any room for centering. On a fitting axis the leading half of the free
    // space stays within the range budget. The titlebar inset also lets a
    // vertically overflowing image reach the visible top at its minimum.
    const QPointF leadingPadding(qMax(0.0, (available.width() - image.width()) / 2.0),
                                 obscuredHeight
                                         + qMax(0.0, (available.height() - image.height()) / 2.0));
    // Quarter turns and flips can map screen left/top to any scene edge.
    const QTransform inverse = displayTransform.inverted();
    const QPointF scenePadding = inverse.map(-leadingPadding) - inverse.map(QPointF());
    return sceneRect.adjusted(qMin(0.0, scenePadding.x()), qMin(0.0, scenePadding.y()),
                              qMax(0.0, scenePadding.x()), qMax(0.0, scenePadding.y()));
}
} // namespace ViewportLayout

namespace ViewportInput {
qreal wheelZoomFactor(const int wheelDelta, const qreal zoomMultiplier,
                      const bool useFractionalSteps)
{
    if (wheelDelta == 0)
        return 1.0;

    const qreal wheelSteps = useFractionalSteps ? static_cast<qreal>(wheelDelta) / 120.0
                                                : (wheelDelta > 0 ? 1.0 : -1.0);
    return qPow(zoomMultiplier, wheelSteps);
}

qreal nativeGestureZoomFactor(const qreal value)
{
    return qMax(0.01, 1.0 + value);
}

QPointF nativeGesturePanScrollDelta(const QPointF &delta, const bool isRightToLeft)
{
    return QPointF(-delta.x() * (isRightToLeft ? -1.0 : 1.0), -delta.y());
}

WheelAction wheelAction(Qv::ViewportScrollAction horizontalAction,
                        Qv::ViewportScrollAction verticalAction, const QPoint &angleDelta,
                        Qt::ScrollPhase phase, AxisLocker &axisLocker)
{
    const bool hasHorizontalAction = horizontalAction != Qv::ViewportScrollAction::None;
    const bool hasVerticalAction = verticalAction != Qv::ViewportScrollAction::None;
    if (!hasHorizontalAction && !hasVerticalAction)
        return { Qv::ViewportScrollAction::None, { } };
    const QPoint baseDelta = hasHorizontalAction && !hasVerticalAction ? QPoint(angleDelta.x(), 0)
            : !hasHorizontalAction && hasVerticalAction                ? QPoint(0, angleDelta.y())
                                                                       : angleDelta;
    const QPoint effectiveDelta =
            horizontalAction == verticalAction && Qv::scrollActionIsSelfCompatible(horizontalAction)
            ? baseDelta
            : axisLocker.filterMovement(baseDelta, phase, hasHorizontalAction != hasVerticalAction);
    const Qv::ViewportScrollAction effectiveAction = effectiveDelta.x() != 0 ? horizontalAction
            : effectiveDelta.y() != 0                                        ? verticalAction
                                      : Qv::ViewportScrollAction::None;
    return { effectiveAction, effectiveDelta };
}
} // namespace ViewportInput
