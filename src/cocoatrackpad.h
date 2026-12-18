#pragma once

#include <QPointer>

class QVGraphicsView;
#ifdef __OBJC__
@class NSEvent;
#else
class NSEvent;
#endif

class CocoaTrackpad
{
public:
    static void install(QObject &application);
    bool handle(NSEvent *event);

private:
    QPointer<QVGraphicsView> receiver;
    bool shift = false;
    bool scrolling = false;
};
