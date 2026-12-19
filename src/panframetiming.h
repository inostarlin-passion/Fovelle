#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// Main-thread state shared by a window's input and display callbacks.
// All times are in Core Animation media seconds.
class PanFrameTiming
{
public:
    using Ticket = std::uint64_t;

    void reset()
    {
        ++generation;
        available = queued = batchEnded = false;
        target = period = lastSwitch = 0;
        beginGesture();
    }

    // A new finger gesture can reuse a warm link, but not an occupied slot.
    void beginGesture() { lastTarget = 0; }

    Ticket open(double next, double interval, double callbackTime = 0)
    {
        if (!std::isfinite(next) || !std::isfinite(interval) || next <= 0 || interval <= 0) {
            reset();
            return 0;
        }
        // Wake-up and the first tick can describe the very same refresh.
        if (next <= target + period / 32)
            return 0;
        ++generation;
        queued = false;
        target = next;
        period = interval;
        // Only used to establish the first presentation after a start or resync.
        batchEnd = std::max(target - 7 * period / 8, callbackTime + period / 32);
        available = true;
        batchEnded = false;
        return generation;
    }

    void endBatch(Ticket turn)
    {
        if (turn == generation && available && !queued)
            batchEnded = true;
    }

    Ticket schedule(double arrival, bool pending)
    {
        if (!pending || queued || !available || !std::isfinite(arrival) || !inBudget(arrival))
            return 0;
        queuedArrival = arrival;
        queued = true;
        return generation;
    }

    double consume(Ticket ticket, double now)
    {
        if (!queued || ticket != generation)
            return 0;
        queued = available = false;
        // The run-loop wait is over. Only the layer write and commit remain.
        if (!std::isfinite(now) || now >= target - period / 8)
            return 0;

        // Keep one phase through finger lift, sparse momentum and empty ticks.
        // A change of input batch alone must never move a pose by a refresh.
        const bool aligned = lastTarget && std::abs(period - lastPeriod) <= period / 32
                && std::abs(std::remainder(target - lastTarget, period)) <= period / 4;
        // Follow the slot actually used, including a collision at gesture start.
        const bool deferred = aligned ? lastSwitch > lastTarget + lastPeriod
                                      : batchEnded || queuedArrival > batchEnd;
        double boundary = target + (deferred ? 1.5 : .5) * period;

        // A faster display may need several of its shorter periods to clear
        // a switch already booked on the previous display.
        const double minimum = lastSwitch + period / 4;
        if (boundary < minimum)
            boundary += std::ceil((minimum - boundary) / period) * period;
        lastTarget = target;
        lastPeriod = period;
        lastSwitch = boundary;
        return boundary;
    }

    // A request straddling the deadline can wait for the next tick. Check
    // once, partway into that refresh, in case the link skipped the callback.
    double checkTime(double arrival) const
    {
        return period && !queued && !inBudget(arrival) ? target + period / 3 : 0;
    }

    bool recover(double lastRefresh, double now)
    {
        // Only accept the immediately following refresh, independently
        // confirmed by the window's screen. Never free-run on a timer.
        if (queued || !period || !std::isfinite(lastRefresh) || !std::isfinite(now)
            || lastRefresh > now || std::abs(lastRefresh - target) > period / 4 || now < target
            || now >= target + 2 * period / 3)
            return false;
        open(target + period, period);
        return true;
    }

    double targetTime() const { return target; }
    double refreshPeriod() const { return period; }
    bool afterBatch() const { return batchEnded; }

    // The callback's normal commit has passed, but the gesture still uses
    // the earlier slot. Waiting for the next callback can lose this pose.
    bool needsImmediateCommit() const
    {
        return batchEnded && lastTarget == target && lastSwitch < target + period;
    }

private:
    // Leave time for both the run-loop block and the transaction.
    bool inBudget(double now) const { return now < target - period / 3; }

    Ticket generation = 0;
    double target = 0;
    double period = 0;
    double lastTarget = 0;
    double lastPeriod = 0;
    double lastSwitch = 0;
    double batchEnd = 0;
    double queuedArrival = 0;
    bool batchEnded = false;
    bool available = false;
    bool queued = false;
};
