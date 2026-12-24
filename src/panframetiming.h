#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// Main-thread state shared by a window's input and display callbacks.
// All scheduling times are in Core Animation media seconds. Compare AppKit
// event stamps only with one another.
class PanFrameTiming
{
public:
    using Ticket = std::uint64_t;

    void reset()
    {
        ++generation;
        available = queued = batchEnded = recovered = false;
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
        firstFingerStamp = 0;
    }

    void wake(double refresh, double interval, double now)
    {
        // As for direct gestures, NSScreen can still report the preceding
        // refresh just after a boundary. Do not block the first moving
        // event behind an already expired ticket. A real tick for this
        // target is deduplicated by open().
        const double age = now - refresh;
        if (refresh > 0 && age >= interval && age < 1.25 * interval)
            refresh += interval;
        open(refresh + interval, interval);
    }

    // A cold link may have only an expired screen timestamp. Allow one
    // direct model update instead of coalescing the first two moving packets.
    // A newly opened turn, an occupied slot or a queued write wins the race.
    Ticket expiredStart(double arrival) const
    {
        return available && !queued && !lastTarget && arrival >= target + period / 4 ? generation
                                                                                     : 0;
    }

    bool takeExpiredStart(Ticket ticket, double arrival)
    {
        if (!ticket || expiredStart(arrival) != ticket)
            return false;
        reset();
        return true;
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
        if (!adjacent)
            firstFingerStamp = 0;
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
        batchEnded = recovered = false;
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

    double consume(Ticket ticket, double now, bool pending = true, double fingerStamp = 0)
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
        // Check actual remaining time after queueing and any coalescing.
        if (!std::isfinite(now)
            || (now >= target - period / 8 && !canCommitEarly(queuedArrival, now)))
            return 0;

        // Keep one phase through finger lift, sparse momentum and empty ticks.
        // A change of input batch alone must never move a pose by a refresh.
        const bool aligned = sameDisplayCadence();
        // A retry can only reach the late slot: D + 1.5T == (D + T) + 0.5T.
        // Even after a genuine miss on the early timeline, remember D as
        // the input target so the next sparse move doesn't catch up by 1T.
        const bool retry =
                retryTarget && queuedArrival >= retryTarget - period && queuedArrival < retryTarget;
        const double inputTarget = retry ? retryTarget : target;
        const bool sameCadence = aligned && matchesInput(inputTarget, queuedArrival);
        const double reference = sameCadence ? lastInputTarget : lastTarget;
        const bool deferred = aligned ? lastSwitch > reference + lastPeriod
                                      : batchEnded || queuedArrival > batchEnd;
        // On wake the first finger sample can arrive late in one turn
        // and the second just inside the turn after the next. Both the
        // source and dispatch intervals must indicate a single step.
        const bool resumeEarly = aligned && deferred && !retry && !batchEnded && !recovered
                && firstFingerStamp > 0
                && std::abs(fingerStamp - firstFingerStamp - period) < period / 4
                && std::abs(queuedArrival - lastArrival - period) < period / 2
                && std::abs(target - lastTarget - 2 * period) < period / 32
                && queuedArrival >= target - period && queuedArrival <= batchEnd;
        const bool carry = (retry && (!aligned || sameCadence)) || resumeEarly;
        double boundary = target + (deferred && !carry ? 1.5 : .5) * period;

        // A faster display may need several of its shorter periods to clear
        // a switch already booked on the previous display.
        const double minimum = lastSwitch + period / 4;
        if (boundary < minimum)
            boundary += std::ceil((minimum - boundary) / period) * period;
        firstFingerStamp = !lastTarget && !retry ? fingerStamp : 0;
        lastInputTarget = carry && boundary < target + period ? inputTarget : target;
        lastArrival = queuedArrival;
        queuedArrival = 0;
        lastTarget = target;
        lastPeriod = period;
        lastSwitch = boundary;
        return boundary;
    }

    // Once the normal callback batch has passed, an input in the next
    // turn can check the screen immediately. A timer for T/3 can arrive
    // after the admission deadline even when this packet was on time.
    double checkTime(double arrival) const
    {
        if (!period || queued || !std::isfinite(arrival))
            return 0;
        // During link startup a sample can beat the callback by a few
        // microseconds. Check at the same phase as a slightly later packet
        // instead of adding a third of a turn of timer latency.
        if (arrival >= target || (lastTarget == target && arrival >= target - period / 8)
            || waitingForFirstMove())
            return target + period / 8;
        return !available || waitForTick(arrival) ? target + period / 3 : 0;
    }

    // NSScreen can still be one tick behind at the early check. Retry
    // once, while there is still room for both the timer and submission.
    double recheckTime(double now) const
    {
        return waitingForFirstMove() && !queued && now >= target && now < target + period / 2
                ? target + period / 2
                : 0;
    }

    bool recover(double lastRefresh, double now)
    {
        // Only accept the immediately following refresh, independently
        // confirmed by the window's screen. Never free-run on a timer.
        // For a new packet following a successful write, the original
        // callback is already missing. Try until the execution cutoff.
        const bool nextPacket = lastTarget == target && queuedArrival >= target;
        const double deadline =
                target + (nextPacket || waitingForFirstMove() ? 7. / 8 : 2. / 3) * period;
        if (queued || !period || !std::isfinite(lastRefresh) || !std::isfinite(now)
            || lastRefresh > now || std::abs(lastRefresh - target) > period / 4 || now < target
            || now >= deadline)
            return false;
        open(target + period, period);
        // There was no display-link batch to commit this turn's changes.
        // Flush an accepted early pose.
        recovered = true;
        return true;
    }

    double targetTime() const { return target; }
    double refreshPeriod() const { return period; }
    bool afterBatch() const { return batchEnded; }

    // On wake, some links report a target halfway between two physical
    // refreshes for a few callbacks. Never override a change of display rate.
    bool shortTurn(double next, double interval) const
    {
        return lastTarget && lastTarget == target && std::abs(interval - period) <= period / 32
                && next > target + period / 4 && next < target + 3 * period / 4;
    }

    // The callback's normal commit has passed, but the gesture still uses
    // the earlier slot. Waiting for the next callback can lose this pose.
    bool needsImmediateCommit() const
    {
        return (batchEnded || recovered) && lastTarget == target && lastSwitch < target + period;
    }

private:
    bool waitingForFirstMove() const
    {
        return !lastTarget && queuedArrival > 0 && queuedArrival >= target - period
                && queuedArrival < target;
    }

    bool sameDisplayCadence() const
    {
        return lastTarget && std::abs(period - lastPeriod) <= period / 32
                && std::abs(std::remainder(target - lastTarget, period)) <= period / 4;
    }

    // A retry belongs to the same cadence while the arrival interval is
    // closer to this number of refreshes than to either neighbour. At a
    // half-period tie there is no unambiguous match.
    bool matchesInput(double inputTarget, double arrival) const
    {
        const double gap = inputTarget - lastInputTarget;
        return gap > period / 2 && std::abs(gap - (arrival - lastArrival)) < period / 2;
    }

    // Only a post-batch move continuing the early phase needs this refresh
    // and will be flushed immediately. Reserve T/16 for the layer transaction.
    // Compare against the input target: a late slot served on retry also
    // looks early at the write. Current-turn moves need no retry matching.
    bool canCommitEarly(double arrival, double now) const
    {
        return batchEnded && arrival >= target - period && arrival <= now
                && now < target - period / 16 && lastSwitch < lastInputTarget + lastPeriod
                && sameDisplayCadence();
    }

    bool waitForTick(double arrival) const
    {
        if (recovered && sameDisplayCadence() && arrival >= target - period)
            return arrival >= target - period / 8;
        // Normally reserve T/3 for queueing and committing. If waiting for
        // a tick would forfeit the slot, let the block try while it can.
        if (arrival >= target - period / 3)
            return !canCommitEarly(arrival, arrival);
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
    double firstFingerStamp = 0;
    double batchEnd = 0;
    double queuedArrival = 0;
    bool batchEnded = false;
    bool recovered = false;
    bool available = false;
    bool queued = false;
};
