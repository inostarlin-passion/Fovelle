#include "panframetiming.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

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
} // namespace

int main()
{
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
