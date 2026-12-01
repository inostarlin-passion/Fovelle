#ifndef FILENAVIGATION_H
#define FILENAVIGATION_H

#include "qvnamespace.h"

namespace FileNavigation {
struct Destination
{
    int index = -1;
    int direction = 0;
    bool reachedEnd = false;
};

Destination destination(Qv::GoToFileMode mode, int current, int requested, int fileCount,
                        bool wrap);
bool reportsBoundary(Qv::GoToFileMode mode, bool slideshowRunning);
} // namespace FileNavigation

#endif
