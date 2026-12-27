#include "conversionexecution.h"
#include "conversioninternals_p.h"
#include "conversionlimits.h"
#include "conversionplanning.h"
#include "conversionprotocol.h"
#include "conversionprocess.h"
#include "fileversion.h"
#include "imagedecoding.h"
#include <future>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <cerrno>
#include <fcntl.h>
#include <sys/attr.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ImageConversion {
using namespace Internal;

namespace {
constexpr int MaxNames = 100;

bool lacksExclusiveRename(int directory)
{
    struct attrlist attributes{ };
    attributes.bitmapcount = ATTR_BIT_MAP_COUNT;
    attributes.volattr = ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES;
    struct
    {
        uint32_t length;
        vol_capabilities_attr_t volume;
    } result{ };
    constexpr int interfaces = VOL_CAPABILITIES_INTERFACES;
    return directory >= 0 && fgetattrlist(directory, &attributes, &result, sizeof(result), 0) == 0
            && result.length == sizeof(result)
            && (result.volume.valid[interfaces] & VOL_CAP_INT_RENAME_EXCL)
            && !(result.volume.capabilities[interfaces] & VOL_CAP_INT_RENAME_EXCL);
}

QString inodeIdentity(const struct stat &info)
{
    return QString::number(info.st_dev) + ':' + QString::number(info.st_ino);
}

bool safeStageName(const QByteArray &name)
{
    constexpr int prefixSize = sizeof(".fovelle-conversion-") - 1;
    return name.startsWith(".fovelle-conversion-")
            && QUuid::fromString(QString::fromLatin1(name.mid(prefixSize)))
                       .toString(QUuid::WithoutBraces)
            == QString::fromLatin1(name.mid(prefixSize));
}

QString cleanupLocation()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
            .filePath("Fovelle/Conversion Cleanup");
}

bool cleanStage(int directory, int stage, const QByteArray &name, const QJsonArray &files)
{
    bool ok = true;
    for (int index = 0; index < files.size(); ++index) {
        const QByteArray item = QByteArray::number(index) + ".part";
        struct stat info{ };
        if (fstatat(stage, item.constData(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
            ok &= errno == ENOENT;
            continue;
        }
        if (!S_ISREG(info.st_mode) || inodeIdentity(info) != files.at(index).toString()) {
            ok = false;
            continue;
        }
        ok &= unlinkat(stage, item.constData(), 0) == 0;
    }
    const Descriptor current(
            openat(directory, name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (current.fd < 0)
        return ok && errno == ENOENT;
    return ok && directoryIdentity(stage) == directoryIdentity(current.fd)
            && unlinkat(directory, name.constData(), AT_REMOVEDIR) == 0;
}

struct Staging
{
    int directory;
    QByteArray name =
            ".fovelle-conversion-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    Descriptor stage;
    Descriptor journal;
    Descriptor leaseRoot;
    QByteArray leaseName = name + ".json";
    QJsonArray files;
    bool created = false;

    explicit Staging(int destination) : directory(destination) { }

    QString prepare(const QString &path, const QString &identity, int count)
    {
        const QString location = cleanupLocation();
        if (!QDir().mkpath(location))
            return "destination-journal";
        leaseRoot.fd =
                open(QFile::encodeName(location), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (leaseRoot.fd < 0)
            return "destination-journal";
        journal.fd = openat(leaseRoot.fd, leaseName.constData(),
                            O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (journal.fd < 0 || flock(journal.fd, LOCK_EX | LOCK_NB) != 0)
            return "destination-journal";
        if (mkdirat(directory, name.constData(), 0700) != 0)
            return "destination-write";
        created = true;
        stage.fd = openat(directory, name.constData(),
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (stage.fd < 0)
            return "destination-write";
        for (int index = 0; index < count; ++index) {
            const QByteArray item = QByteArray::number(index) + ".part";
            const Descriptor file(openat(stage.fd, item.constData(),
                                         O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC | O_WRONLY,
                                         0600));
            struct stat info{ };
            if (file.fd < 0)
                return "destination-write";
            // exFAT assigns the durable inode when the file gains its first cluster.
            if (ftruncate(file.fd, StageInitialSize) != 0 || fstat(file.fd, &info) != 0) {
                unlinkat(stage.fd, item.constData(), 0);
                return "destination-write";
            }
            files.append(inodeIdentity(info));
        }
        const QJsonObject entry{ { "directory", path },
                                 { "directoryIdentity", identity },
                                 { "stage", QString::fromLatin1(name) },
                                 { "stageIdentity", directoryIdentity(stage.fd) },
                                 { "files", files } };
        const QByteArray payload = QJsonDocument(entry).toJson(QJsonDocument::Compact);
        if (write(journal.fd, payload.constData(), payload.size()) != payload.size()
            || fsync(journal.fd) != 0 || fsync(leaseRoot.fd) != 0) {
            return "destination-journal";
        }
        return { };
    }

    ~Staging()
    {
        const bool clean =
                !created || (stage.fd >= 0 && cleanStage(directory, stage.fd, name, files));
        if (journal.fd >= 0 && clean)
            unlinkat(leaseRoot.fd, leaseName.constData(), 0);
    }
};

void recoverStaging(const std::function<bool()> &isCanceled)
{
    const QDir registry(cleanupLocation());
    const Descriptor root(open(QFile::encodeName(registry.absolutePath()),
                               O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (root.fd < 0)
        return;
    const auto names = registry.entryList(QStringList{ ".fovelle-conversion-*.json" },
                                          QDir::Files | QDir::Hidden | QDir::NoSymLinks);
    for (const auto &entryName : names) {
        if (isCanceled && isCanceled())
            return;
        const QByteArray name = QFile::encodeName(entryName);
        const Descriptor journal(
                openat(root.fd, name.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (journal.fd < 0 || flock(journal.fd, LOCK_EX | LOCK_NB) != 0)
            continue;
        QFile contents;
        if (!contents.open(journal.fd, QIODevice::ReadOnly)
            || contents.size() > Protocol::MaxMessage)
            continue;
        const auto entry = QJsonDocument::fromJson(contents.read(Protocol::MaxMessage)).object();
        const auto stageName = entry.value("stage").toString().toLatin1();
        const auto files = entry.value("files").toArray();
        if (!safeStageName(stageName) || stageName + ".json" != name || files.size() > MaxFrames)
            continue;
        const Descriptor directory(open(QFile::encodeName(entry.value("directory").toString()),
                                        O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (directory.fd < 0
            || directoryIdentity(directory.fd) != entry.value("directoryIdentity").toString())
            continue;
        const Descriptor stage(openat(directory.fd, stageName.constData(),
                                      O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if ((stage.fd < 0 && errno == ENOENT)
            || (stage.fd >= 0
                && directoryIdentity(stage.fd) == entry.value("stageIdentity").toString()
                && cleanStage(directory.fd, stage.fd, stageName, files))) {
            unlinkat(root.fd, name.constData(), 0);
        }
    }
}

QString numberedName(const QString &name, int attempt)
{
    if (attempt == 0)
        return name;
    const int dot = name.lastIndexOf('.');
    return name.left(dot) + '-' + QString::number(attempt + 1) + name.mid(dot);
}

bool copyStagedPayload(int source, int output, off_t size)
{
    char bytes[128 * 1024];
    off_t offset = 0;
    while (offset < size) {
        const auto count = pread(source, bytes, qMin<off_t>(size - offset, sizeof(bytes)), offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        ssize_t copied = 0;
        while (copied < count) {
            const auto written = write(output, bytes + copied, count - copied);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                return false;
            copied += written;
        }
        offset += count;
    }
    return true;
}

bool ownsOutput(int directory, const QByteArray &name, const struct stat &file)
{
    struct stat visible{ };
    return fstatat(directory, name.constData(), &visible, AT_SYMLINK_NOFOLLOW) == 0
            && S_ISREG(visible.st_mode) && visible.st_nlink == 1 && visible.st_dev == file.st_dev
            && visible.st_ino == file.st_ino;
}

QJsonObject publishedOutput(int directory, const QString &directoryPath, const QString &identity,
                            const QString &name, const struct stat &file, bool synced)
{
    const bool directorySynced = fsync(directory) == 0;
    QJsonObject result{ { "status", synced && directorySynced ? "published" : "sync" },
                        { "name", name },
                        { "bytes", qint64(file.st_size) },
                        { "identity", inodeIdentity(file) } };
    if (directoryIdentity(directoryPath) == identity)
        result.insert("path", QDir(directoryPath).filePath(name));
    else
        result.insert("error", "destination-moved");
    return result;
}

QJsonObject publishCopy(int stageFile, off_t length, int output, int directory,
                        const QByteArray &destination, const QString &directoryPath,
                        const QString &identity, const QString &candidate)
{
    const bool initialized = ftruncate(output, StageInitialSize) == 0;
    const bool complete = initialized && copyStagedPayload(stageFile, output, length);
    const bool synced = complete && fsync(output) == 0;
    struct stat observed{ };
    if (fstat(output, &observed) == 0 && ownsOutput(directory, destination, observed)) {
        if (complete && observed.st_size == length)
            return publishedOutput(directory, directoryPath, identity, candidate, observed, synced);
        if (unlinkat(directory, destination.constData(), 0) == 0)
            return failure("destination-write");
    }
    return { { "status", "uncertain" }, { "error", "destination-copy-uncertain" } };
}

QJsonObject commit(int stage, int directory, const QString &directoryPath, const QString &identity,
                   int output, const QString &name, const QString &stagingIdentity,
                   const QString &conflict, const std::atomic_bool &cancel, bool copyOnly)
{
    const QByteArray staged = QByteArray::number(output) + ".part";
    const Descriptor file(
            openat(stage, staged.constData(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
    struct stat info{ };
    if (file.fd < 0 || fstat(file.fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1
        || info.st_size <= StageInitialSize || inodeIdentity(info) != stagingIdentity
        || !ownsOutput(stage, staged, info)) {
        return failure("staged-file");
    }
    if (fsync(file.fd) != 0)
        return failure("staged-sync");
    for (int attempt = 0; attempt <= MaxNames; ++attempt) {
        const QString candidate = numberedName(name, attempt);
        if (!validName(candidate))
            return failure("output-name");
        if (directoryIdentity(directoryPath) != identity)
            return failure("destination-changed");
        if (cancel)
            return { { "status", "cancelled" } };
        const QByteArray destination = QFile::encodeName(candidate);
        if (!copyOnly) {
            if (renameatx_np(stage, staged.constData(), directory, destination.constData(),
                             RENAME_EXCL)
                == 0) {
                return publishedOutput(directory, directoryPath, identity, candidate, info, true);
            }
            const int renameError = errno;
            if (renameError == ENOTSUP || renameError == EOPNOTSUPP || renameError == EXDEV) {
                copyOnly = true;
            } else if (renameError != EEXIST) {
                if (renameError == EACCES || renameError == EPERM || renameError == EROFS
                    || renameError == ENOSPC || renameError == EDQUOT)
                    return failure("destination-write");
                if (ownsOutput(directory, destination, info))
                    return publishedOutput(directory, directoryPath, identity, candidate, info,
                                           false);
                return { { "status", "uncertain" }, { "error", "exclusive-rename" } };
            }
        }
        if (copyOnly) {
            if (cancel)
                return { { "status", "cancelled" } };
            const Descriptor created(openat(directory, destination.constData(),
                                            O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                                            0600));
            if (created.fd >= 0) {
                return publishCopy(file.fd, info.st_size, created.fd, directory, destination,
                                   directoryPath, identity, candidate);
            }
            if (errno != EEXIST)
                return failure("destination-write");
        }
        if (conflict == "skip")
            return { { "status", "skipped" } };
        if (conflict == "ask")
            return failure("name-conflict");
    }
    return failure("name-conflict");
}
} // namespace

void cleanAbandoned(const std::function<bool()> &isCanceled)
{
    recoverStaging(isCanceled);
}

bool accessibleOutput(const QString &path, const QString &identity)
{
    struct stat info{ };
    return !path.isEmpty() && !identity.isEmpty() && lstat(QFile::encodeName(path), &info) == 0
            && S_ISREG(info.st_mode) && inodeIdentity(info) == identity;
}

QJsonObject execute(const QJsonObject &plan, const std::atomic_bool &cancel,
                    const std::function<void(int, int, const QString &)> &progress)
{
    if (plan.contains("error"))
        return plan;
    const auto options = plan.value("options").toObject();
    const auto items = plan.value("items").toArray();
    const auto expected = options.value("expected").toArray();
    for (int i = 0; i < items.size(); ++i) {
        const auto item = items.at(i).toObject();
        if (item.contains("error") && !options.value("exclude").toBool())
            return failure("excluded-items-not-authorized");
        if (!item.value("impacts").toArray().isEmpty() && !options.value("approved").toBool())
            return failure("confirmation-required");
        if (!expected.isEmpty()
            && (i >= expected.size() || expected.at(i) != item.value("version")))
            return failure("source-changed");
    }
    const QString directory = plan.value("directory").toString();
    const QString identity = plan.value("directoryIdentity").toString();
    const Descriptor destination(
            open(QFile::encodeName(directory), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (destination.fd < 0)
        return failure("destination-unavailable");
    if (identity.isEmpty() || directoryIdentity(destination.fd) != identity)
        return failure("destination-changed");
    const bool copyOnly = lacksExclusiveRename(destination.fd);

    QJsonArray results;
    const int total = pendingSources(plan);
    int completed = 0;
    QString pausedDirectoryError;
    const auto handled = options.value("published").toObject();
    using Staged = std::pair<std::shared_ptr<Staging>, QJsonObject>;
    const auto encode = [&](const QJsonObject &item) -> Staged {
        const auto source = item.value("source").toString();
        const auto names = item.value("outputs").toArray();
        QJsonObject work;
        auto stage = std::make_shared<Staging>(destination.fd);
        auto &staging = *stage;
        if (cancel)
            work = failure("cancelled");
        else if (directoryIdentity(directory) != identity)
            work = failure("destination-changed");
        else if (QString::fromLatin1(QvFile::version(source)) != item.value("version").toString())
            work = failure("source-changed");
        else if (const auto error = staging.prepare(directory, identity, names.size());
                 !error.isEmpty())
            work = failure(error);
        else {
            auto effectiveOptions = options;
            effectiveOptions.insert("lossless", item.value("lossless").toBool());
            work = callWorker({ { "source", source },
                                { "version", item.value("version") },
                                { "options", effectiveOptions },
                                { "plan", item },
                                { "stageFiles", staging.files } },
                              cancel, staging.stage.fd, staging.journal.fd);
        }
        return { std::move(stage), work };
    };
    const auto lightweight = [&](const QJsonObject &item) {
        if (item.contains("error") || item.value("type") != "still"
            || item.value("outputs").toArray().size() != 1)
            return false;
        // Larger WebP jobs already use codec-level parallelism.
        const qint64 maxPixels = options.value("target") == "webp" ? 1024 * 1024 - 1 : 2000000;
        for (const auto *field : { "sizes", "dimensions" }) {
            const auto entries = item.value(field).toArray();
            if (entries.size() != 1)
                return false;
            const auto shape = entries.first().toArray();
            if (shape.size() != 2 || shape.at(0).toInt() <= 0 || shape.at(1).toInt() <= 0
                || qint64(shape.at(0).toInt()) * shape.at(1).toInt() > maxPixels)
                return false;
        }
        return QFileInfo(item.value("source").toString()).size() <= 8 * 1024 * 1024;
    };
    std::future<Staged> pending;
    for (int position = 0; position < items.size(); ++position) {
        const auto item = items.at(position).toObject();
        const auto names = item.value("outputs").toArray();
        if (item.contains("error"))
            continue;
        const QString source = item.value("source").toString();
        const auto past = handled.value(QString::number(position)).toArray();
        if (past.size() >= names.size())
            continue;
        if (progress)
            progress(completed, total, source);
        const bool prefetched = pending.valid();
        if (!prefetched && !cancel && pausedDirectoryError.isEmpty() && position + 1 < items.size()
            && lightweight(item)
            && handled.value(QString::number(position + 1)).toArray().isEmpty()) {
            const auto next = items.at(position + 1).toObject();
            if (lightweight(next)) {
                if (auto lease = QvImage::reserveResources(128ULL * 1024 * 1024, false))
                    pending = std::async(std::launch::async | std::launch::deferred,
                                         [&, next, lease] { return encode(next); });
            }
        }
        auto staged = prefetched ? pending.get()
                : pausedDirectoryError.isEmpty()
                ? encode(item)
                : Staged{ std::make_shared<Staging>(destination.fd),
                          failure(pausedDirectoryError) };
        auto &staging = *staged.first;
        auto &work = staged.second;
        if (!pausedDirectoryError.isEmpty())
            work = failure(pausedDirectoryError);
        else if (!work.contains("error")
                 && QvFile::version(source) != item.value("version").toString().toLatin1())
            work = failure("source-changed");
        bool sourceFailed = work.contains("error");
        if (!sourceFailed && past.size() < names.size()
            && work.value("written").toInt() != names.size()) {
            work = failure("incomplete-output");
            sourceFailed = true;
        }
        for (int output = 0; output < names.size(); ++output) {
            if (past.contains(output))
                continue;
            QJsonObject result;
            if (cancel || work.value("error") == "cancelled")
                result.insert("status", "cancelled");
            else if (sourceFailed)
                result = work;
            else if (!pausedDirectoryError.isEmpty())
                result = failure(pausedDirectoryError);
            else
                result = commit(staging.stage.fd, destination.fd, directory, identity, output,
                                names.at(output).toString(), staging.files.at(output).toString(),
                                options.value("conflict").toString(), cancel, copyOnly);
            if (result.value("error").toString().startsWith("destination-"))
                pausedDirectoryError = result.value("error").toString();
            if (!result.contains("status"))
                result.insert("status", "failed");
            result.insert("item", position);
            result.insert("output", output);
            if (!result.contains("name"))
                result.insert("name", names.at(output));
            results.append(result);
        }
        ++completed;
    }
    if (progress && total)
        progress(completed, total, { });
    return { { "results", results } };
}

} // namespace ImageConversion
