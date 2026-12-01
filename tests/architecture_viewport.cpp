#include "viewportpolicy.h"
#include <QtTest>
#include <limits>

class ArchitectureViewport : public QObject
{
    Q_OBJECT

private slots:
    void zoomInputAndLayout()
    {
        QCOMPARE(ZoomPolicy::boundedZoomLevel(1.0), 1.0);
        QCOMPARE(ZoomPolicy::boundedZoomLevel(std::numeric_limits<double>::infinity()),
                 Qv::MaximumZoomLevel);
        QCOMPARE(ZoomPolicy::projectZoomAnchor(QRectF(0, 0, 10, 20), QPointF(-3, 90)),
                 QPointF(0, 20));
        QCOMPARE(ViewportInput::wheelZoomFactor(120, 1.25, false), 1.25);
        QCOMPARE(ViewportInput::wheelZoomFactor(-120, 1.25, false), 0.8);
        const QRectF scene = ViewportLayout::sceneRect(QRectF(0, 0, 80, 200), QTransform(),
                                                       QSizeF(100, 100), 0, 10, true, true);
        QCOMPARE(scene, QRectF(-5, 0, 85, 200));
    }
};

QTEST_APPLESS_MAIN(ArchitectureViewport)
#include "architecture_viewport.moc"
