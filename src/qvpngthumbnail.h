#ifndef QVPNGTHUMBNAIL_H
#define QVPNGTHUMBNAIL_H

#include <QImage>
#include <optional>

struct PngHeader
{
    quint32 width = 0;
    quint32 height = 0;
    int bitsPerComponent = 0;
};
std::optional<PngHeader> probePngHeader(const QString &path);

// No value means the regular thumbnail path should handle the file. An empty
// image means the PNG requires the streaming path but could not be decoded.
std::optional<QImage> readLargePngThumbnail(const QString &path, int longestEdge,
                                            qint64 nativeFileLimit, qint64 nativePixelLimit,
                                            bool &limited);

#endif
