#pragma once

#include <atomic>
#include <QtGlobal>

// The drawable callback can run off the main thread. A callback without a
// display time is useful evidence, but cannot anchor a presentation interval.
struct PresentationTiming
{
    std::atomic<quint64> submittedFrameCount{ 0 };
    std::atomic<quint64> presentedFrameCount{ 0 };
    std::atomic<quint64> zeroPresentedTimeCount{ 0 };
    std::atomic<double> lastSubmittedTimestamp{ 0 };
    std::atomic<double> lastCallbackTimestamp{ 0 };
    std::atomic<double> lastReportedPresentedTime{ 0 };
    std::atomic<double> lastPresentedTime{ 0 };
    std::atomic<double> lastPresentedIntervalMilliseconds{ 0 };

    quint64 record(double reported, double callback)
    {
        lastCallbackTimestamp.store(callback);
        lastReportedPresentedTime.store(reported);
        if (reported <= 0) {
            ++zeroPresentedTimeCount;
            return 0;
        }
        const double previous = lastPresentedTime.exchange(reported);
        lastPresentedIntervalMilliseconds.store(previous > 0 ? (reported - previous) * 1000 : 0);
        return ++presentedFrameCount;
    }
};
