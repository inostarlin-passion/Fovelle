#include "panframetiming.h"
#include "panmotion.h"
#include "panreplay.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
std::vector<QPointF> replay(const std::string &path, int id, bool late, QPointF expected, int count,
                            int gaps, int extra, bool direct = false)
{
    std::ifstream file(path + "/" + std::to_string(id) + ".txt");
    PanReplay trace;
    CHECK(trace.read(file));
    PanFrameTiming timing;
    PanMotion motion;
    QPointF position(trace.left, trace.top), finger, lastContact;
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
        PanFrame frame;
        frame.period = T;
        PanFrameTiming::Ticket ticket = 0;
        double arrival = 0;
        do {
            const auto input = *i++;
            if (input.momentum == 8)
                frame.endsMomentum = true;
            auto next = position + QPointF(input.dx, input.dy);
            // #11 and HDR #119 reach the left edge. HDR #131 slides
            // along the right edge from the start. Empty lifts and fully
            // clipped packets do not retime the pending geometry.
            next.setX(std::min(0., next.x()));
            if (id == 131)
                next.setX(std::max(double(trace.left), next.x()));
            if (position == next)
                continue;
            if (input.finger) {
                frame.fingerDelta += next - position;
                frame.firstStamp = 1 + input.eventNs * 1e-9;
                lastContact = next;
            } else {
                const auto stamp = 1 + input.eventNs * 1e-9;
                if (!frame.stamp) {
                    frame.firstStamp = stamp;
                    frame.beginsMomentum = input.momentum == 1;
                }
                frame.stamp = stamp;
            }
            position = next;
            arrival = 10 + .0006 + input.arrivalNs * 1e-9;
            const auto current = timing.schedule(arrival, true, direct && input.finger);
            if (current)
                ticket = current;
        } while (i != trace.inputs.end() && trace.frame(*i) == index);
        if (position == old)
            continue;
        const double now = std::max(target - T + .0007, arrival) + .0001;
        CHECK(ticket && now < target);
        const double boundary = timing.consume(ticket, now);
        frame.directPan = direct && !frame.stamp;
        CHECK(std::abs(boundary - target - (late && !direct ? 1.5 : .5) * T) < 1e-8);
        frame.boundary = boundary;
        const auto &poses = motion.update(now, frame, old, position);
        CHECK(poses.back().position == position);
        CHECK(poses.size() >= (frame.directPan ? 1 : 2) && poses.size() <= 12);
        for (size_t j = 1; j < poses.size(); ++j) {
            CHECK(poses[j].time > poses[j - 1].time);
            // The Qt scene is positioned relative to the logical endpoint.
            // Compare with independent absolute sampling of the CA timeline.
            const auto time = (poses[j].time + poses[j - 1].time) / 2;
            CHECK(position + motion.offsetAt(time) == sample(poses, time));
        }
        CHECK(motion.offsetAt(poses.back().time).isNull());
        if (!frame.stamp) {
            finger = position;
            CHECK(poses.back().time == (poses.size() == 1 ? now : boundary));
        } else if (!start) {
            start = boundary;
        } else {
            rawGaps += target - commits.back().target > 1.5 * T;
        }
        commits.push_back({ target, poses });
    }
    CHECK(position - lastContact == expected);
    CHECK(rawGaps == gaps);
    const double lastWrite = commits.back().target + (late && !direct ? 1.5 : .5) * T;
    CHECK(std::abs(lastWrite - start - (count - 1) * T) < 1e-8);
    CHECK(std::abs(commits.back().poses.back().time - lastWrite - extra * T) < 1e-8);
    count += extra;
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
            if (step.isNull())
                std::fprintf(stderr, "#%d repeated at refresh %d\n", id, j);
            CHECK(!step.isNull());
            if (!j) {
                const auto shared = lastContact - finger;
                CHECK((point.x() - lastContact.x()) * shared.x() >= 0);
                CHECK((point.y() - lastContact.y()) * shared.y() >= 0);
            }
            CHECK(step.x() * expected.x() >= 0 && step.y() * expected.y() >= 0);
            const double speed = std::hypot(step.x(), step.y());
            if (j && j <= 60 && gaps)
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

// Optional full-session check. Preserve the actual coalescing, clipping,
// phase and switch times from the recorder. This measures scheduled poses,
// independently of missing ScreenCaptureKit samples.
void session(const char *timeline)
{
    QFile input(QString::fromLocal8Bit(timeline));
    CHECK(input.open(QIODevice::ReadOnly));
    PanMotion motion;
    PanFrame pending;
    Poses committed;
    QPointF native, displayed;
    double boundary = 0;
    int requests = 0, seq = 0, gestures = 0, writes = 0, samples = 0, repeats = 0;
    int extra = 0, longest = 0;
    const auto visit = [&](double time) {
        auto current = sample(committed, time + T / 2);
        ++samples;
        repeats += current == displayed;
        displayed = current;
    };
    while (!input.atEnd()) {
        const auto row = QJsonDocument::fromJson(input.readLine()).object();
        CHECK(!row.isEmpty());
        const auto kind = row["kind"].toString();
        if (kind != "input" && kind != "write")
            continue;
        const auto bounds = row["bounds"].toArray();
        const QPointF point(bounds.at(0).toDouble(), bounds.at(1).toDouble());
        if (kind == "input") {
            const int phase = row["phase"].toInt(), momentum = row["momentum"].toInt();
            if (phase == 1) {
                motion.reset();
                boundary = 0;
                native = point - QPointF(row["dx"].toDouble(), row["dy"].toDouble());
            }
            if (pending.stamp && momentum == 8)
                pending.endsMomentum = true;
            if (row["requests"].toInt() == requests)
                continue;
            requests = row["requests"].toInt();
            seq = row["seq"].toInt();
            const auto stamp = row["event_s"].toDouble();
            if (!pending.stamp)
                pending.firstStamp = stamp;
            if (momentum) {
                pending.beginsMomentum |= momentum == 1;
                pending.stamp = stamp;
            } else {
                pending.fingerDelta = point - native;
            }
            continue;
        }
        CHECK(seq == row["input_seq"].toInt());
        pending.boundary = row["switch_s"].toDouble();
        pending.period = row["period_s"].toDouble();
        CHECK(std::abs(pending.period - T) < 1e-7);
        if (pending.stamp && boundary) {
            // No later write can replace a switch before its own boundary.
            const int turns = int(std::round((pending.boundary - boundary) / T));
            CHECK(turns > 0);
            for (int i = 1; i < turns; ++i)
                visit(boundary + i * T);
        }
        pending.directPan = !pending.stamp;
        committed = motion.update(row["ca_s"].toDouble(), pending, native, point);
        CHECK(committed.back().position == point);
        if (pending.stamp) {
            ++writes;
            if (!boundary) {
                ++gestures;
                displayed = native;
            }
            boundary = pending.boundary;
            visit(boundary);
            extra = int(std::round((committed.back().time - boundary) / T));
        } else {
            CHECK(committed.back().time
                  == (committed.size() == 1 ? row["ca_s"].toDouble() : pending.boundary));
            longest = std::max(longest, extra);
            boundary = 0;
        }
        native = point;
        pending = { };
    }
    std::printf("Session: %d gestures, %d momentum writes, %d refreshes, %d repeats, "
                "longest final interpolation %d turns\n",
                gestures, writes, samples, repeats, std::max(longest, extra));
    CHECK(gestures > 0 && repeats == 0);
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

void sharedLift()
{
    const QPointF finger(-1.125, .625), inertia(-2.25, .75);
    const auto end = finger * 2 + inertia;
    PanMotion motion;
    motion.update(10 - 1.4 * T, { 10, T, 0, 1 }, { }, finger);
    const auto &shared = motion.update(
            10 - .4 * T, { 10 + T, T, 1 + T, 1 + T, true, false, finger }, finger, end);
    CHECK(sample(shared, 10 + .5 * T) == finger);
    const auto first = sample(shared, 10 + 1.5 * T);
    CHECK(first == finger * 2 + inertia / 3);
    CHECK(shared.back().position == end);
    const auto &contact = motion.update(10 + .6 * T, { 10 + 2 * T, T }, end, end - finger);
    CHECK(sample(contact, 10 + 1.5 * T) == first);
    CHECK(contact.back().time == 10 + 2 * T && contact.back().position == end - finger);

    // Opposite directions in one turn must not introduce an overshoot.
    const auto reverse = end - finger * 2;
    const auto &direct = motion.update(10 + 1.6 * T, { 10 + 3 * T, T, 2, 2, true, false, finger },
                                       end - finger, reverse);
    CHECK(direct.back().time == 10 + 3 * T && direct.back().position == reverse);
}

void recovery()
{
    PanMotion motion;
    const QPointF finger(1.25, -.5), delta(2.75, -.875);
    motion.update(10 - 1.4 * T, { 10, T, 0, 1 }, { }, finger);
    auto native = finger * 2 + delta;
    motion.update(10 - .4 * T, { 10 + T, T, 1 + T, 1 + T, true, false, finger }, finger, native);
    for (int i = 2; i < 100; ++i) {
        const auto boundary = 10 + i * T;
        const auto stamp = 1 + i * T;
        const auto &poses = motion.update(boundary - 1.4 * T, { boundary, T, stamp, stamp }, native,
                                          native + delta);
        const auto point = sample(poses, boundary + T / 2);
        // A clean stream must recover completely, with no extra frame
        // even if its very first write combined the lift and momentum.
        CHECK(point.x() > native.x() && point.y() < native.y());
        native += delta;
        CHECK(poses.back().position == native);
        if (i > 48)
            CHECK(point == native && poses.back().time == boundary);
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
        CHECK(m.offsetAt(10).isNull());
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

void directGestures(double period)
{
    PanMotion motion;
    const auto first = PanFrame::direct(10, period, 10 + .2 * period);
    CHECK(std::abs(first.boundary - (10 + 1.5 * period)) < 1e-9);
    CHECK(PanFrame::direct(10, 0, 10).boundary == 0);
    CHECK(PanFrame::direct(10, period, 10 - period).boundary == 0);
    CHECK(PanFrame::direct(10, period, 10 + period * 2).boundary == 0);
    CHECK(PanFrame::direct(10, period, NAN).boundary == 0);
    CHECK(PanFrame::direct(10, period, 10 + period * 1.26).boundary == 0);
    for (int phase = 26; phase <= 49; ++phase) {
        const double start = 10 + period;
        const double target = 10 + 2 * period;
        const double now = start + phase * period / 100;
        const auto frame = PanFrame::direct(10, period, now, start, target);
        CHECK(std::abs(frame.boundary - first.boundary - period) < 1e-9);
        CHECK(!PanFrame::direct(10, period, now, 10, start).boundary);
        CHECK(!PanFrame::direct(10, period, now, target, target + period).boundary);
        CHECK(!PanFrame::direct(10, period, now, start, INFINITY).boundary);
        PanMotion pinch;
        const PanMotion::Linear a{ 1, 0, 0, 1 }, b{ 2, 0, 0, 2 };
        pinch.update(10 + .26 * period, first, { }, { 1, 1 }, a, b);
        const auto &poses = pinch.update(now, frame, { 1, 1 }, { }, b, a);
        CHECK(poses.size() == 3 && poses[1].linear == b && poses.back().linear == a);
        const auto slower = PanFrame::direct(start, period, now, start, start + 2 * period);
        CHECK(std::abs(slower.period - 2 * period) < 1e-9);
    }
    // A display callback can arrive before NSScreen publishes this refresh.
    PanMotion sequence;
    for (int i = 0; i < 192; ++i) {
        const double current = 10 + i * period;
        const double refresh = current - (i % 3 == 1 ? period : 0);
        const double now = current + .09 * period;
        const auto frame = PanFrame::direct(refresh, period, now);
        CHECK(std::abs(frame.boundary - (current + 1.5 * period)) < 1e-9);
        const auto &steps = sequence.update(now, frame, { double(i), 0 }, { double(i + 1), 0 });
        CHECK(steps.size() == (i ? 3 : 2));
        CHECK(steps.front().position.x() == (i ? i - 1 : 0));
        CHECK(steps.back().position.x() == i + 1);
        if (i)
            CHECK(std::abs(steps[1].time - (current + .5 * period)) < 1e-9);
    }
    const PanMotion::Linear original{ 1, 0, 0, 1 }, scaled{ 2, 0, 0, 2 }, rotated{ 0, -3, 3, 0 };
    const QPointF a(2, 3), b(-5, 10), c(-5, 11);
    motion.update(10 + .2 * period, first, a, b, original, scaled);
    const auto &replace = motion.update(10 + .4 * period, first, b, c, scaled, rotated);
    CHECK(replace.size() == 2 && replace.front().linear == original
          && replace.back().linear == rotated);
    const auto second = PanFrame::direct(10 + period, period, 10 + period * 1.1);
    const auto &poses = motion.update(10 + 1.1 * period, second, c, a, rotated, original);
    CHECK(poses.size() == 3 && poses[0].linear == original && poses[0].position == a);
    CHECK(poses[1].time == first.boundary && poses[1].linear == rotated && poses[1].position == c);
    CHECK(poses[2].linear == original && poses[2].position == a);
    CHECK(std::abs(poses[2].time - poses[1].time - period) < 1e-9);
    const auto &fresh = motion.update(11, { 11 + period, period }, a, b, original, scaled);
    CHECK(fresh.size() == 2 && fresh.front().linear == original && fresh.back().linear == scaled);
}

void reverseContact(double period)
{
    PanMotion contact;
    QPointF point;
    for (int i = 0; i < 3; ++i) {
        const double now = 10 + (i + .1) * period;
        PanFrame frame{ 10 + (i + 1.5) * period, period };
        frame.directPan = true;
        const QPointF next = point + QPointF(i == 2 ? -8 : 8, i == 1 ? -.1 : .1);
        const auto &poses = contact.update(now, frame, point, next);
        if (i == 1)
            CHECK(poses.size() == 3); // Ignore minor-axis jitter.
        if (i == 2) {
            CHECK(poses.size() == 2 && poses.front().time == now);
            CHECK(poses.front().position == point && poses.back().position == next);
            CHECK(poses.back().time == frame.boundary);
        }
        point = next;
    }
    for (QPointF step : { QPointF(8, .125), QPointF(.125, -8), QPointF(-8, 8) }) {
        PanMotion motion;
        QPointF position;
        // Begin with an unexpired inertial animation.
        motion.update(9.99, { 10 + period, period, 1, 1 }, -step, position);
        for (int i = 0; i < 128; ++i) {
            const auto delta = i % 4 < 2 ? step : -step;
            const double now = 10 + (i + .22) * period;
            PanFrame frame{ 10 + (i + 2.5) * period, period };
            frame.directPan = true;
            const auto &poses = motion.update(now, frame, position, position + delta);
            position += delta;
            CHECK(poses.back().position == position);
            if (i % 2 == 0) {
                CHECK(poses.size() == 1 && poses.front().time == now);
                CHECK(sample(poses, now) == position && motion.offsetAt(now).isNull());
            }
        }
        CHECK(position.isNull());
    }
}
} // namespace

int main(int argc, char **argv)
{
    CHECK(argc == 2 || argc == 3);
    std::string path = argv[1];
    const auto compare = [&](int id, QPointF net, int count, int gaps = 0, int extra = 0) {
        const auto early = replay(path, id, false, net, count, gaps, extra);
        const auto late = replay(path, id, true, net, count, gaps, extra);
        CHECK(early == late);
        for (bool afterBatch : { false, true })
            CHECK(early == replay(path, id, afterBatch, net, count, gaps, extra, true));
    };
    compare(101, { 0, -2004 }, 144, 36);
    compare(102, { -725, 2060 }, 143, 41);
    compare(33, { -2311, 0 }, 96);
    compare(11, { 308, -354 }, 51);
    compare(68, { -1290, 457 }, 62);
    // JPEG #3 misses a turn just after lift. #85 has two later gaps
    // while still decelerating. Include the last scheduled positions.
    compare(3, { 827, -393 }, 72, 1, 3);
    compare(85, { 1603, -496 }, 49, 2, 1);
    path += "/hdr";
    // Nine marker-adjacent gestures, then the preceding flicks and controls.
    compare(7, { 1220, -827 }, 137, 17);
    compare(61, { -2077, 0 }, 143, 28);
    compare(85, { 1699, 0 }, 139, 33);
    compare(88, { 1651, -1415 }, 147, 35);
    compare(114, { 2237, -1002 }, 151, 38);
    compare(119, { 1847, -1032 }, 140, 14);
    compare(168, { 828, -1169 }, 135, 17);
    compare(170, { 661, -926 }, 130, 17);
    compare(186, { 2598, -846 }, 148, 16);
    compare(118, { -1405, 1247 }, 59, 13);
    // #169 and #185 end one turn after the last displacement.
    compare(169, { 0, 1509 }, 76, 3, 1);
    compare(185, { -2713, 0 }, 62, 11, 1);
    compare(62, { 1164, -547 }, 59, 0);
    compare(131, { 0, 1294 }, 40, 1);
    compare(132, { 2408, -756 }, 64, 1);
    compare(133, { -1831, 1203 }, 56, 1);
    compare(172, { -1698, 0 }, 58, 1);
    for (double hz : { 60., 120., 240. }) {
        reverseContact(1 / hz);
        steady(1 / hz);
        directGestures(1 / hz);
    }
    sharedLift();
    recovery();
    interrupted();
    if (argc == 3)
        session(argv[2]);
}
