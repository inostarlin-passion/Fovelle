#ifndef CONVERSIONPLANNING_H
#define CONVERSIONPLANNING_H

#include <QJsonObject>
#include <QSize>
#include <QStringList>
#include <atomic>

namespace ImageConversion {
constexpr double PixelsPerInch = 96;
QStringList formats();
double pixelsPerUnit(const QString &unit, int originalAxis);
QSize plannedSize(QSize original, const QJsonObject &options, bool vector);
QJsonObject preflight(const QJsonObject &request, const std::atomic_bool &cancel,
                      bool measure = false);
QJsonObject measureSizes(QJsonObject plan, const std::atomic_bool &cancel, bool quick = false);
QJsonObject replanBatchNames(QJsonObject plan, const QString &suffix,
                             const std::atomic_bool &cancel);
int pendingSources(const QJsonObject &plan);
} // namespace ImageConversion

#endif
