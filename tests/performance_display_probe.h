#ifndef PERFORMANCE_DISPLAY_PROBE_H
#define PERFORMANCE_DISPLAY_PROBE_H

#include <QList>
#include <QRect>
#include <functional>
#include <memory>

class PerformanceDisplayProbe
{
public:
    enum class Status { Changed, Repeated, Idle, Other };
    struct Sample
    {
        double time;
        Status status;
        quint64 hash = 0;
    };
    struct Tick
    {
        double input;
        double period;
        double target;
        double finished;
    };
    QList<Sample> samples() const;
    explicit PerformanceDisplayProbe(const QRect &globalViewport);
    // Restrict interactive measurements to our own window, even when it moves.
    explicit PerformanceDisplayProbe(quintptr windowId);
    ~PerformanceDisplayProbe();
    bool available() const;
    unsigned frameCount() const;
    double maximumFramesPerSecond() const;
    QList<double> changedFrameTimes() const;
    static bool driveFrames(quintptr windowId, int count,
                            const std::function<void(int, double)> &input,
                            QList<Tick> *ticks = nullptr);

private:
    struct State;
    std::shared_ptr<State> state;
};

#endif
