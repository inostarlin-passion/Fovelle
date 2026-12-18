#include "scrollhelper.h"

#include <QScrollArea>
#include <QScrollBar>
#include <QtTest>

class ScrollHelperTests : public QObject
{
    Q_OBJECT

private slots:
    void testFractionalStart();
    void testContinuousPosition();
    void testMinimumEdgesAreHardClamped();
    void testMaximumEdgesAreHardClamped();
    void testEdgePositionDoesNotReboundAfterRelease();
    void testInteriorDragPreservesExactMovement();
    void testUnconstrainedModeRemainsUnbounded();
};

class ScrollHelperTestHarness
{
public:
    ScrollHelper::Parameters parameters{ QRect(0, 0, 1600, 900), QRect(0, 0, 600, 400), true,
                                         true };
    QScrollArea scrollArea;
    ScrollHelper helper;

    ScrollHelperTestHarness()
        : helper(&scrollArea, [this](ScrollHelper::Parameters &output) { output = parameters; })
    {
        // Keep the widget ranges wider than the image's valid ranges. This
        // makes any helper-level overshoot observable instead of letting
        // QScrollBar silently clamp it first.
        scrollArea.horizontalScrollBar()->setRange(-2000, 2000);
        scrollArea.verticalScrollBar()->setRange(-2000, 2000);
    }

    void setPosition(const int horizontal, const int vertical)
    {
        scrollArea.horizontalScrollBar()->setValue(horizontal);
        scrollArea.verticalScrollBar()->setValue(vertical);
    }
};

void ScrollHelperTests::testContinuousPosition()
{
    ScrollHelperTestHarness h;
    h.setPosition(200, 200);
    QPointF expected(200, 200);
    for (qreal step : { 0.1, 0.25, -0.4, 0.5, -0.75, 1.25, -2.5 }) {
        const QPointF delta(step, -step);
        for (int i = 0; i < 7; ++i) {
            expected += delta;
            QCOMPARE(h.helper.move(delta), delta);
            QCOMPARE(h.helper.visualPosition(), expected);
            h.helper.constrain();
            QCOMPARE(h.helper.visualPosition(), expected);
        }
    }
    h.setPosition(0, 500);
    QCOMPARE(h.helper.visualPosition(), QPointF(0, 500));
    h.helper.move({ .2, -.2 });
    QCOMPARE(h.helper.move({ -5, 5 }), QPointF(-.2, .2));
    QCOMPARE(h.helper.visualPosition(), QPointF(0, 500));
    h.helper.move({ .1, -.1 });
    QCOMPARE(h.helper.visualPosition(), QPointF(.1, 499.9));
    h.helper.move({ .2, -.2 }, ScrollHelper::Motion::Layout);
    QCOMPARE(h.helper.visualPosition(), QPointF(0, 500));
    h.parameters.shouldConstrain = false;
    h.setPosition(2000, -2000);
    QCOMPARE(h.helper.move({ .3, -.3 }), QPointF());
    h.helper.move({ -.1, .1 });
    QCOMPARE(h.helper.visualPosition(), QPointF(1999.9, -1999.9));
}

void ScrollHelperTests::testFractionalStart()
{
    for (int start : { -200, 0, 200 }) {
        for (int direction : { -1, 1 }) {
            ScrollHelperTestHarness harness;
            harness.parameters.shouldConstrain = false;
            harness.setPosition(start, start);
            auto *x = harness.scrollArea.horizontalScrollBar();
            auto *y = harness.scrollArea.verticalScrollBar();
            harness.helper.move({ 0.5 * direction, -0.5 * direction });
            QCOMPARE(x->value(), start + direction);
            QCOMPARE(y->value(), start - direction);
            harness.helper.constrain();
            QCOMPARE(x->value(), start + direction);
            QCOMPARE(y->value(), start - direction);
            harness.helper.move({ direction * 1.0, 0 });
            QCOMPARE(x->value(), start + 2 * direction);
            QCOMPARE(y->value(), start - direction);
            harness.helper.move({ -1.0 * direction, 0 });
            QCOMPARE(x->value(), start + direction);
            harness.helper.move({ -0.5 * direction, 0.5 * direction });
            QCOMPARE(x->value(), start);
            QCOMPARE(y->value(), start);
        }
    }
    ScrollHelperTestHarness harness;
    harness.setPosition(200, 200);
    harness.helper.move({ -0.5, 0.5 }, ScrollHelper::Motion::Layout);
    const int before = harness.scrollArea.horizontalScrollBar()->value();
    harness.helper.move({ 0.5, 0 });
    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), before + 1);
    harness.helper.resetRounding();
    harness.setPosition(0, 500);
    harness.helper.move({ -0.5, 0.5 });
    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 0);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 500);
    harness.helper.move({ 0.5, -0.5 });
    harness.helper.constrain();
    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 1);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 499);
}

// AC-RB-MIN-EDGE
// Test purpose: verify an image pan that reaches the top-left boundary stops
// at the calculated minimum on both axes without exposing a rubber band.
// Preconditions: a ScrollHelper has a 1600x900 content rect, a 600x400
// usable viewport, constrained positioning enabled, and observable scrollbar
// ranges wider than the valid image range.
// Input data: current scroll position (0, 0) and drag delta (-120, -80).
// Steps: move the helper past both minimum edges and invoke the normal
// post-drag constraint path.
// Expected result: both values remain exactly at the calculated minimum,
// (0, 0), immediately and after the constraint call.
// Postcondition: the helper harness and its scroll area are destroyed.
void ScrollHelperTests::testMinimumEdgesAreHardClamped()
{
    ScrollHelperTestHarness harness;
    harness.setPosition(0, 0);

    harness.helper.move(QPointF(-120.0, -80.0));

    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 0);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 0);

    harness.helper.constrain();
    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 0);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 0);
}

// AC-RB-MAX-EDGE
// Test purpose: verify an image pan that reaches the bottom-right boundary
// stops at the calculated maximum on both axes without overshooting.
// Preconditions: the same constrained helper harness as the minimum-edge
// case; its valid ranges are horizontal [0, 1000] and vertical [0, 500].
// Input data: current scroll position (1000, 500) and drag delta (120, 80).
// Steps: move the helper past both maximum edges and invoke the normal
// post-drag constraint path.
// Expected result: both values remain exactly at (1000, 500) immediately and
// after the constraint call.
// Postcondition: the helper harness and its scroll area are destroyed.
void ScrollHelperTests::testMaximumEdgesAreHardClamped()
{
    ScrollHelperTestHarness harness;
    harness.setPosition(1000, 500);

    harness.helper.move(QPointF(120.0, 80.0));

    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 1000);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 500);

    harness.helper.constrain();
    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 1000);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 500);
}

// AC-RB-NO-RETURN-ANIMATION
// Test purpose: verify releasing a drag does not schedule a delayed return
// animation after an edge attempt.
// Preconditions: a constrained helper harness starts at the minimum edge and
// the scrollbar ranges make any illegal intermediate value observable.
// Input data: drag delta (-120, -80), followed by constrain() and a 350ms
// event-loop interval longer than the former 250ms rebound animation.
// Steps: record valueChanged counts, move past the edge, call constrain(),
// wait for the former animation window, and inspect values and signal counts.
// Expected result: values stay at (0, 0) and no valueChanged signal is emitted
// after the synchronous clamp/constraint path completes.
// Postcondition: no active helper timer remains and the harness is destroyed.
void ScrollHelperTests::testEdgePositionDoesNotReboundAfterRelease()
{
    ScrollHelperTestHarness harness;
    harness.setPosition(0, 0);
    QSignalSpy horizontalChanges(harness.scrollArea.horizontalScrollBar(),
                                 &QScrollBar::valueChanged);
    QSignalSpy verticalChanges(harness.scrollArea.verticalScrollBar(), &QScrollBar::valueChanged);

    harness.helper.move(QPointF(-120.0, -80.0));
    harness.helper.constrain();
    const int horizontalChangesAfterConstraint = horizontalChanges.count();
    const int verticalChangesAfterConstraint = verticalChanges.count();

    QTest::qWait(350);

    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 0);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 0);
    QCOMPARE(horizontalChanges.count(), horizontalChangesAfterConstraint);
    QCOMPARE(verticalChanges.count(), verticalChangesAfterConstraint);
}

// AC-RB-INTERIOR-MOTION
// Test purpose: verify removing edge resistance does not alter normal image
// movement while the pointer remains inside both scroll ranges.
// Preconditions: a constrained helper harness starts at (300, 200), away
// from all image edges.
// Input data: drag delta (-75, 65).
// Steps: move the helper once, invoke constrain(), wait through the former
// animation duration, and compare the resulting values with exact arithmetic.
// Expected result: the final position is (225, 265) throughout; no movement
// is scaled or corrected when the proposed position is valid.
// Postcondition: the helper harness and its scroll area are destroyed.
void ScrollHelperTests::testInteriorDragPreservesExactMovement()
{
    ScrollHelperTestHarness harness;
    harness.setPosition(300, 200);

    harness.helper.move(QPointF(-75.0, 65.0));

    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 225);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 265);

    harness.helper.constrain();
    QTest::qWait(350);

    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), 225);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), 265);
}

// AC-RB-CONSTRAINT-OPT-OUT
// Test purpose: verify the existing unconstrained-position setting still
// permits deliberate scrolling beyond the image edges.
// Preconditions: the helper harness has constrained positioning disabled and
// starts at (0, 0).
// Input data: drag delta (-120, -80).
// Steps: move past the minimum edge, invoke constrain(), and inspect values.
// Expected result: values remain (-120, -80); disabling the image constraint
// is not silently converted into hard clamping by this fix.
// Postcondition: the helper harness and its scroll area are destroyed.
void ScrollHelperTests::testUnconstrainedModeRemainsUnbounded()
{
    ScrollHelperTestHarness harness;
    harness.parameters.shouldConstrain = false;
    harness.setPosition(0, 0);

    harness.helper.move(QPointF(-120.0, -80.0));
    harness.helper.constrain();

    QCOMPARE(harness.scrollArea.horizontalScrollBar()->value(), -120);
    QCOMPARE(harness.scrollArea.verticalScrollBar()->value(), -80);
}

QTEST_MAIN(ScrollHelperTests)
#include "tst_scrollhelper.moc"
