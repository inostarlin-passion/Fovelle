#include "panframetiming.h"
#include "panmotion.h"
#include "panreplay.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

namespace {
constexpr double T = 1. / 120;
using Poses = std::vector<PanMotion::Pose>;

void check(bool ok, int line)
{
    if (!ok) {
        std::fprintf(stderr, "Pan motion failed at line %d\n", line);
        std::exit(1);
    }
}
#define CHECK(test) check((test), __LINE__)

QPointF sample(const Poses &poses, double time)
{
    const auto next = std::find_if(poses.begin(), poses.end(),
                                   [time](const auto &pose) { return pose.time > time; });
    CHECK(next != poses.begin());
    return (next - 1)->position;
}

struct Commit
{
    double target;
    Poses poses;
};

// Replay the real events through the scheduler, including both packets
// received in the same turn at lift-off. Then sample the replacement
// animations independently, as if they reached the server on different turns.
std::vector<QPointF> replay(const std::string &path, int id, bool late, QPointF expected, int count)
{
    std::ifstream file(path + "/" + std::to_string(id) + ".txt");
    PanReplay trace;
    CHECK(trace.read(file));
    PanFrameTiming timing;
    PanMotion motion;
    QPointF position(trace.left, trace.top), finger;
    std::vector<Commit> commits;
    double start = 0;
    int rawGaps = 0;
    for (auto i = trace.inputs.begin(); i != trace.inputs.end();) {
        const auto first = *i;
        const int index = trace.frame(first);
        const double target = 10 + (index + 1) * T;
        const auto turn = timing.open(target, T);
        if (!index && late)
            timing.endBatch(turn);
        const auto old = position;
        auto e = first;
        PanFrameTiming::Ticket ticket = 0;
        double arrival = 0;
        do {
            e = *i++;
            position += QPointF(e.dx, e.dy);
            // The only edge these recordings reach is the left edge in #11.
            position.setX(std::min(0., position.x()));
            arrival = 10 + .0006 + e.arrivalNs * 1e-9;
            const auto current = timing.schedule(arrival, true);
            if (current)
                ticket = current;
        } while (i != trace.inputs.end() && trace.frame(*i) == index && (i->dx || i->dy));
        const bool ends = i != trace.inputs.end() && i->momentum == 8 && trace.frame(*i) == index;
        if (i != trace.inputs.end() && !i->dx && !i->dy)
            ++i;
        const double now = std::max(target - T + .0007, arrival) + .0001;
        CHECK(ticket && now < target);
        const double boundary = timing.consume(ticket, now);
        CHECK(std::abs(boundary - target - (late ? 1.5 : .5) * T) < 1e-8);
        const PanFrame frame{ boundary,
                              T,
                              e.momentum ? 1 + e.eventNs * 1e-9 : 0,
                              e.momentum ? 1 + first.eventNs * 1e-9 : 0,
                              first.momentum == 1,
                              ends };
        const auto &poses = motion.update(now, frame, old, position);
        CHECK(poses.back().position == position);
        CHECK(poses.size() >= 2 && poses.size() <= 12);
        for (size_t j = 1; j < poses.size(); ++j)
            CHECK(poses[j].time > poses[j - 1].time);
        if (!e.momentum) {
            finger = position;
            CHECK(poses.back().time == boundary);
        } else if (!start) {
            start = boundary;
        } else {
            rawGaps += target - commits.back().target > 1.5 * T;
        }
        commits.push_back({ target, poses });
    }
    CHECK(position - finger == expected);
    CHECK(rawGaps == (id == 101 ? 36 : id == 102 ? 41 : 0));
    CHECK(std::abs(commits.back().poses.back().time - start - (count - 1) * T) < 1e-8);
    std::vector<QPointF> reference;
    for (int pattern = 0; pattern < 4; ++pattern) {
        size_t current = 0;
        QPointF prior = finger;
        double priorSpeed = 0;
        for (int j = 0; j < count; ++j) {
            const double time = start + (j + .5) * T;
            while (current + 1 < commits.size()) {
                const double offset = pattern < 2 ? pattern : (current + pattern) % 2;
                if (commits[current + 1].target + offset * T > time + 1e-8)
                    break;
                ++current;
            }
            const auto point = sample(commits[current].poses, time);
            if (!pattern)
                reference.push_back(point);
            else
                CHECK(point == reference[j]);
            const auto step = point - prior;
            CHECK(!step.isNull());
            CHECK(step.x() * expected.x() >= 0 && step.y() * expected.y() >= 0);
            const double speed = std::hypot(step.x(), step.y());
            if (j && j <= 60 && (id == 101 || id == 102))
                CHECK(std::max(speed, priorSpeed) < 1.5 * std::min(speed, priorSpeed));
            prior = point;
            priorSpeed = speed;
        }
        CHECK(prior == position);
    }
    std::printf("#%d %s: %d long intervals in source, %d distinct positions, net %.3f %.3f\n", id,
                late ? "late" : "early", rawGaps, count, expected.x(), expected.y());
    return reference;
}

void steady(double period)
{
    for (const int stride : { 1, 2 }) {
        PanMotion m;
        QPointF p;
        for (int i = 0; i < 216; ++i) {
            const double s = 10 + stride * i * period;
            const auto next = p + QPointF(.125, -.0625);
            const auto &poses =
                    m.update(s - 2.4 * period, { s, period, s + 5, s + 5, !i }, p, next);
            CHECK(poses.back().time == s && poses.back().position == next);
            CHECK(sample(poses, s - .5 * period) == p);
            p = next;
        }
    }
}

void interrupted()
{
    const QPointF native(5.125, -2.75);
    auto interrupt = [=](PanFrame replacement, QPointF target) {
        PanMotion m;
        const auto &burst = m.update(10 - 1.4 * T, { 10, T, 1 + T, 1, true }, { }, native);
        CHECK(burst.size() == 3 && burst[1].position == native / 2);
        const auto &next = m.update(10 - .4 * T, replacement, native, target);
        CHECK(next.back().position == target && next.back().time == replacement.boundary);
        CHECK(sample(next, 10 + T / 2) == native / 2);
        m.reset();
        CHECK(m.update(10, { 10 + T, T }, { }, native).size() == 2);
    };
    interrupt({ 10 + T, T }, native * 2);
    interrupt({ 10 + T, T, 1 + 2 * T }, -native);
    interrupt({ 10 + T, T, 1 }, native * 2);
    interrupt({ 10 + T, T, 1 + 2 * T, 1 + 2 * T, true }, native * 2);
    interrupt({ 10 + T, 2 * T, 1 + 3 * T }, native * 2);
    interrupt({ 10 + T, T, 1 + 2 * T, 0, false, true }, native * 2);

    PanMotion m;
    m.update(10 - 1.4 * T, { 10, T, 1 + T, 1, true }, { }, native);
    const auto stop = native + QPointF(.125, -.0625);
    const auto &tail = m.update(10 + 2.6 * T, { 10 + 4 * T, T, 1 + 5 * T }, native, stop);
    CHECK(tail.size() == 9 && tail.back().position == stop);
    const auto &contact = m.update(10 + 3.6 * T, { 10 + 5 * T, T }, stop, native);
    CHECK(contact.back().time == 10 + 5 * T && contact.back().position == native);
}
} // namespace

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    const auto compare = [&](int id, QPointF net, int count) {
        const auto early = replay(argv[1], id, false, net, count);
        const auto late = replay(argv[1], id, true, net, count);
        CHECK(early == late);
    };
    compare(101, { 0, -2004 }, 144);
    compare(102, { -725, 2060 }, 143);
    compare(33, { -2311, 0 }, 96);
    compare(11, { 308, -354 }, 51);
    compare(68, { -1290, 457 }, 62);
    for (double hz : { 60., 120., 240. })
        steady(1 / hz);
    interrupted();
}
