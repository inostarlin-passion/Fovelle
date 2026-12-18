#pragma once

#include <QPointer>

class QWidget;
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
    QPointer<QWidget> receiver;
    bool shift = false;
    bool scrolling = false;
};
