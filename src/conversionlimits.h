#ifndef CONVERSIONLIMITS_H
#define CONVERSIONLIMITS_H

#include <QSize>
#include <QString>

namespace ImageConversion {
constexpr int MaxFrames = 1000;
constexpr qint64 MaxStagedBytes = 1024LL * 1024 * 1024;
bool representableRaster(QSize size);
// Requires a representable raster.
qint64 bmpOutputBytes(QSize size);
int encoderSideLimit(const QString &target);
bool validSize(QSize size, const QString &target = { });
} // namespace ImageConversion

#endif
