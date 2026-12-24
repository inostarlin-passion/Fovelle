#include "panframetiming.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>

namespace {
void check(bool condition, int line)
{
    if (!condition) {
        std::fprintf(stderr, "Pan timing failed at line %d\n", line);
        std::exit(1);
    }
}
#define CHECK(condition) check((condition), __LINE__)

constexpr double period = 1. / 120;
constexpr int steps = 216;

// Keep the target and the input cadence independent of the delivery order.
// Count failing trajectories, so a regression reports both sides of the gap.
bool replay(int stride, int at, bool reverse, bool reorder)
{
    PanFrameTiming timing;
    double previous = 0;
    bool correct = true;
    for (int i = 0; i < steps; ++i) {
        const double target = 10 + i * stride * period;
        if (stride == 2)
            timing.open(target - period, period);
        const auto turn = timing.open(target, period);
        const bool changed = i == at || (reorder && i == at + 1);
        const bool after = changed != reverse;
        if (reorder && after)
            timing.endBatch(turn);
        const double phase = reorder ? .00060 : after ? .00110 : .00100;
        const double arrival = target - period + phase;
        const auto ticket = timing.schedule(arrival, true);
        CHECK(ticket);
        CHECK(!timing.needsImmediateCommit());
        if (reorder && !after)
            timing.endBatch(turn);
        const double boundary = timing.consume(ticket, arrival + .00020);
        CHECK(boundary > 0);
        // Only a post-batch write on the early timeline needs a commit
        // before the normal transaction at the next display callback.
        CHECK(timing.needsImmediateCommit() == (reorder && after && !reverse));
        const double expected = target + (reverse ? 1.5 : .5) * period;
        correct &= std::abs(boundary - expected) < 1e-9;
        if (i)
            correct &= std::abs(boundary - previous - stride * period) < 1e-9;
        previous = boundary;
    }
    return correct;
}

void checkPerturbations()
{
    int failures = 0;
    for (int stride : { 1, 2 }) {
        for (bool reverse : { false, true }) {
            for (bool reorder : { false, true }) {
                int failed = 0;
                const int count = steps - (reorder ? 3 : 2);
                for (int i = 1; i <= count; ++i)
                    failed += !replay(stride, i, reverse, reorder);
                std::printf("%d Hz, %s start, %s: %d/%d failed\n", 120 / stride,
                            reverse ? "late" : "early", reorder ? "two reorders" : "phase", failed,
                            count);
                failures += failed;
            }
        }
    }
    CHECK(!failures);
}

// Submit after the display callback. The run-loop block can miss its own
// deadline even when the input made the admission deadline. A retry runs
// inside the next callback, before any new sample for that refresh.
struct Delivery
{
    double arrival;
    double execution;
};

bool replayDeadlines(Delivery a, Delivery b, int stride, int at, bool reverse)
{
    PanFrameTiming timing;
    double pending = 0;
    double last = 0;
    int writes = 0;
    bool correct = true;
    const auto submit = [&](double now, bool retry) {
        const auto ticket = timing.schedule(pending, true);
        const double boundary = ticket ? timing.consume(ticket, now) : 0;
        if (!boundary) {
            CHECK(!retry);
            return;
        }
        CHECK(now < timing.targetTime() - period / 8);
        CHECK(boundary >= timing.targetTime() + period / 2 - 1e-9);
        correct &= !timing.needsImmediateCommit();
        correct &= std::abs(boundary - (10 + (writes * stride + 2.5) * period)) < 1e-9;
        if (writes)
            correct &= std::abs(boundary - last - stride * period) < 1e-9;
        ++writes;
        last = boundary;
        pending = 0;
    };
    for (int tick = 0; tick <= (steps - 1) * stride + 1; ++tick) {
        const double start = 10 + tick * period;
        const auto turn = timing.open(start + period, period, start + .0004);
        if (pending)
            submit(start + .0004, true);
        else
            timing.endBatch(turn);
        const int i = tick / stride;
        if (tick % stride || i >= steps)
            continue;
        const bool changed = at < 0 ? (i % 7 == 1 || i % 7 == 2 || i % 7 == 5) : i == at;
        const auto delivery = changed != reverse ? b : a;
        pending = start + delivery.arrival;
        submit(start + delivery.execution, false);
    }
    CHECK(!pending && writes == steps);
    return correct;
}

// Start inside the display callback, then drift towards the admission
// deadline before lift. The early slot cannot be served by the next tick.
bool replayEarlyMomentum(Delivery a, Delivery b, int stride, int at)
{
    constexpr int lift = steps / 2;
    PanFrameTiming timing;
    double last = 0;
    for (int i = 0; i < steps; ++i) {
        const int tick = i < lift ? i : lift - 1 + (i - lift + 1) * stride;
        const double start = 10 + tick * period;
        if (i >= lift && stride == 2)
            timing.endBatch(timing.open(start, period));
        const auto turn = timing.open(start + period, period, start + .0004);
        if (i)
            timing.endBatch(turn);
        const bool changed = at < 0 ? (i % 7 == 1 || i % 7 == 2 || i % 7 == 5) : i == at;
        Delivery move = changed ? b : a;
        if (i < lift) {
            const double phase = .0008 + (a.arrival - .0008) * i / (lift - 1);
            move = { phase, phase + .0002 };
        }
        const auto ticket = timing.schedule(start + move.arrival, true);
        if (!i)
            timing.endBatch(turn);
        const double boundary = timing.consume(ticket, start + move.execution);
        if (std::abs(boundary - start - 1.5 * period) >= 1e-9)
            return false;
        CHECK(timing.needsImmediateCommit() == (i != 0));
        CHECK(!i || std::abs(boundary - last - (i < lift ? 1 : stride) * period) < 1e-9);
        last = boundary;
    }
    return true;
}

void checkDeadlineJitter()
{
    int failures = 0;
    const auto checkCase = [&](Delivery a, Delivery b) {
        for (int stride : { 1, 2 }) {
            for (bool reverse : { false, true }) {
                for (int i = 1; i < steps - 1; ++i)
                    failures += !replayDeadlines(a, b, stride, i, reverse);
                failures += !replayDeadlines(a, b, stride, -1, reverse);
            }
            for (int i = steps / 2; i < steps; ++i)
                failures += !replayEarlyMomentum(a, b, stride, i);
            failures += !replayEarlyMomentum(a, b, stride, -1);
        }
    };
    checkCase({ .0050, .0052 }, { .0051, .0053 }); // control
    checkCase({ .0055, .0057 }, { .0056, .0058 }); // admission
    checkCase({ .0055, .00724 }, { .0055, .00734 }); // execution
    // Measured timer delivery on a 120 Hz screen. The gap between input
    // phases can exceed T/8 even though both are near the admission cutoff.
    checkCase({ .00543, .0057 }, { .00661, .0069 });
    // Timer coalescing can move arrival past the old execution cutoff too.
    checkCase({ .00490, .0053 }, { .00740, .00765 });
    std::printf("Deadline jitter: %d failed\n", failures);
    CHECK(!failures);
}

void checkEarlyCommitBudget()
{
    for (double interval : { 1. / 60, period, 1. / 240 }) {
        PanFrameTiming timing;
        const double start = 10;
        timing.open(start, interval);
        const auto first = timing.schedule(start - .9 * interval, true);
        CHECK(std::abs(timing.consume(first, start - .8 * interval) - start - interval / 2) < 1e-9);
        timing.endBatch(timing.open(start + interval, interval));
        const auto second = timing.schedule(start + .5 * interval, true);
        CHECK(std::abs(timing.consume(second, start + .6 * interval) - start - 1.5 * interval)
              < 1e-9);

        // A second move after this refresh's write cannot use the fast path
        // again. If the link skips a beat it still needs the screen check.
        auto occupied = timing;
        const double extra = start + .7 * interval;
        CHECK(!occupied.schedule(extra, true));
        CHECK(occupied.checkTime(extra) > start + interval);
        CHECK(occupied.recover(start + interval, start + 1.3 * interval));
        const auto recovered = occupied.schedule(extra, true);
        CHECK(std::abs(occupied.consume(recovered, start + 1.4 * interval) - start - 2.5 * interval)
              < 1e-9);

        // Only post-batch moves can rely on an immediate transaction.
        const double target = start + 2 * interval;
        const auto turn = timing.open(target, interval);
        const double arrival = target - .2 * interval;
        CHECK(!timing.schedule(target - .25 * interval, true));
        timing.endBatch(turn);
        const auto ticket = timing.schedule(arrival, true);
        CHECK(ticket && !timing.checkTime(arrival));
        CHECK(!timing.consume(ticket, target - interval / 16));
        CHECK(timing.checkTime(arrival) > target);
        CHECK(!timing.needsImmediateCommit());

        // A true miss necessarily costs one refresh. From the retry on,
        // keep the new phase even when the next sparse sample is on time.
        timing.open(target + interval, interval);
        const auto retry = timing.schedule(arrival, true);
        const double boundary = timing.consume(retry, target + .1 * interval);
        CHECK(std::abs(boundary - target - 1.5 * interval) < 1e-9);
        CHECK(!timing.needsImmediateCommit());
        timing.endBatch(timing.open(target + 2 * interval, interval));
        const auto next = timing.schedule(target + 1.4 * interval, true);
        CHECK(std::abs(timing.consume(next, target + 1.5 * interval) - boundary - 2 * interval)
              < 1e-9);
        CHECK(!timing.needsImmediateCommit());
    }
}

void checkRetryOwnership()
{
    PanFrameTiming timing;
    const double start = 10;
    const auto submit = [&](double arrival, double now, double expected) {
        const auto ticket = timing.schedule(arrival, true);
        CHECK(ticket);
        CHECK(std::abs(timing.consume(ticket, now) - expected) < 1e-9);
        CHECK(!timing.consume(ticket, now));
    };

    // A coalesced move, not the first packet, sets the initial phase.
    timing.open(start + period, period);
    const auto first = timing.schedule(start + .0005, true);
    CHECK(first && !timing.schedule(start + .0055, true));
    CHECK(std::abs(timing.consume(first, start + .0057) - start - 2.5 * period) < 1e-9);

    // An overtaken block cannot steal a ticket on the confirmed refresh.
    const double next = start + 2 * period;
    timing.open(next + period, period);
    const auto expired = timing.schedule(next + .0055, true);
    timing.open(next + 2 * period, period);
    const auto retry = timing.schedule(next + .0055, true);
    CHECK(expired && retry && !timing.consume(expired, next + period + .0003));
    CHECK(std::abs(timing.consume(retry, next + period + .0004) - next - 2.5 * period) < 1e-9);

    // A skipped callback can be recovered once with screen confirmation.
    const double tail = next + 3 * period;
    timing.open(tail + period, period);
    CHECK(!timing.schedule(tail + .0056, true));
    CHECK(timing.recover(tail + period, tail + period + .003));
    submit(tail + .0056, tail + period + .0031, tail + 2.5 * period);
    timing.open(tail + 6 * period, period);
    submit(tail + 5 * period + .0055, tail + 5 * period + .0057, tail + 7.5 * period);

    // If a newer pose replaces the retry, use the new input's opportunity.
    const double changed = tail + 7 * period;
    timing.open(changed + period, period);
    CHECK(!timing.schedule(changed + .0056, true));
    timing.open(changed + 2 * period, period);
    const auto held = timing.schedule(changed + .0056, true);
    CHECK(held && !timing.schedule(changed + period + .0003, true));
    CHECK(std::abs(timing.consume(held, changed + period + .0005) - changed - 3.5 * period) < 1e-9);

    // Neither a stalled input nor a change of display can borrow an old slot.
    timing.open(11, period);
    CHECK(!timing.schedule(11 - .002, true));
    timing.open(11 + 2 * period, period);
    submit(11 - .002, 11 + period + .0004, 11 + 3.5 * period);
    timing.open(12, period);
    CHECK(!timing.schedule(12 - .002, true));
    timing.open(12 + 2 * period, 2 * period);
    submit(12 - .002, 12.0004, 12 + 3 * period);

    // Zoom removed all pending panes. A new gesture on the warm clock can
    // still use the first slot, without reviving the cancelled block.
    timing.open(13, period);
    const auto cancelled = timing.schedule(13 - .004, true);
    CHECK(cancelled && !timing.consume(cancelled, 13 - .003, false));
    timing.beginGesture();
    timing.open(13 + period, period);
    const auto fresh = timing.schedule(13.0004, true);
    CHECK(fresh && !timing.consume(cancelled, 13.0005));
    CHECK(std::abs(timing.consume(fresh, 13.0006) - 13 - 1.5 * period) < 1e-9);
}

void checkSparseCommits()
{
    PanFrameTiming timing;
    double lastWriteTarget = 0;
    for (int i = 0; i < 12; ++i) {
        const double start = 10 + 2 * i * period;
        const auto turn = timing.open(start + period, period);
        timing.endBatch(turn);
        const double arrival = start + (i == 1 ? .0057 : .0054);
        auto ticket = timing.schedule(arrival, true);
        if (i) {
            // After one actual miss, keep sparse writes on the callback
            // even on the near side of the cutoff. The switch stays put.
            CHECK(!ticket && timing.checkTime(arrival) > start + period);
            timing.open(start + 2 * period, period);
            ticket = timing.schedule(arrival, true);
        }
        CHECK(ticket);
        const double now = i ? start + period + .0004 : arrival + .0002;
        const double boundary = timing.consume(ticket, now);
        CHECK(std::abs(boundary - start - 2.5 * period) < 1e-9);
        if (i > 1)
            CHECK(std::abs(timing.targetTime() - lastWriteTarget - 2 * period) < 1e-9);
        lastWriteTarget = timing.targetTime();
    }
    // Earlier delivery has room for a regular write again.
    const double start = 10 + 24 * period;
    timing.endBatch(timing.open(start + period, period));
    const auto ticket = timing.schedule(start + .004, true);
    CHECK(ticket);
    CHECK(std::abs(timing.consume(ticket, start + .0041) - start - 2.5 * period) < 1e-9);
}

void checkMomentum(bool startLate)
{
    PanFrameTiming timing;
    double target = 10;
    double last = 0;
    for (int i = 0; i < steps; ++i) {
        // Finger at 120 Hz, lift, 60 Hz momentum, then increasingly sparse samples.
        const int stride = i < 108 ? 1 : i == 108 ? 9 : i < 180 ? 2 : 3 + (i - 180) / 6;
        for (int k = 1; k < stride; ++k) {
            const auto empty = timing.open(target + k * period, period);
            timing.endBatch(empty);
            CHECK(!timing.schedule(target + k * period, false));
        }
        target += stride * period;
        const auto turn = timing.open(target, period);
        if (i && (i / 3) % 2)
            timing.endBatch(turn);
        // Sweep across the old T/8 threshold in both directions.
        const double phase = .0008 + std::abs(i % 40 - 20) * .000025;
        const double arrival = target - period + (!i && !startLate ? .0008 : phase);
        const auto ticket = timing.schedule(arrival, true);
        CHECK(ticket);
        const double boundary = timing.consume(ticket, arrival + .0004);
        CHECK(std::abs(boundary - target - (startLate ? 1.5 : .5) * period) < 1e-9);
        CHECK(!i || std::abs(boundary - last - stride * period) < 1e-9);
        last = boundary;
    }
}

void checkRateChange()
{
    PanFrameTiming timing;
    double target = 10;
    double last = 0;
    for (int factor : { 1, 1, 2, 2, 1, 1, 5, 1, 1, 1 }) {
        const double interval = factor * period;
        target += interval;
        timing.open(target, interval);
        const double arrival = target - interval + .0006;
        const auto ticket = timing.schedule(arrival, true);
        CHECK(ticket);
        const double boundary = timing.consume(ticket, arrival + .0003);
        const double earliest = target + interval / 2;
        CHECK(boundary >= earliest - 1e-9);
        CHECK(boundary >= last + interval / 4 - 1e-9);
        CHECK(boundary < std::fmax(earliest, last + interval / 4) + interval - 1e-9);
        last = boundary;
    }
}

void checkDeadlines()
{
    PanFrameTiming timing;
    const double invalid = std::numeric_limits<double>::quiet_NaN();
    CHECK(!timing.open(invalid, period));
    timing.open(.5, period);
    CHECK(!timing.schedule(invalid, true));
    CHECK(!timing.recover(.5, invalid));
    const auto invalidExecution = timing.schedule(.495, true);
    CHECK(invalidExecution && !timing.consume(invalidExecution, invalid));
    CHECK(!timing.checkTime(invalid));

    timing.open(1, period);
    CHECK(!timing.schedule(1 - period / 3, true));
    const auto expired = timing.schedule(1 - period / 3 - 1e-6, true);
    CHECK(expired && !timing.consume(expired, 1 - period / 8));
    CHECK(!timing.needsImmediateCommit());

    // A failed late start cannot allocate a slot or set the phase.
    timing.open(1 + period, period);
    const auto onTime = timing.schedule(1.0005, true);
    CHECK(onTime);
    CHECK(std::abs(timing.consume(onTime, 1 + period * .875 - 1e-6) - 1 - 1.5 * period) < 1e-9);

    // A new finger gesture can start before the window's clock goes idle.
    timing.beginGesture();
    timing.open(1 + 3 * period, period);
    const auto delayed = timing.schedule(1 + 2.5 * period, true);
    CHECK(std::abs(timing.consume(delayed, 1 + 2.6 * period) - 1 - 4.5 * period) < 1e-9);
    timing.beginGesture();
    timing.open(1 + 4 * period, period);
    const auto busy = timing.schedule(1 + 3 * period, true);
    CHECK(std::abs(timing.consume(busy, 1 + 3.1 * period) - 1 - 5.5 * period) < 1e-9);
    // The occupied first slot determines this gesture's actual phase. The
    // first sparse update must not shorten its two refreshes to one.
    timing.open(1 + 6 * period, period);
    const auto sparse = timing.schedule(1 + 5 * period, true);
    CHECK(std::abs(timing.consume(sparse, 1 + 5.1 * period) - 1 - 7.5 * period) < 1e-9);
    timing.beginGesture();
    timing.open(1 + 8 * period, period);
    const auto fresh = timing.schedule(1 + 7 * period, true);
    CHECK(std::abs(timing.consume(fresh, 1 + 7.1 * period) - 1 - 8.5 * period) < 1e-9);
}

void trajectory(int stride, int perturb, double phase = .00055, bool usuallyAfter = false)
{
    PanFrameTiming timing;
    double previous = 0;
    double legacy = 0;
    int legacyErrors = 0;
    for (int i = 0; i < 216; ++i) {
        const double target = 10 + i * stride * period;
        if (stride == 2)
            timing.open(target - period, period);
        const auto turn = timing.open(target, period);
        const double start = target - period;
        const bool afterEmpty = perturb < 0 ? (i * 37 % 11 < 5) : i == perturb;
        if (afterEmpty != usuallyAfter) {
            CHECK(!timing.schedule(start + .0005, false));
            if (perturb >= 0)
                timing.endBatch(turn);
        }
        // Vary the delivery phase independently of the empty callback.
        const double now = start + phase + (i * 71 % 101) * .000001;
        const auto ticket = timing.schedule(now, true);
        CHECK(ticket);
        CHECK(!timing.schedule(now, true));
        const double boundary = timing.consume(ticket, now + (afterEmpty ? .0008 : .00005));
        const double offset = phase < period / 8 && !usuallyAfter ? .5 : 1.5;
        CHECK(std::abs(boundary - target - offset * period) < 1e-9);
        CHECK(!timing.schedule(now, true));
        const double old = target + period / 2 + (afterEmpty != usuallyAfter ? period : 0);
        if (i) {
            CHECK(std::abs(boundary - previous - stride * period) < 1e-9);
            legacyErrors += std::abs(old - legacy - stride * period) > 1e-9;
        }
        previous = boundary;
        legacy = old;
    }
    if (perturb >= 0)
        CHECK(legacyErrors == 2);
}
// In DNG gestures 22 and 33, a late first contact was followed by a
// single finger step delivered just after the next target. The intervening
// display callback was empty. Use source time independently of delivery.
void checkContact(double t)
{
    // A moving Began missed normal admission. The timer first sees the
    // previous screen stamp, then arrives late but before packet two.
    for (int fraction = 68; fraction <= 86; ++fraction) {
        for (int phase = fraction + 1; phase <= 98; ++phase) {
            PanFrameTiming start;
            const double d = 10;
            const double arrival = d - t + phase * t / 100;
            const double now = d + fraction * t / 100;
            start.open(d, t);
            CHECK(!start.schedule(arrival, true));
            const auto early = start.checkTime(arrival);
            CHECK(early > d && early < d + .2 * t);
            CHECK(!start.recover(d - t, early));
            CHECK(start.recheckTime(early) == d + t / 2);
            CHECK(!start.recheckTime(now));
            CHECK(!start.recover(d, d + .875 * t));
            CHECK(start.recover(d, now));
            const auto ticket = start.schedule(arrival, true);
            CHECK(ticket && !start.open(d + t, t));
            const auto first = start.consume(ticket, now);
            CHECK(first > now && !start.consume(ticket, now));
            CHECK(!start.schedule(arrival + t, true));
            start.open(d + 2 * t, t);
            const auto second = start.consume(start.schedule(arrival + t, true), d + 1.1 * t);
            CHECK(std::abs(second - first - t) < 1e-9);
        }
    }
    for (double phase : { .01, .12, .24 }) {
        PanFrameTiming cold;
        const double first = 10 + phase * t;
        cold.wake(10 - t, t, first);
        const auto ticket = cold.schedule(first, true);
        const auto boundary = cold.consume(ticket, first + .04 * t, true, 1);
        CHECK(boundary > first);
        CHECK(!cold.open(10 + t, t));
        CHECK(!cold.schedule(10 + .99 * t, true));
        CHECK(cold.checkTime(10 + .99 * t) <= 10 + 1.13 * t);
        CHECK(!cold.recover(10, 10 + 1.14 * t));
        CHECK(cold.recover(10 + t, 10 + 1.14 * t));
        const auto next = cold.schedule(10 + .99 * t, true);
        CHECK(std::abs(cold.consume(next, 10 + 1.15 * t, true, 1 + t) - boundary - t) < 1e-9);
    }
    PanFrameTiming stale;
    stale.wake(10 - 3 * t, t, 10);
    CHECK(!stale.schedule(10, true));
    const auto fallback = stale.expiredStart(10);
    CHECK(fallback);
    auto resumed = stale;
    CHECK(resumed.open(10 + t, t));
    CHECK(!resumed.takeExpiredStart(fallback, 10));
    CHECK(resumed.schedule(10, true));
    CHECK(stale.takeExpiredStart(fallback, 10));
    CHECK(!stale.takeExpiredStart(fallback, 10));
    CHECK(stale.open(10 + t, t));
    CHECK(stale.schedule(10 + .1 * t, true));

    // A late link callback repeats a recovered target. Only an actual
    // screen refresh permits the third finger pose to take the next turn.
    PanFrameTiming duplicate;
    duplicate.open(10, t);
    const auto move = duplicate.schedule(10 - .92 * t, true);
    const auto firstSwitch = duplicate.consume(move, 10 - .85 * t);
    CHECK(!duplicate.schedule(10 + .42 * t, true));
    CHECK(duplicate.recover(10, 10 + .43 * t));
    const auto recoveredMove = duplicate.schedule(10 + .42 * t, true);
    CHECK(std::abs(duplicate.consume(recoveredMove, 10 + .45 * t) - firstSwitch - t) < 1e-9);
    CHECK(!duplicate.schedule(10 + 1.08 * t, true));
    CHECK(!duplicate.open(10 + t, t, 10 + 1.09 * t));
    CHECK(!duplicate.recover(10, 10 + 1.09 * t));
    CHECK(duplicate.recover(10 + t, 10 + 1.09 * t));
    const auto third = duplicate.schedule(10 + 1.08 * t, true);
    CHECK(std::abs(duplicate.consume(third, 10 + 1.1 * t) - firstSwitch - 2 * t) < 1e-9);

    // JPEG cold start: the screen keeps refreshing at D, D+T, D+2T,
    // while the link reports D+.5T for three turns before resyncing.
    for (int i = 2; i <= 5; ++i) {
        const double d = 10 + i * t;
        const double input = d + .07 * t;
        CHECK(!duplicate.schedule(input, true));
        CHECK(!duplicate.shortTurn(d + .5 * t, .5 * t));
        CHECK(!duplicate.shortTurn(d + t, t));
        if (i < 5) {
            CHECK(duplicate.shortTurn(d + .5 * t, t));
            CHECK(!duplicate.recover(d - .5 * t, input));
            CHECK(duplicate.recover(d, input));
        } else {
            CHECK(duplicate.open(d + t, t, input));
        }
        const auto ticket = duplicate.schedule(input, true);
        CHECK(std::abs(duplicate.consume(ticket, input + .01 * t) - firstSwitch - (i + 1) * t)
              < 1e-9);
    }

    // A late callback in JPEG #85: the second input arrived at D + .278T,
    // the timer at D + .851T. Check while the screen still confirms D.
    PanFrameTiming wake;
    wake.open(10, t);
    const auto first = wake.schedule(10 - .91 * t, true);
    CHECK(wake.consume(first, 10 - .83 * t, true, 1));
    const double arrival = 10 + .278 * t;
    CHECK(!wake.schedule(arrival, true));
    CHECK(wake.checkTime(arrival) > 10 && wake.checkTime(arrival) <= arrival);
    CHECK(!wake.recover(10 - t, arrival));
    CHECK(wake.recover(10, arrival));
    const auto second = wake.schedule(arrival, true);
    CHECK(std::abs(wake.consume(second, arrival + .01 * t, true, 1 + t) - 10 - 1.5 * t) < 1e-9);
    CHECK(!wake.open(10 + t, t));
    CHECK(!wake.recover(10, 10 + .851 * t));

    // A timer may fire after T/3 of queueing margin has gone. Eligibility
    // does not waive the separate execution deadline or permit two writes.
    for (bool late : { false, true }) {
        auto delayed = wake;
        const double d = 10 + t;
        const double packet = d + .742 * t;
        CHECK(!delayed.schedule(packet, true));
        CHECK(!delayed.recover(d, d + .88 * t));
        CHECK(delayed.recover(d, d + .753 * t));
        const auto ticket = delayed.schedule(packet, true);
        CHECK(ticket);
        const double result = delayed.consume(ticket, d + (late ? .88 : .77) * t, true, 1 + 2 * t);
        CHECK(late ? !result : std::abs(result - d - 1.5 * t) < 1e-9);
        CHECK(!delayed.consume(ticket, d + .8 * t));
    }

    const auto run = [t](double lead, double source, double arrival, bool early,
                         bool emptyTick = true, bool afterBatch = false) {
        PanFrameTiming clock;
        constexpr double target = 10;
        clock.open(target, t);
        const double start = target - lead * t;
        const auto ticket = clock.schedule(start, true);
        const double first = clock.consume(ticket, start + .13 * t, true, 42);
        CHECK(std::abs(first - target - 1.5 * t) < 1e-9);
        if (emptyTick) {
            clock.endBatch(clock.open(target + t, t));
            CHECK(!clock.schedule(start + arrival * t, true));
        }
        const auto next = clock.open(target + 2 * t, t);
        if (afterBatch)
            clock.endBatch(next);
        const auto second = clock.schedule(start + arrival * t, true);
        const double stamp = source ? 42 + source * t : 0;
        const double at = clock.consume(second, start + (arrival + .04) * t, true, stamp);
        CHECK(std::abs(at - first - (early ? 1 : 2) * t) < 1e-9);
        CHECK(!clock.needsImmediateCommit());
        clock.open(target + 3 * t, t);
        const auto third = clock.schedule(target + 2.06 * t, true);
        CHECK(std::abs(clock.consume(third, target + 2.1 * t, true, stamp + t) - at - t) < 1e-9);
    };
    run(.002993458 / period, .009135250 / period, .011914750 / period, true);
    run(.002988874 / period, .009587333 / period, .011918458 / period, true);
    run(.36, 0, 1.43, false); // Momentum or unavailable source stamp.
    run(.36, 2, 1.43, false);
    run(.36, 1, 1.55, false);
    run(.36, 1, 1.43, false, false);
    run(.36, 1, 1.43, false, true, true);
    run(.36, std::numeric_limits<double>::quiet_NaN(), 1.43, false);
}
} // namespace

int main()
{
    for (int hz : { 60, 120, 240 })
        checkContact(1. / hz);
    checkPerturbations();
    checkDeadlineJitter();
    checkEarlyCommitBudget();
    checkRetryOwnership();
    checkSparseCommits();
    checkMomentum(false);
    checkMomentum(true);
    checkRateChange();
    checkDeadlines();

    for (int stride : { 1, 2 }) {
        for (int i = 1; i < 215; ++i) {
            trajectory(stride, i);
            trajectory(stride, i, .00055, true);
        }
        trajectory(stride, -1);
        trajectory(stride, -1, .002);
        trajectory(stride, -1, .004);
    }

    // Replay the observed independent timer straddling the display callback.
    PanFrameTiming timer;
    double last = 0;
    for (int i = 0; i < 216; ++i) {
        const double start = 1 + i * period;
        const auto turn = timer.open(start + period, period, start + .00054);
        if (i % 2 == 0)
            timer.endBatch(turn);
        const auto ticket = timer.schedule(start + (i % 2 ? .00008 : .00056), true);
        const double boundary = timer.consume(ticket, start + .001);
        CHECK(std::abs(boundary - start - 2.5 * period) < 1e-9);
        CHECK(!i || std::abs(boundary - last - period) < 1e-9);
        last = boundary;
    }

    for (double offset : { -.00037, .00011 }) {
        PanFrameTiming recovery;
        recovery.open(1, period);
        const auto cold = recovery.schedule(1 - period + .00060, true);
        CHECK(cold
              && std::abs(recovery.consume(cold, 1 - period + .00129) - 1 - period / 2) < 1e-9);
        CHECK(!recovery.schedule(1 + offset, true));
        CHECK(recovery.checkTime(1 + offset) > 1);
        CHECK(!recovery.recover(1 - period, 1.003));
        CHECK(!recovery.recover(1, .999));
        CHECK(!recovery.recover(1, 1.008));
        CHECK(recovery.recover(1, 1.003));
        const auto ticket = recovery.schedule(1 + offset, true);
        CHECK(ticket && !recovery.checkTime(1 + offset));
        CHECK(!recovery.recover(1, 1.0031));
        CHECK(std::abs(recovery.consume(ticket, 1.0032) - 1 - 1.5 * period) < 1e-9);
        CHECK(!recovery.afterBatch() && recovery.needsImmediateCommit());
        recovery.open(1 + 2 * period, period);
        const auto regular = recovery.schedule(1 + period + .0005, true);
        CHECK(regular && recovery.consume(regular, 1 + period + .0007));
        CHECK(!recovery.needsImmediateCommit());
    }
    // The first display target can be unusually close when leaving idle.
    PanFrameTiming transition;
    transition.open(10, period);
    const auto shortTurn = transition.schedule(10 - .003498, true);
    CHECK(shortTurn);
    CHECK(std::abs(transition.consume(shortTurn, 10 - .002) - 10 - 1.5 * period) < 1e-9);
    transition.open(10.0125, period);
    const auto aligned = transition.schedule(10.0048, true);
    CHECK(std::abs(transition.consume(aligned, 10.005) - 10.0125 - period / 2) < 1e-9);

    PanFrameTiming timing;
    // A delayed display callback may deliver a request in its own batch.
    const auto stale = timing.open(.49, period);
    timing.open(.5, period, .494);
    timing.endBatch(stale);
    const auto batch = timing.schedule(.4941, true);
    CHECK(std::abs(timing.consume(batch, .4948) - .5 - period / 2) < 1e-9);
    timing.open(1, 0);
    CHECK(!timing.schedule(.999, true));
    timing.open(1, period);
    const auto old = timing.schedule(.992, true);
    CHECK(old);
    timing.open(1 + period, period);
    const auto next = timing.schedule(1.0005, true);
    CHECK(next && next != old);
    CHECK(!timing.consume(old, 1.0006));
    CHECK(timing.consume(next, 1.0006) > 1 + period);
    CHECK(!timing.consume(next, 1.0007));
    timing.open(2, period);
    CHECK(!timing.schedule(1.9999, true));
    timing.open(3, period);
    const auto late = timing.schedule(2.992, true);
    CHECK(late && !timing.consume(late, 2.9999));
    timing.open(4, 2 * period);
    const auto slow = timing.schedule(3.984, true);
    CHECK(std::abs(timing.consume(slow, 3.985) - 4 - period) < 1e-9);
    // A late input can be written now for the following presentation.
    // Jitter back to the early phase must not reuse that same boundary.
    timing.open(4.5, period);
    const auto delayed = timing.schedule(4.5 - period * .6, true);
    const double first = timing.consume(delayed, 4.5 - period * .55);
    CHECK(std::abs(first - 4.5 - 1.5 * period) < 1e-9);
    timing.open(4.5 + period, period);
    const auto early = timing.schedule(4.5005, true);
    CHECK(std::abs(timing.consume(early, 4.5006) - first - period) < 1e-9);
    timing.open(4.5 + period, period);
    CHECK(!timing.schedule(4.5007, true));
    timing.open(5, period);
    const auto paused = timing.schedule(4.992, true);
    timing.reset();
    CHECK(paused && !timing.consume(paused, 4.993));
}
