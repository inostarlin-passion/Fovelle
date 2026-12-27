#pragma once
#include <QByteArray>
#include <QString>
#include <memory>
#import <CoreImage/CoreImage.h>

namespace CocoaImageInternal {
// Optional accelerator for a single, non-reordered visual track. libheif
// remains authoritative for track selection, edits, looping and orientation.
class VideoTrack
{
public:
    virtual ~VideoTrack() = default;
    virtual CIImage *decode(int frame, int &depth, int &delay) = 0;
    static std::unique_ptr<VideoTrack> open(const QString &path, const QByteArray &data,
                                            quint32 trackID, int count, quint32 timescale);
};
} // namespace CocoaImageInternal
