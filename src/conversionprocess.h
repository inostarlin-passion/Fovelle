#ifndef CONVERSIONPROCESS_H
#define CONVERSIONPROCESS_H

#include <QJsonObject>
#include <atomic>

namespace ImageConversion {
QJsonObject codecOptions(const QJsonObject &options);
QJsonObject callWorker(QJsonObject request, const std::atomic_bool &cancel, int stage = -1,
                       int lease = -1, qint64 timeLimit = 120000,
                       const QString &workerExecutable = { });
bool monitorSupervisor();
} // namespace ImageConversion

#endif
