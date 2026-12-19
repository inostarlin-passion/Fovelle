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
        available = queued = false;
        target = period = lastSwitch = lastPostBatch = 0;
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
        ++generation;
        queued = false;
        target = next;
        period = interval;
        // Estimate the callback batch from the first eighth of a refresh.
        // If the link itself was delayed, include its immediate input callbacks.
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
        if (!pending || queued || !available || !inBudget(arrival))
            return 0;
        // The timer and link can be called within microseconds of each
        // other on different turns. An isolated reversal during motion must
        // not shift the cadence. Require a second observation within two
        // refreshes, except when establishing the initial phase.
        const bool starting = !lastSwitch || target - lastSwitch > 2 * period;
        const bool recurring = lastPostBatch && target - lastPostBatch < 2.5 * period;
        // Tolerate the opposite reversal too, unless the input was already
        // waiting for this tick after missing the previous commit deadline.
        const bool keepLate = previousLate && !starting && (batchEnded || recurring)
                && arrival >= target - period;
        late = arrival > batchEnd || (batchEnded && (starting || recurring)) || keepLate;
        queued = true;
        return generation;
    }

    double consume(Ticket ticket, double now)
    {
        if (!queued || ticket != generation)
            return 0;
        queued = available = false;
        // The run-loop wait is over. Only the layer write and commit remain.
        if (now >= target - period / 8)
            return 0;
        // Never replace a late transform with a second pose at its boundary.
        // Returning to an early phase is safe once a refresh was skipped.
        double boundary = target + period / 2;
        if (late || boundary < lastSwitch + period / 4)
            boundary += period;
        if (batchEnded)
            lastPostBatch = target;
        previousLate = late;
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
        if (queued || !period || !std::isfinite(lastRefresh) || lastRefresh > now
            || std::abs(lastRefresh - target) > period / 4 || now < target
            || now >= target + 2 * period / 3)
            return false;
        open(target + period, period);
        return true;
    }

    double targetTime() const { return target; }
    double refreshPeriod() const { return period; }

private:
    // Leave time for both the run-loop block and the transaction.
    bool inBudget(double now) const { return now < target - period / 3; }

    Ticket generation = 0;
    double target = 0;
    double period = 0;
    double lastSwitch = 0;
    double batchEnd = 0;
    double lastPostBatch = 0;
    bool previousLate = false;
    bool batchEnded = false;
    bool late = false;
    bool available = false;
    bool queued = false;
};
