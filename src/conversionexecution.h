#ifndef CONVERSIONEXECUTION_H
#define CONVERSIONEXECUTION_H

#include <QJsonObject>
#include <atomic>
#include <functional>

namespace ImageConversion {
void cleanAbandoned(const std::function<bool()> &isCanceled = { });
bool accessibleOutput(const QString &path, const QString &identity);
QJsonObject execute(const QJsonObject &plan, const std::atomic_bool &cancel,
                    const std::function<void(int, int, const QString &)> &progress = { });
} // namespace ImageConversion

#endif
