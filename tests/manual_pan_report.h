#pragma once

#include "performance_display_probe.h"
#include <QDir>
#include <QJsonObject>
#include <vector>

// Append only plain values on the UI thread. Serialize after the event loop exits.
struct PanRecord
{
    const char *kind;
    double time;
    double stamp = 0, finished = 0;
    double arrival = 0, target = 0, period = 0, boundary = 0;
    double zoom = 0, magnification = 0;
    QPointF delta;
    QRectF bounds;
    QSize viewport;
    quint64 requests = 0, geometry = 0;
    int phase = 0, momentum = 0;
    int movieFrame = -1;
    bool shift = false, afterBatch = false, pending = false, running = false;
    bool onTick = false, accepted = false;
};

struct PanRecording
{
    double start = 0;
    QJsonObject metadata;
    std::vector<PanRecord> records;
    QList<PerformanceDisplayProbe::Sample> frames;
    bool save(const QDir &directory) const;
};
