#ifndef AXRPREVIEW_H
#define AXRPREVIEW_H

#include <CoreGraphics/CoreGraphics.h>

bool hasSonyExtendedRawLayout(CFURLRef url);
// Returns the largest display-ready JPEG in a Sony AXR file, oriented for display.
CGImageRef copySonyAXRPreview(CFURLRef url, int longestEdge = 0) CF_RETURNS_RETAINED;
CGImageRef copySonyAXRPreview(int fd, int longestEdge = 0) CF_RETURNS_RETAINED;

#endif
