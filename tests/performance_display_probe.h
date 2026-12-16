#ifndef PERFORMANCE_DISPLAY_PROBE_H
#define PERFORMANCE_DISPLAY_PROBE_H

#include <QList>
#include <QRect>
#include <functional>
#include <memory>

class PerformanceDisplayProbe
{
public:
    explicit PerformanceDisplayProbe(const QRect &globalViewport);
    ~PerformanceDisplayProbe();
    bool available() const;
    unsigned frameCount() const;
    double maximumFramesPerSecond() const;
    QList<double> changedFrameTimes() const;
    static bool driveFrames(quintptr windowId, int count,
                            const std::function<void(int, double)> &input);

private:
    struct State;
    std::shared_ptr<State> state;
};

#endif
