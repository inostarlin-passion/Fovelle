#ifndef CONVERSIONINTERNALS_P_H
#define CONVERSIONINTERNALS_P_H

#include <QJsonObject>

namespace ImageConversion {
constexpr int StageInitialSize = 1;

namespace Internal {
struct Descriptor
{
    explicit Descriptor(int value = -1) : fd(value) { }
    ~Descriptor();
    Descriptor(const Descriptor &) = delete;
    Descriptor &operator=(const Descriptor &) = delete;
    int fd;
};

QJsonObject failure(const QString &error);
QString directoryIdentity(int fd);
QString directoryIdentity(const QString &path);
bool validName(const QString &name);
} // namespace Internal
} // namespace ImageConversion

#endif
