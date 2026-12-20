#pragma once

#include "panframetiming.h"
#include <QPointer>
#include <QTimer>

class QWidget;
class NativeImagePresentation;
#ifdef __OBJC__
@class NSEvent;
@class CADisplayLink;
#else
class NSEvent;
class CADisplayLink;
#endif

// A window's native image panes share a single display opportunity.
class CocoaPanClock final : public QObject
{
    Q_OBJECT
public:
    explicit CocoaPanClock(QWidget *window);
    ~CocoaPanClock() override;
    bool running() const;
    void wake();
    void request(NativeImagePresentation *pane);

private:
    friend class NativeImagePresentation;
    friend class CocoaTrackpad;
    bool hasPending();
    void tick();
    void schedule(bool onTick = false);
    void drain(double switchTime = 0);
    CADisplayLink *link = nullptr;
    QTimer watchdog;
    QTimer refreshCheck;
    QList<QPointer<NativeImagePresentation>> pending;
    PanFrameTiming timing;
    struct Sample
    {
        double arrival = 0;
        int momentum = 0;
    };
    Sample eventSample;
    Sample pendingSample;
    double lastArrival = 0;
    int lastMomentumPhase = 0;
    bool lastBatchEnded = false;
    double lastTarget = 0;
    double lastPeriod = 0;
    double lastSwitch = 0;
    double lastWrite = 0;
};

class CocoaTrackpad
{
public:
    static void install(QObject &application);
    bool handle(NSEvent *event);

private:
    QPointer<QWidget> receiver;
    QPointer<CocoaPanClock> clock;
    bool shift = false;
    bool scrolling = false;
};
