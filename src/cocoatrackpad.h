#pragma once

#include "panframetiming.h"
#include <QPointer>
#include <QTimer>

struct PanFrame;
class QWidget;
class NativeImagePresentation;
#ifdef __OBJC__
@class NSEvent;
@class CADisplayLink;
@class NSObject;
#else
class NSEvent;
class CADisplayLink;
class NSObject;
#endif

#ifdef FOVELLE_PAN_TESTING
class QVGraphicsView;
class QRectF;

// Main thread only. Observe the actual clock without running a second display link.
struct CocoaPanObserver
{
    inline static CocoaPanObserver *active = nullptr;
    virtual ~CocoaPanObserver() = default;
    virtual void input(QVGraphicsView *, NSEvent *, double arrival, bool shift,
                       const QRectF &bounds, quint64 requests) = 0;
    virtual void tick(QWidget *, double callback, double target, double period) = 0;
    virtual void recovery(QWidget *, double now, double target, double period, double refresh,
                          bool accepted) = 0;
    virtual void attempt(QWidget *, double arrival, double now, double target, double period,
                         bool onTick, bool accepted) = 0;
    virtual void write(QWidget *) = 0;
    virtual void paint(QVGraphicsView *target, const QRectF &bounds) = 0;
};
#endif

// A window's image panes share a single display opportunity.
class CocoaPanClock final : public QObject
{
    Q_OBJECT
public:
    explicit CocoaPanClock(QWidget *window);
    ~CocoaPanClock() override;
    bool running() const;
    int watchdogInterval() const { return watchdog.isActive() ? watchdog.interval() : 0; }
    static CocoaPanClock *forWindow(QWidget *window);
    void sustain();
    PanFrame directGestureFrame() const;
    void wake();
    void request(NativeImagePresentation *pane);

signals:
    void parked();

private:
    friend class NativeImagePresentation;
    friend class CocoaTrackpad;
    bool hasPending();
    void endActivity();
    void park();
    void tick();
    enum class Dispatch { Input, DisplayLink, Recovery };
    void schedule(Dispatch source = Dispatch::Input);
    bool recoverRefresh();
    void armRefreshCheck();
    void drain(double switchTime = 0);
    CADisplayLink *link = nullptr;
    NSObject *activity = nullptr;
    quint32 tickDisplay = 0;
    QTimer watchdog;
    QTimer refreshCheck;
    QList<QPointer<NativeImagePresentation>> pending;
    QList<QPointer<NativeImagePresentation>> interpolating;
    PanFrameTiming timing;
    struct Sample
    {
        double arrival = 0;
        int momentum = 0;
        double stamp = 0;
        double firstStamp = 0;
        bool beginsMomentum = false;
        bool endsMomentum = false;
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
