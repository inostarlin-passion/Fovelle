#ifndef FILENAVIGATION_H
#define FILENAVIGATION_H

#include "qvnamespace.h"

namespace FileNavigation {
enum class Origin { User, Slideshow, AfterDelete };

struct Destination
{
    int index = -1;
    int direction = 0;
    bool reachedEnd = false;
};

Destination destination(Qv::GoToFileMode mode, int current, int requested, int fileCount,
                        bool wrap);
} // namespace FileNavigation

#endif
