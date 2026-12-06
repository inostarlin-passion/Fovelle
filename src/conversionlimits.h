#ifndef CONVERSIONLIMITS_H
#define CONVERSIONLIMITS_H

#include <QSize>
#include <QString>

namespace ImageConversion {
constexpr int MaxFrames = 1000;
constexpr qint64 MaxStagedBytes = 1024LL * 1024 * 1024;
int encoderSideLimit(const QString &target);
bool validSize(QSize size, const QString &target = { });
} // namespace ImageConversion

#endif
