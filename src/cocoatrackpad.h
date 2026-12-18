#pragma once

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
    void tick();
    void setFrameWindow(double target, double period);
    void schedule();
    void drain(double switchTime = 0);
    CADisplayLink *link = nullptr;
    QTimer watchdog;
    QList<QPointer<NativeImagePresentation>> pending;
    double unusedUntil = 0;
    double frameSwitchTime = 0;
    double framePeriod = 0;
    bool scheduled = false;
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
