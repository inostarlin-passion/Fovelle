#pragma once

#include <QPointF>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

// The boundary uses media time. AppKit stamps are only compared with
// other AppKit stamps, including the last moving finger at lift-off.
struct PanFrame
{
    double boundary = 0, period = 0;
    double stamp = 0, firstStamp = 0;
    bool beginsMomentum = false, endsMomentum = false;
    QPointF fingerDelta = { };
    bool directPan = false;

    static PanFrame direct(double refresh, double interval, double now, double linkStart = 0,
                           double linkTarget = 0)
    {
        // Only use an observed turn containing this input. Do not extrapolate
        // a paused link, or let a stale NSScreen timestamp erase a pending pinch.
        const double period = linkTarget - linkStart;
        if (linkStart > 0 && linkStart <= now && now < linkTarget && std::isfinite(period))
            return { linkTarget + .5 * period, period };

        // AppKit may still report the previous refresh just after a tick.
        // Keep the same switch phase instead of cancelling the pending pose.
        const double age = now - refresh;
        if (!(refresh > 0 && interval > 0 && std::isfinite(interval) && age >= 0
              && age < 1.25 * interval))
            return { };
        if (age >= interval)
            refresh += interval;
        return { refresh + 1.5 * interval, interval };
    }
};

// Each image layer owns its history. The view and the model layer always
// receive the full native displacement. Only presentation is resampled.
class PanMotion
{
public:
    // Translation alone cannot describe an unexpired pinch keyframe.
    using Linear = std::array<double, 4>;
    struct Pose
    {
        double time;
        QPointF position;
        Linear linear;
    };

    // The compositor can still display any pose in this discrete hold.
    const std::vector<Pose> &heldPoses() const { return poses; }

    void reset()
    {
        poses.clear();
        last = { };
        lastDelta = { };
        restart({ });
    }

    // Qt paints one pose at a time. Its scrollbars already include the
    // endpoint, so only the unconsumed part belongs on the scene item.
    QPointF offsetAt(double time) const
    {
        for (auto it = poses.rbegin(); it != poses.rend(); ++it)
            if (it->time <= time)
                return it->position - poses.back().position;
        return { };
    }

    const std::vector<Pose> &update(double now, PanFrame frame, QPointF previous, QPointF next,
                                    Linear previousLinear = { 1, 0, 0, 1 },
                                    Linear nextLinear = { 1, 0, 0, 1 })
    {
        if (poses.empty() || poses.back().position != previous
            || poses.back().linear != previousLinear || poses.front().time > now)
            reset();

        const auto delta = next - previous;
        // Positive dot products tolerate off-axis jitter. Once the effective
        // motion reverses, no future sample on the old path remains useful.
        if (frame.directPan && (last.stamp > 0 || QPointF::dotProduct(delta, lastDelta) < 0)) {
            // Drop every future switch. If the previous contact has already
            // entered the compositor's half-turn, hold its model value until
            // our boundary. Removing that hold can erase both the peak and
            // the first step back when the transaction arrives early.
            const bool hold = last.directPan && last.boundary <= now + frame.period / 2;
            restart(delta);
            last = frame;
            lastDelta = delta;
            poses.clear();
            if (hold)
                poses.push_back({ now, previous, previousLinear });
            poses.push_back({ hold ? frame.boundary : now, next, nextLinear });
            return poses;
        }
        const double end = poses.empty() ? 0 : poses.back().time;
        const auto span = schedule(frame, end, delta);
        const double first = frame.boundary + span.offset * frame.period;
        if (end <= now) {
            poses.clear();
            poses.push_back({ now, previous, previousLinear });
        } else {
            // A same-key replacement must reproduce the entire unexpired
            // prefix, including the value held BEFORE the first switch.
            const auto future = std::find_if(poses.begin(), poses.end(),
                                             [now](const Pose &p) { return p.time > now; });
            poses.erase(poses.begin(), future - 1);
            poses.front().time = now;
            // The next contact, reversal or zoom must never queue behind
            // interpolated positions. Only keep switches before this turn.
            while (poses.size() > 1 && poses.back().time >= first - frame.period / 32)
                poses.pop_back();
        }
        // Consume the entire finger portion on its original boundary. Only
        // the known inertial part of a shared lift can span more refreshes.
        const QPointF from = poses.back().position + frame.fingerDelta;
        for (int i = 0; i + 1 < span.count; ++i) {
            const double t = double(i + 1) / span.count;
            const double fraction = span.count == 2 ? span.weight : span.ease ? t * (2 - t) : t;
            poses.push_back(
                    { first + i * frame.period, from + (next - from) * fraction, nextLinear });
        }
        // Assign the exact endpoint rather than accumulating rounded steps.
        poses.push_back({ first + (span.count - 1) * frame.period, next, nextLinear });
        last = frame;
        lastDelta = delta;
        return poses;
    }

private:
    struct Span
    {
        int offset = 0, count = 1;
        bool ease = false;
        double weight = .5;
    };

    // While packets alternate between one and two refreshes, consume
    // slightly more than half the pending distance on every regular turn.
    // This leaves less than one step in reserve at a constant speed.
    static constexpr double regularWeight = .55;
    static constexpr double recoveryStep = .05;
    static constexpr int maxTail = 8;

    void restart(QPointF delta)
    {
        blend = 1;
        holdUntil = 0;
        tailStride = 0;
        peak = { std::abs(delta.x()), std::abs(delta.y()) };
    }

    void burst(double boundary)
    {
        // Start recovering after a quarter second of steady motion.
        holdUntil = boundary + .25;
        blend = regularWeight;
    }

    static double extent(QPointF step) { return std::max(std::abs(step.x()), std::abs(step.y())); }

    static bool aligned(QPointF a, QPointF b) { return a.x() * b.x() >= 0 && a.y() * b.y() >= 0; }

    Span lift(const PanFrame &frame, QPointF delta)
    {
        const auto period = frame.period;
        if (frame.beginsMomentum && last.stamp == 0 && std::abs(last.period - period) < period / 32
            && std::abs(frame.boundary - last.boundary - period) < period / 32) {
            if (!frame.fingerDelta.isNull()) {
                const auto inertia = delta - frame.fingerDelta;
                if (!aligned(inertia, frame.fingerDelta) || inertia.isNull())
                    return { };
                burst(frame.boundary);
                // The finger already accounts for part of the first step.
                return { 0, 2, false, 1. / 3 };
            }
            // A short final finger step can also precede a burst at a
            // normal source interval. Split the first inertial step if
            // even half of it would exceed that finger step.
            const double interval = (frame.stamp - last.firstStamp) / period;
            const bool accelerating = interval > 1 + 1. / 16 && extent(delta) > extent(lastDelta);
            const bool surge = interval >= .75 && extent(delta) > 2 * extent(lastDelta);
            if (frame.stamp == frame.firstStamp && last.firstStamp > 0 && interval < 1.5
                && (accelerating || surge) && aligned(delta, lastDelta)
                && QPointF::dotProduct(delta, lastDelta) > 0) {
                blend = 1 - regularWeight;
                return { 0, 2, false, regularWeight };
            }
        }
        // Two distinct momentum events can share a write even when their
        // source timestamps are less than one refresh apart.
        if (frame.firstStamp > 0 && frame.firstStamp < frame.stamp) {
            const double span = (frame.stamp - frame.firstStamp) / period;
            if (span >= .25 && span < 2.5) {
                burst(frame.boundary);
                return { 0, 1 + std::max(1, int(std::round(span))) };
            }
        }
        return { };
    }

    Span schedule(const PanFrame &frame, double end, QPointF delta)
    {
        const auto period = frame.period;
        const double step = extent(delta);
        const bool valid = frame.stamp > 0 && std::isfinite(frame.stamp) && period > 0;
        const bool continuing = valid && !frame.beginsMomentum && !last.endsMomentum
                && last.stamp > 0 && frame.stamp > last.stamp
                && std::abs(last.period - period) < period / 32 && frame.boundary > last.boundary
                && aligned(delta, lastDelta);
        if (!continuing || frame.endsMomentum) {
            restart(delta);
            return valid && !frame.endsMomentum ? lift(frame, delta) : Span{ };
        }

        const double elapsed = (frame.stamp - last.stamp) / period;
        const double remaining = std::round((end - frame.boundary) / period);
        // The longest possible arc has already run its course.
        if (elapsed < .5 || elapsed >= maxTail - .5 || remaining < -maxTail) {
            restart(delta);
            return { };
        }

        // Near rest, AppKit goes from unit steps every refresh to packets
        // several refreshes apart, even after a perfectly regular stream.
        // Only ease a decelerating, quantized tail or an already sparse
        // stream. A new packet always replaces the unused part of the arc.
        peak = { std::max(peak.x(), std::abs(delta.x())), std::max(peak.y(), std::abs(delta.y())) };
        const bool resampling = holdUntil > 0;
        const bool taper = extent(peak) >= 8 && step <= 2 && extent(lastDelta) <= 2
                && delta.x() == std::trunc(delta.x()) && delta.y() == std::trunc(delta.y());
        if (taper || (resampling && elapsed > 1.25 && step <= 1) || (tailStride && step <= 4)) {
            tailStride = std::max({ 2, tailStride, int(std::round(elapsed)) });
            // The other axis may be clamped, hiding intermediate packets.
            if (step == 1 && elapsed > 1.5
                && ((delta.x() == 0 && peak.x() > 0) || (delta.y() == 0 && peak.y() > 0)))
                tailStride = std::max(tailStride, 4);
            return { 0, std::min(2 * tailStride, maxTail), true };
        }
        tailStride = 0;

        // Sometimes the large packet arrives *before* a missed turn.
        // Its source interval and displacement must both grow. A regular
        // 60 Hz stream on a 120 Hz display never meets this condition.
        if (remaining >= -1 && elapsed >= 1.25 && elapsed < 1.75
            && step > 1.5 * extent(lastDelta)) {
            if (last.beginsMomentum && blend < .5 && remaining == -1) {
                // Limit acceleration out of the shorter half of the lift.
                const auto weight = std::min(.5, 1.4 * blend * extent(lastDelta) / step);
                blend = weight + recoveryStep;
                return { 0, 2, false, weight };
            }
            return { 0, 2 };
        }
        // During lift recovery a split packet can be followed by a normal
        // step with a long source interval. Keep blending until the same
        // 1.75-period cutoff used for a multi-turn packet below.
        if (remaining == 0 && elapsed < (resampling ? 1.5 : 1.75)) {
            if (blend >= 1)
                return { };
            const double weight = blend;
            // A flick can still switch to two-turn packets well into
            // deceleration. Keep the existing reserve while slowing down,
            // without restarting interpolation on a steady stream.
            if (resampling && blend == regularWeight && step < extent(lastDelta)
                && step < extent(peak) / 2)
                burst(frame.boundary);
            if (frame.boundary > holdUntil || blend < regularWeight)
                blend = std::min(1., blend + recoveryStep);
            return { 0, 2, false, weight };
        }
        // Keep at most two received steps in flight during rapid motion.
        if (remaining > 1 || elapsed >= 3.5 || (!resampling && elapsed < 1.75))
            return { };
        const int lead = int(std::clamp(remaining + std::round(elapsed), 0., 2.));
        if (lead > 0)
            burst(frame.boundary);
        const int offset = std::min(lead, int(std::max(0., remaining + 1)));
        return { offset, lead - offset + 1 };
    }

    std::vector<Pose> poses;
    PanFrame last;
    QPointF lastDelta;
    double blend = 1, holdUntil = 0;
    int tailStride = 0;
    QPointF peak;
};
