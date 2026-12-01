#include "filenavigation.h"
#include <QRandomGenerator>

bool FileNavigation::reportsBoundary(Qv::GoToFileMode mode, bool slideshowRunning)
{
    return !slideshowRunning
            || (mode != Qv::GoToFileMode::Next && mode != Qv::GoToFileMode::Previous);
}

FileNavigation::Destination FileNavigation::destination(Qv::GoToFileMode mode, int current,
                                                        int requested, int fileCount, bool wrap)
{
    using Mode = Qv::GoToFileMode;
    if (fileCount <= 0)
        return { };

    switch (mode) {
    case Mode::Constant:
        return { requested, 0, false };
    case Mode::First:
        return { 0, 1, false };
    case Mode::Previous:
        if (current == 0)
            return { wrap ? fileCount - 1 : current, -1, !wrap };
        return { current - 1, -1, false };
    case Mode::Next:
        if (current == fileCount - 1)
            return { wrap ? 0 : current, 1, !wrap };
        return { current + 1, 1, false };
    case Mode::Last:
        return { fileCount - 1, -1, false };
    case Mode::Random:
        if (fileCount > 1) {
            const int random = QRandomGenerator::global()->bounded(fileCount - 1);
            return { random + (random >= current ? 1 : 0), 1, false };
        }
        return { current, 1, false };
    }
    return { current, 0, false };
}
