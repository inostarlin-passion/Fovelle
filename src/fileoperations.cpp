#include "fileoperations.h"

#include <QFile>
#include <QFileInfo>
#include <sys/stat.h>

std::optional<FileOperations::DeleteTarget> FileOperations::captureDeleteTarget(const QString &path)
{
    if (path.isEmpty())
        return std::nullopt;
    struct stat status;
    if (::lstat(QFile::encodeName(path).constData(), &status) != 0
        || (!S_ISREG(status.st_mode) && !S_ISLNK(status.st_mode)))
        return std::nullopt;
    const QByteArray identity = QByteArray::number(qulonglong(status.st_dev)) + ':'
            + QByteArray::number(qulonglong(status.st_ino)) + ':'
            + QByteArray::number(qlonglong(status.st_size)) + ':'
            + QByteArray::number(qlonglong(status.st_mtimespec.tv_sec)) + ':'
            + QByteArray::number(qlonglong(status.st_mtimespec.tv_nsec)) + ':'
            + QByteArray::number(qlonglong(status.st_ctimespec.tv_sec)) + ':'
            + QByteArray::number(qlonglong(status.st_ctimespec.tv_nsec));
    return DeleteTarget{ QFileInfo(path).absoluteFilePath(), identity };
}

bool FileOperations::matches(const DeleteTarget &target)
{
    const auto current = captureDeleteTarget(target.path);
    return current && current->identity == target.identity;
}

FileOperations::DeleteResult FileOperations::remove(const DeleteTarget &target, bool permanent)
{
    if (!matches(target))
        return { };

    QFile file(target.path);
    const bool success = permanent ? file.remove() : file.moveToTrash();
    if (!success || QFile::exists(target.path))
        return { };
    return { true, permanent ? QString() : file.fileName() };
}

bool FileOperations::restore(const QString &trashPath, const QString &previousPath)
{
    return QFile::rename(trashPath, previousPath);
}
