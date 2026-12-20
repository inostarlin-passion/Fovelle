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
    void beginGesture()
    {
        if (queued) {
            ++generation;
            queued = false;
        }
        lastTarget = lastInputTarget = retryTarget = queuedArrival = 0;
    }

    Ticket open(double next, double interval, double callbackTime = 0)
    {
        if (!std::isfinite(next) || !std::isfinite(interval) || next <= 0 || interval <= 0) {
            reset();
            return 0;
        }
        // Wake-up and the first tick can describe the very same refresh.
        if (next <= target + period / 32)
            return 0;
        // A missed admission, expired block or occupied turn can all leave
        // work for the next tick. Never bridge a skipped tick or rate change.
        const bool adjacent = std::abs(interval - period) <= interval / 32
                && std::abs(next - target - interval) <= interval / 32;
        const bool pendingHere =
                queuedArrival > 0 && queuedArrival >= target - period && queuedArrival < target;
        const bool lateStart = batchEnded || queuedArrival > batchEnd;
        retryTarget = adjacent && pendingHere && (lastTarget || lateStart) ? target : 0;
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
        if (!pending || !std::isfinite(arrival))
            return 0;
        // A coalesced move changes the pose owned by an existing ticket.
        queuedArrival = arrival;
        if (queued || !available || waitForTick(arrival))
            return 0;
        queued = true;
        return generation;
    }

    double consume(Ticket ticket, double now, bool pending = true)
    {
        if (!queued || ticket != generation)
            return 0;
        queued = false;
        if (!pending) {
            ++generation;
            queuedArrival = 0;
            return 0;
        }
        available = false;
        // The run-loop wait is over. Only the layer write and commit remain.
        if (!std::isfinite(now) || now >= target - period / 8)
            return 0;

        // Keep one phase through finger lift, sparse momentum and empty ticks.
        // A change of input batch alone must never move a pose by a refresh.
        const bool aligned = sameDisplayCadence();
        // Use the refresh containing the latest effective input. Only a
        // single retry with matching input spacing can retain a late slot:
        // D + 1.5T == (D + T) + 0.5T. Keep D as the phase reference so
        // the first on-time sparse input doesn't catch up by a whole frame.
        const bool retry =
                retryTarget && queuedArrival >= retryTarget - period && queuedArrival < retryTarget;
        const double inputTarget = retry ? retryTarget : target;
        const bool sameCadence = aligned && matchesInput(inputTarget, queuedArrival);
        const double reference = sameCadence ? lastInputTarget : lastTarget;
        const bool deferred = aligned ? lastSwitch > reference + lastPeriod
                                      : batchEnded || queuedArrival > batchEnd;
        const bool carry = retry && (!aligned || (sameCadence && deferred));
        double boundary = target + (deferred && !carry ? 1.5 : .5) * period;

        // A faster display may need several of its shorter periods to clear
        // a switch already booked on the previous display.
        const double minimum = lastSwitch + period / 4;
        if (boundary < minimum)
            boundary += std::ceil((minimum - boundary) / period) * period;
        lastInputTarget = carry && boundary < target + period ? inputTarget : target;
        lastArrival = queuedArrival;
        queuedArrival = 0;
        lastTarget = target;
        lastPeriod = period;
        lastSwitch = boundary;
        return boundary;
    }

    // A request straddling the deadline can wait for the next tick. Check
    // once, partway into that refresh, in case the link skipped the callback.
    double checkTime(double arrival) const
    {
        return period && !queued && waitForTick(arrival) ? target + period / 3 : 0;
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
    bool sameDisplayCadence() const
    {
        return lastTarget && std::abs(period - lastPeriod) <= period / 32
                && std::abs(std::remainder(target - lastTarget, period)) <= period / 4;
    }

    // Use the display alignment margin for input spacing, too. The narrower
    // execution budget is a deadline, not a jitter limit.
    bool matchesInput(double inputTarget, double arrival) const
    {
        const double gap = inputTarget - lastInputTarget;
        return gap > period / 2 && std::abs(gap - (arrival - lastArrival)) <= period / 4;
    }

    bool waitForTick(double arrival) const
    {
        // Leave time for both the run-loop block and the transaction.
        if (arrival >= target - period / 3)
            return true;
        // Once sparse input has crossed the cutoff, alternating between
        // post-batch writes and ticks gives the compositor uneven updates
        // even with evenly spaced switches. Stay on the tick while it can
        // serve the same late slot. Never hold a first or full-rate move.
        return batchEnded && lastInputTarget < lastTarget && arrival > target - period / 2
                && target - lastInputTarget > 1.5 * period && sameDisplayCadence()
                && matchesInput(target, arrival);
    }

    Ticket generation = 0;
    double target = 0;
    double period = 0;
    double lastTarget = 0;
    double lastPeriod = 0;
    double lastSwitch = 0;
    double retryTarget = 0;
    double lastInputTarget = 0;
    double lastArrival = 0;
    double batchEnd = 0;
    double queuedArrival = 0;
    bool batchEnded = false;
    bool available = false;
    bool queued = false;
};
