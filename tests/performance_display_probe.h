#ifndef PERFORMANCE_DISPLAY_PROBE_H
#define PERFORMANCE_DISPLAY_PROBE_H

#include <QRect>
#include <memory>

class PerformanceDisplayProbe
{
public:
    explicit PerformanceDisplayProbe(const QRect &globalViewport);
    ~PerformanceDisplayProbe();
    bool available() const;
    unsigned frameCount() const;
    double maximumFramesPerSecond() const;

private:
    struct State;
    std::shared_ptr<State> state;
};

#endif
