#pragma once

#include "performance_display_probe.h"
#include "trackpad_trajectory.h"
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QWindow>

// Shared with the standalone qView reference. Begin does not necessarily
// carry motion. Time the first *moving* event, including when it is Begin.
namespace TrackpadStart {
// Keep the native display link and deadline timers dispatching between inputs.
inline void dispatchFor(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

inline bool run(QGraphicsView &view, const QString &backend,
                const std::function<bool()> &submitted = { })
{
    using namespace TrackpadTrajectory;
    const bool capture = qEnvironmentVariableIsSet("FOVELLE_CAPTURE_START");
    std::unique_ptr<PerformanceDisplayProbe> probe;
    if (capture) {
        if (qgetenv("FOVELLE_TRACKPAD_PACING") != "timer")
            return false;
        probe = std::make_unique<PerformanceDisplayProbe>(
                QRect(view.viewport()->mapToGlobal(QPoint()), view.viewport()->size()));
        dispatchFor(600);
        if (!probe->available())
            return false;
    }
    bool ok = true;
    const auto origin = position(view);
    for (bool movingBegin : { false, true }) {
        for (bool half : { false, true }) {
            for (int direction : { 1, -1 }) {
                if (capture)
                    dispatchFor(600);
                const QPoint start = position(view);
                if (!movingBegin) {
                    ok &= scroll(view, { }, { }, Qt::ScrollBegin);
                    ok &= position(view) == start;
                    if (capture)
                        dispatchFor(25);
                }
                QList<double> inputs;
                int immediate = 0;
                int first = 0;
                bool geometry = true;
                const auto step = [&](int i, double time) {
                    const int units = i == 0 ? (half ? 1 : 2) : (half && i == 11 ? 13 : 12);
                    const int delta = direction * units;
                    const QPoint before = position(view);
                    inputs.append(time);
                    ok &= scroll(view, { delta / 2, 0 }, { delta, 0 },
                                 i == 0 && movingBegin ? Qt::ScrollBegin : Qt::ScrollUpdate);
                    const QPoint now = position(view);
                    if (i == 0)
                        first = now.x() - before.x();
                    if (now != before)
                        ++immediate;
                    if (submitted)
                        geometry &= submitted();
                    ok &= now == start - QPoint(direction * (1 + 6 * i), 0);
                };
                if (capture) {
                    if (!PerformanceDisplayProbe::driveFrames(
                                view.window()->windowHandle()->winId(), 12, step))
                        return false;
                } else {
                    for (int i = 0; i < 12; ++i)
                        step(i, 0);
                }
                ok &= scroll(view, { }, { }, Qt::ScrollEnd);
                ok &= immediate == 12 && geometry;
                QJsonObject row{ { "backend", backend },  { "moving_begin", movingBegin },
                                 { "half", half },        { "direction", direction },
                                 { "first", first },      { "moved", immediate },
                                 { "geometry", geometry } };
                if (capture) {
                    dispatchFor(120);
                    const auto relative = [&](const QList<double> &times) {
                        QJsonArray offsets;
                        for (double t : times)
                            if (t >= inputs.first() && t <= inputs.last() + 0.1)
                                offsets.append(qRound64((t - inputs.first()) * 1e6));
                        return offsets;
                    };
                    row.insert("hz", probe->maximumFramesPerSecond());
                    row.insert("input_us", relative(inputs));
                    row.insert("capture_us", relative(probe->changedFrameTimes()));
                }
                qInfo().noquote() << "PAN_START"
                                  << QJsonDocument(row).toJson(QJsonDocument::Compact);
                ok &= position(view) == start - QPoint(direction * 67, 0);
            }
        }
    }
    return ok && position(view) == origin;
}
} // namespace TrackpadStart
