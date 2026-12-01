#include "conversioninternals_p.h"
#include <QFile>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ImageConversion {
namespace Internal {
Descriptor::~Descriptor()
{
    if (fd >= 0)
        close(fd);
}

QJsonObject failure(const QString &error)
{
    return { { "error", error } };
}

QString directoryIdentity(int fd)
{
    struct stat info{ };
    if (fd < 0 || fstat(fd, &info) != 0 || !S_ISDIR(info.st_mode))
        return { };
    return QString::number(info.st_dev) + ':' + QString::number(info.st_ino);
}

QString directoryIdentity(const QString &path)
{
    const Descriptor directory(open(QFile::encodeName(path), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    return directoryIdentity(directory.fd);
}

bool validName(const QString &name)
{
    return !name.isEmpty() && !name.startsWith('.') && name != ".." && !name.contains('/')
            && !name.contains(':') && !name.contains(QChar(0)) && !name.contains(QChar('\n'))
            && !name.contains(QChar('\r')) && name.toUtf8().size() <= 255;
}

} // namespace Internal
} // namespace ImageConversion
