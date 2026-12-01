#ifndef CONVERSIONLIMITS_H
#define CONVERSIONLIMITS_H

#include <QSize>
#include <QString>

namespace ImageConversion {
constexpr int MaxFrames = 1000;
constexpr qint64 MaxFileBytes = 1024LL * 1024 * 1024;
int encoderSideLimit(const QString &target);
qint64 conversionMemoryBudget();
bool validSize(QSize size, const QString &target = { });
} // namespace ImageConversion

#endif
