#ifndef HEIFSEQUENCE_P_H
#define HEIFSEQUENCE_P_H

#include "imageresources.h"
#include <ImageIO/ImageIO.h>

namespace CocoaImageInternal {
bool isHeifContainer(CFStringRef type);
bool isHeifSequence(CFStringRef type);
std::unique_ptr<QvImage::AnimatedImage> openHeifFrames(const QString &path,
                                                       CGImageSourceRef source);
} // namespace CocoaImageInternal

#endif
