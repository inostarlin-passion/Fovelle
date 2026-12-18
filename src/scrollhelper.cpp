#include "scrollhelper.h"
#include <cmath>
#include <QScopedValueRollback>

ScrollHelper::ScrollHelper(QAbstractScrollArea *parent, GetParametersCallback getParametersCallback)
    : QObject(parent)
{
    hScrollBar = parent->horizontalScrollBar();
    vScrollBar = parent->verticalScrollBar();
    this->getParametersCallback = getParametersCallback;
    // External positions (scrollbar drag, restored session, range clamp)
    // replace the fractional position on that axis.
    connect(hScrollBar, &QScrollBar::valueChanged, this, [this] {
        if (!moving)
            setRemainder({ 0, lastMoveRoundingError.y() });
    });
    connect(vScrollBar, &QScrollBar::valueChanged, this, [this] {
        if (!moving)
            setRemainder({ lastMoveRoundingError.x(), 0 });
    });
}

QPointF ScrollHelper::fractionalOffset() const
{
    return lastMotion == Motion::Pan ? lastMoveRoundingError : QPointF();
}

QPointF ScrollHelper::visualPosition() const
{
    return QPointF(hScrollBar->value(), vScrollBar->value()) + fractionalOffset();
}

void ScrollHelper::resetRounding()
{
    setRemainder({ });
}

void ScrollHelper::setRemainder(QPointF remainder)
{
    const auto before = fractionalOffset();
    lastMoveRoundingError = remainder;
    if (before.x() != fractionalOffset().x() || before.y() != fractionalOffset().y())
        emit fractionalOffsetChanged();
}

QPointF ScrollHelper::move(QPointF delta, Motion motion)
{
    Parameters p;
    getParametersCallback(p);
    if (!p.contentRect.isValid() || !p.usableViewportRect.isValid())
        return { };

    // A resize or centering operation can leave half a pixel behind.
    // A new pan starts at the position actually shown to the user.
    if (motion != lastMotion) {
        resetRounding();
        lastMotion = motion;
    }
    bool isRightToLeft = hScrollBar->isRightToLeft();
    int hMin, hMax, vMin, vMax;
    calculateScrollRange(p.contentRect.width(), p.usableViewportRect.width(),
                         isRightToLeft ? hScrollBar->minimum() + hScrollBar->maximum()
                                         + p.usableViewportRect.width() - p.contentRect.left()
                                         - p.contentRect.width()
                                       : p.contentRect.left(),
                         p.shouldCenter, hMin, hMax);
    calculateScrollRange(p.contentRect.height(), p.usableViewportRect.height(),
                         p.contentRect.top() - p.usableViewportRect.top(), p.shouldCenter, vMin,
                         vMax);
    if (p.useScrollbarLimits) {
        hMin = qBound(hScrollBar->minimum(), hMin, hScrollBar->maximum());
        hMax = qBound(hScrollBar->minimum(), hMax, hScrollBar->maximum());
        vMin = qBound(vScrollBar->minimum(), vMin, vScrollBar->maximum());
        vMax = qBound(vScrollBar->minimum(), vMax, vScrollBar->maximum());
    }
    const QPoint position(hScrollBar->value(), vScrollBar->value());
    const QPointF scrollLocation = position + lastMoveRoundingError;
    qreal scrollDeltaX = delta.x();
    qreal scrollDeltaY = delta.y();
    if (p.shouldConstrain) {
        scrollDeltaX = calculateScrollDelta(scrollLocation.x(), hMin, hMax, scrollDeltaX);
        scrollDeltaY = calculateScrollDelta(scrollLocation.y(), vMin, vMax, scrollDeltaY);
    }
    if (motion == Motion::Pan) {
        scrollDeltaX = calculateScrollDelta(scrollLocation.x(), hScrollBar->minimum(),
                                            hScrollBar->maximum(), scrollDeltaX);
        scrollDeltaY = calculateScrollDelta(scrollLocation.y(), vScrollBar->minimum(),
                                            vScrollBar->maximum(), scrollDeltaY);
    }
    const QPointF applied(scrollDeltaX, scrollDeltaY);
    const QPointF pending = applied + lastMoveRoundingError;
    const auto target = [motion](int current, qreal change, qreal accumulated) {
        if (motion == Motion::Layout) {
            const qreal location = current + accumulated;
            return qAbs(location) == 0.5 ? 0 : qRound(location);
        }
        // Round relative motion so both signs of a first half-step move.
        // Whole steps, including zero and reversals, keep any half-step in reserve.
        const auto step = change == std::trunc(change) ? change : qreal(qRound64(accumulated));
        return qRound(current + step);
    };
    const QPoint next(target(position.x(), scrollDeltaX, pending.x()),
                      target(position.y(), scrollDeltaY, pending.y()));
    QScopedValueRollback<bool> writing(moving, true);
    hScrollBar->setValue(next.x());
    vScrollBar->setValue(next.y());
    setRemainder(pending - (QPointF(next) - position));
    return applied;
}

void ScrollHelper::constrain()
{
    // Re-evaluate the range after a scene or viewport change. move() now
    // clamps directly, so constraining never needs a rebound animation.
    move(QPointF(), lastMotion);
}

void ScrollHelper::calculateScrollRange(int contentDimension, int viewportDimension, int offset,
                                        bool shouldCenter, int &minValue, int &maxValue)
{
    int overflow = contentDimension - viewportDimension;
    if (overflow >= 0) {
        minValue = offset;
        maxValue = overflow + offset;
    } else if (shouldCenter) {
        minValue = overflow / 2 + offset;
        maxValue = minValue;
    } else {
        minValue = overflow + offset;
        maxValue = offset;
    }
}

qreal ScrollHelper::calculateScrollDelta(qreal currentValue, int minValue, int maxValue,
                                         qreal proposedDelta)
{
    // A constrained image must stop at its edge. The previous implementation
    // deliberately returned a fraction of an out-of-range delta and animated
    // it back later, which produced the rubber-band effect during a drag.
    return qBound(static_cast<qreal>(minValue) - currentValue, proposedDelta,
                  static_cast<qreal>(maxValue) - currentValue);
}
