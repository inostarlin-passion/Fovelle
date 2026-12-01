#ifndef FILEOPERATIONS_H
#define FILEOPERATIONS_H

#include <QString>
#include <optional>

namespace FileOperations {
struct DeleteTarget
{
    QString path;
    QByteArray identity;
};

struct DeleteResult
{
    bool success = false;
    QString trashPath;
};

std::optional<DeleteTarget> captureDeleteTarget(const QString &path);
bool matches(const DeleteTarget &target);
DeleteResult remove(const DeleteTarget &target, bool permanent);
bool restore(const QString &trashPath, const QString &previousPath);
} // namespace FileOperations

#endif
