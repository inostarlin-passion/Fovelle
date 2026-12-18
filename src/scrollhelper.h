#ifndef SCROLLHELPER_H
#define SCROLLHELPER_H

#include <QAbstractScrollArea>
#include <QScrollBar>

class ScrollHelper : public QObject
{
    Q_OBJECT
public:
    struct Parameters
    {
        QRect contentRect;
        QRect usableViewportRect;
        bool shouldConstrain;
        bool shouldCenter;
        bool useScrollbarLimits = false;
    };

    using GetParametersCallback = std::function<void(Parameters &)>;

    explicit ScrollHelper(QAbstractScrollArea *parent, GetParametersCallback getParametersCallback);

    enum class Motion { Pan, Layout };
    QPointF move(QPointF delta, Motion motion = Motion::Pan);
    void resetRounding();
    QPointF visualPosition() const;
    QPointF fractionalOffset() const;

    void constrain();

signals:
    void fractionalOffsetChanged();

private:
    void setRemainder(QPointF remainder);
    bool moving = false;
    static void calculateScrollRange(int contentDimension, int viewportDimension, int offset,
                                     bool shouldCenter, int &minValue, int &maxValue);

    static qreal calculateScrollDelta(qreal currentValue, int minValue, int maxValue,
                                      qreal proposedDelta);

    QScrollBar *hScrollBar;
    QScrollBar *vScrollBar;
    GetParametersCallback getParametersCallback;
    Motion lastMotion = Motion::Pan;
    QPointF lastMoveRoundingError;
};

#endif // SCROLLHELPER_H
