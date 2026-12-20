#pragma once

#include <cmath>
#include <istream>
#include <limits>
#include <vector>

// The two clocks have independent origins. Preserve relative nanoseconds,
// original deltas and AppKit phase boundaries, including empty lifts.
struct PanReplay
{
    struct Input
    {
        long long arrivalNs, eventNs;
        double dx, dy;
        int finger, momentum;
    };
    double zoom = 0;
    int left = 0, top = 0;
    std::vector<Input> inputs;

    bool read(std::istream &in)
    {
        inputs.clear();
        if (!(in >> zoom >> left >> top) || !std::isfinite(zoom) || zoom <= 0
            || left == std::numeric_limits<int>::min() || top == std::numeric_limits<int>::min())
            return false;
        while (!(in >> std::ws).eof()) {
            Input e;
            if (!(in >> e.arrivalNs >> e.eventNs >> e.dx >> e.dy >> e.finger >> e.momentum)
                || !std::isfinite(e.dx) || !std::isfinite(e.dy) || e.arrivalNs < 0
                || e.arrivalNs > 5000000000LL || e.eventNs < 0 || e.eventNs > 5000000000LL
                || (e.finger != 0) == (e.momentum != 0)
                || (e.finger + e.momentum != 1 && e.finger + e.momentum != 4
                    && e.finger + e.momentum != 8)
                || (inputs.empty() ? e.arrivalNs != 0 : e.arrivalNs < inputs.back().arrivalNs))
                return false;
            inputs.push_back(e);
        }
        return inputs.size() > 2 && inputs.front().finger == 1 && inputs.back().momentum == 8;
    }

    // Replay dispatch on the recorded 120 Hz grid. The very first finger
    // sample can start between refreshes. Anchor to the next arrival.
    int frame(const Input &e) const
    {
        const auto origin = inputs[1].arrivalNs;
        return int(std::round((e.arrivalNs - origin) * 120e-9) + std::round(origin * 120e-9));
    }
};
