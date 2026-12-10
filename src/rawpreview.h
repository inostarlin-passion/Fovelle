#ifndef RAWPREVIEW_H
#define RAWPREVIEW_H

#include <ImageIO/ImageIO.h>

CGImageRef copyEmbeddedRawThumbnail(CGImageSourceRef source, int longestEdge) CF_RETURNS_RETAINED;
CGImageRef copyEmbeddedRawJpeg(CFURLRef url) CF_RETURNS_RETAINED;
CGImageRef copyDevelopedKodakRaw(CFURLRef url, bool halfSize,
                                 bool (*canceled)() = nullptr) CF_RETURNS_RETAINED;
CGImageRef copyDevelopedKodakRaw(const void *bytes, size_t length) CF_RETURNS_RETAINED;
CGImageRef copyDevelopedRaw(CFURLRef url, bool kodakOnly,
                            bool (*canceled)() = nullptr) CF_RETURNS_RETAINED;

#endif
