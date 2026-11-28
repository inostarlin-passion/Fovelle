#ifndef IMAGECONVERSION_H
#define IMAGECONVERSION_H

#include <QJsonObject>
#include <QSize>
#include <atomic>
#include <functional>

namespace ImageConversion {
constexpr double PixelsPerInch = 96;
constexpr int MaxSide = 32768;
constexpr int MaxPixels = 64000000;
constexpr int MaxFrames = 1000;
constexpr int SourceDescriptor = 198;
constexpr int StageDescriptor = 199;
constexpr int StageInitialSize = 1;
constexpr int SupervisorDescriptor = 200;
constexpr qint64 MaxFileBytes = 1024LL * 1024 * 1024;

void cleanAbandoned();
QStringList formats();
bool accessibleOutput(const QString &path, const QString &identity);
double pixelsPerUnit(const QString &unit, int originalAxis);
QSize plannedSize(QSize original, const QJsonObject &options, bool vector);
int sideLimit(const QString &target);
bool validSize(QSize size, const QString &target = { });
QJsonObject preflight(const QJsonObject &request, const std::atomic_bool &cancel);
int pendingSources(const QJsonObject &plan);
QJsonObject execute(const QJsonObject &plan, const std::atomic_bool &cancel,
                    const std::function<void(int, int, const QString &)> &progress = { });
QJsonObject worker(const QJsonObject &request);
int runCommand(int argc, char *argv[]);
} // namespace ImageConversion
#endif
