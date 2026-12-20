#pragma once

#include <QPointF>
#include <algorithm>
#include <cmath>
#include <vector>

// The boundary uses media time. AppKit stamps are only compared with
// other AppKit stamps from the same momentum stream.
struct PanFrame
{
    double boundary = 0, period = 0;
    double stamp = 0, firstStamp = 0;
    bool beginsMomentum = false, endsMomentum = false;
};

// Each image layer owns its history. The view and the model layer always
// receive the full native displacement. Only presentation is resampled.
class PanMotion
{
public:
    struct Pose
    {
        double time;
        QPointF position;
    };

    void reset()
    {
        poses.clear();
        last = { };
        resampling = false;
        tailStride = 0;
    }

    const std::vector<Pose> &update(double now, PanFrame frame, QPointF previous, QPointF next)
    {
        if (poses.empty() || poses.back().position != previous || poses.front().time > now)
            reset();

        const auto delta = next - previous;
        const double end = poses.empty() ? 0 : poses.back().time;
        const auto span = schedule(frame, end, delta);
        const double first = frame.boundary + span.offset * frame.period;
        if (end <= now) {
            poses.clear();
            poses.push_back({ now, previous });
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
        const QPointF from = poses.back().position;
        for (int i = 0; i + 1 < span.count; ++i) {
            const double t = double(i + 1) / span.count;
            const double fraction = span.ease ? t * (2 - t) : t;
            poses.push_back({ first + i * frame.period, from + (next - from) * fraction });
        }
        // Assign the exact endpoint rather than accumulating rounded steps.
        poses.push_back({ first + (span.count - 1) * frame.period, next });
        last = frame;
        lastDelta = delta;
        return poses;
    }

private:
    struct Span
    {
        int offset = 0, count = 1;
        bool ease = false;
    };

    Span schedule(PanFrame frame, double end, QPointF delta)
    {
        const auto period = frame.period;
        const bool valid = frame.stamp > 0 && std::isfinite(frame.stamp) && period > 0;
        const bool continuing = valid && !frame.beginsMomentum && !last.endsMomentum
                && last.stamp > 0 && frame.stamp > last.stamp
                && std::abs(last.period - period) < period / 32 && frame.boundary > last.boundary
                && delta.x() * lastDelta.x() >= 0 && delta.y() * lastDelta.y() >= 0;
        if (!continuing || frame.endsMomentum) {
            resampling = false;
            tailStride = 0;
            // Multiple momentum events can arrive together at lift-off.
            if (valid && !frame.endsMomentum && frame.firstStamp > 0
                && frame.firstStamp < frame.stamp) {
                const double span = (frame.stamp - frame.firstStamp) / period;
                if (span >= .75 && span < 2.5) {
                    resampling = true;
                    return { 0, 1 + int(std::round(span)) };
                }
            }
            return { };
        }

        const double elapsed = (frame.stamp - last.stamp) / period;
        const double remaining = std::round((end - frame.boundary) / period);
        if (elapsed < .5 || elapsed > 8.5 || remaining < -8) {
            resampling = false;
            tailStride = 0;
            return { };
        }

        // When an irregular stream tapers to isolated one-point moves,
        // decelerate toward the known endpoint, never extrapolate past it.
        // Constant deceleration stops after twice the measured travel time.
        if (resampling && elapsed > 1.25 && std::abs(delta.x()) <= 1 && std::abs(delta.y()) <= 1) {
            tailStride = std::max(tailStride, int(std::round(elapsed)));
            return { 0, std::min(2 * tailStride, 8), true };
        }
        tailStride = 0;

        // A burst spanning multiple refreshes can cover an empty turn.
        // Limit lookahead to two received steps. Steady input (including
        // 60 Hz on a 120 Hz display) gets no additional frame of latency.
        if (remaining > 1 || elapsed >= 3.5 || (!resampling && elapsed < 1.75))
            return { };
        const int lead = int(std::clamp(remaining + std::round(elapsed), 0., 2.));
        resampling |= lead > 0;
        const int offset = std::min(lead, int(std::max(0., remaining + 1)));
        return { offset, lead - offset + 1 };
    }

    std::vector<Pose> poses;
    PanFrame last;
    QPointF lastDelta;
    bool resampling = false;
    int tailStride = 0;
};
