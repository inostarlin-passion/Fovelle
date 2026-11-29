#include "imageconversion.h"
#include "fileversion.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <QtMath>
#include <limits>
#include <sys/sysctl.h>
#include <webp/encode.h>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <crt_externs.h>
#include <libproc.h>
#include <poll.h>
#include <spawn.h>
#include <sys/attr.h>
#include <sys/resource.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ImageConversion {
namespace {
constexpr int Protocol = 1;
constexpr int MaxMessage = 8 * 1024 * 1024;
constexpr int MaxSources = 500;
constexpr int MaxOutputs = 4000;
constexpr int MaxNames = 100;
constexpr int LeaseDescriptor = SupervisorDescriptor + 1;

struct Descriptor
{
    explicit Descriptor(int value = -1) : fd(value) { }
    ~Descriptor()
    {
        if (fd >= 0)
            close(fd);
    }
    Descriptor(const Descriptor &) = delete;
    Descriptor &operator=(const Descriptor &) = delete;
    int fd;
};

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

QJsonObject callWorker(QJsonObject request, const std::atomic_bool &cancel, int stage = -1,
                       int lease = -1, qint64 timeLimit = 120000)
{
    if (cancel)
        return failure("cancelled");
    const QByteArray path = QFile::encodeName(request.value("source").toString());
    const Descriptor source(open(path.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    struct stat sourceInfo{ };
    if (source.fd < 0 || fstat(source.fd, &sourceInfo) != 0 || !S_ISREG(sourceInfo.st_mode))
        return failure("source-unreadable");
    request.insert("protocol", Protocol);
    const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
    if (payload.size() > MaxMessage)
        return failure("message-limit");

    int pipes[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pipes) != 0)
        return failure("worker-channel");
    const Descriptor channel(pipes[0]);
    Descriptor childChannel(pipes[1]);
    int life[2];
    if (pipe(life) != 0)
        return failure("worker-channel");
    Descriptor watched(life[0]);
    const Descriptor supervisor(life[1]);
    for (const int fd : { channel.fd, childChannel.fd, watched.fd, supervisor.fd }) {
        if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)
            return failure("worker-channel");
    }
    int noSignal = 1;
    if (setsockopt(channel.fd, SOL_SOCKET, SO_NOSIGPIPE, &noSignal, sizeof(noSignal)) != 0
        || fcntl(channel.fd, F_SETFL, O_NONBLOCK) != 0)
        return failure("worker-channel");

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init(&actions) != 0)
        return failure("worker-start");
    const auto clearActions = qScopeGuard([&] { posix_spawn_file_actions_destroy(&actions); });
    if (posix_spawnattr_init(&attributes) != 0)
        return failure("worker-start");
    const auto clearAttributes = qScopeGuard([&] { posix_spawnattr_destroy(&attributes); });
    const Descriptor diagnostic(open("/dev/null", O_WRONLY | O_CLOEXEC));
    const int minimum = LeaseDescriptor + 1;
    const Descriptor sourceTransfer(fcntl(source.fd, F_DUPFD_CLOEXEC, minimum));
    const Descriptor stageTransfer(stage < 0 ? -1 : fcntl(stage, F_DUPFD_CLOEXEC, minimum));
    const Descriptor leaseTransfer(lease < 0 ? -1 : fcntl(lease, F_DUPFD_CLOEXEC, minimum));
    const Descriptor watchTransfer(fcntl(watched.fd, F_DUPFD_CLOEXEC, minimum));
    if (diagnostic.fd < 0 || sourceTransfer.fd < 0 || watchTransfer.fd < 0
        || (stage >= 0 && stageTransfer.fd < 0) || (lease >= 0 && leaseTransfer.fd < 0)
        || posix_spawn_file_actions_adddup2(&actions, diagnostic.fd, STDERR_FILENO) != 0
        || posix_spawn_file_actions_adddup2(&actions, childChannel.fd, STDIN_FILENO) != 0
        || posix_spawn_file_actions_adddup2(&actions, childChannel.fd, STDOUT_FILENO) != 0
        || posix_spawn_file_actions_adddup2(&actions, sourceTransfer.fd, SourceDescriptor) != 0
        || (stage >= 0
            && posix_spawn_file_actions_adddup2(&actions, stageTransfer.fd, StageDescriptor) != 0)
        || (lease >= 0
            && posix_spawn_file_actions_adddup2(&actions, leaseTransfer.fd, LeaseDescriptor) != 0)
        || posix_spawn_file_actions_adddup2(&actions, watchTransfer.fd, SupervisorDescriptor) != 0
        || posix_spawnattr_setpgroup(&attributes, 0) != 0
        || posix_spawnattr_setflags(&attributes,
                                    POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT)
                != 0) {
        return failure("worker-start");
    }
    QByteArray executable = QFile::encodeName(QCoreApplication::applicationFilePath());
    char mode[] = "--conversion-worker";
    char *arguments[] = { executable.data(), mode, nullptr };
    pid_t pid = 0;
    if (posix_spawn(&pid, executable.constData(), &actions, &attributes, arguments,
                    *_NSGetEnviron())
        != 0)
        return failure("worker-start");
    close(childChannel.fd);
    childChannel.fd = -1;
    close(watched.fd);
    watched.fd = -1;

    QElapsedTimer elapsed;
    elapsed.start();
    qsizetype written = 0;
    QByteArray response;
    int status = 0;
    for (;;) {
        if (cancel || elapsed.elapsed() >= timeLimit || response.size() > MaxMessage) {
            kill(-pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
            return failure(cancel ? "cancelled" : "worker-limit");
        }
        rusage_info_v4 usage{ };
        if (proc_pid_rusage(pid, RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t *>(&usage)) == 0
            && usage.ri_phys_footprint > quint64(conversionMemoryBudget())) {
            kill(-pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
            return failure("memory-budget");
        }
        pollfd state{ channel.fd, short(POLLIN | (written < payload.size() ? POLLOUT : 0)), 0 };
        if (poll(&state, 1, 30) > 0) {
            if (state.revents & POLLOUT) {
                const auto size =
                        write(channel.fd, payload.constData() + written, payload.size() - written);
                if (size > 0) {
                    written += size;
                    if (written == payload.size())
                        shutdown(channel.fd, SHUT_WR);
                }
            }
            if (state.revents & (POLLIN | POLLHUP)) {
                char buffer[16384];
                const auto size = read(channel.fd, buffer, sizeof(buffer));
                if (size > 0)
                    response.append(buffer, size);
            }
        }
        const pid_t child = waitpid(pid, &status, WNOHANG);
        if (child == pid)
            break;
        if (child < 0 && errno != EINTR)
            return failure("worker-failed");
    }
    char buffer[16384];
    while (response.size() <= MaxMessage) {
        const auto count = read(channel.fd, buffer, sizeof(buffer));
        if (count <= 0)
            break;
        response.append(buffer, count);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || response.size() > MaxMessage)
        return failure("worker-failed");
    const auto result = QJsonDocument::fromJson(response).object();
    return result.value("protocol").toInt() == Protocol ? result : failure("worker-response");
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

void recoverStaging()
{
    const QDir registry(cleanupLocation());
    const Descriptor root(open(QFile::encodeName(registry.absolutePath()),
                               O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (root.fd < 0)
        return;
    const auto names = registry.entryList(QStringList{ ".fovelle-conversion-*.json" },
                                          QDir::Files | QDir::Hidden | QDir::NoSymLinks);
    for (const auto &entryName : names) {
        const QByteArray name = QFile::encodeName(entryName);
        const Descriptor journal(
                openat(root.fd, name.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (journal.fd < 0 || flock(journal.fd, LOCK_EX | LOCK_NB) != 0)
            continue;
        QFile contents;
        if (!contents.open(journal.fd, QIODevice::ReadOnly) || contents.size() > MaxMessage)
            continue;
        const auto entry = QJsonDocument::fromJson(contents.read(MaxMessage)).object();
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

QString outputBase(const QJsonObject &request, const QString &path, int sourceCount)
{
    QString base = QFileInfo(path).completeBaseName();
    QString name = request.value("name").toString().trimmed();
    if (sourceCount == 1 && !name.isEmpty()) {
        const QStringList suffixes = formats() + QStringList{ "jpeg", "tif" };
        if (suffixes.contains(QFileInfo(name).suffix().toLower()))
            name.chop(QFileInfo(name).suffix().size() + 1);
        return name;
    }
    return base + request.value("suffix").toString("-converted");
}

bool validName(const QString &name)
{
    return !name.isEmpty() && !name.startsWith('.') && name != ".." && !name.contains('/')
            && !name.contains(':') && !name.contains(QChar(0)) && !name.contains(QChar('\n'))
            && !name.contains(QChar('\r')) && name.toUtf8().size() <= 255;
}

QString outputDirectory(const QJsonObject &request, const QJsonArray &sources)
{
    const QString chosen = request.value("directory").toString();
    if (!chosen.isEmpty())
        return QFileInfo(chosen).absoluteFilePath();
    if (!request.value("batch").toBool())
        return { };

    const QString folder = QFileInfo(sources.first().toString()).absolutePath();
    for (const auto &source : sources) {
        if (QFileInfo(source.toString()).absolutePath() != folder)
            return { };
    }
    return folder;
}

QString sizeMode(const QJsonObject &options)
{
    const auto mode = options.value("sizeMode");
    if (!mode.isUndefined())
        return mode.toString();
    // Older conversion requests could supply dimensions or a percentage without a mode.
    if (options.value("width").toDouble() != 0 || options.value("height").toDouble() != 0)
        return QStringLiteral("custom");
    return QStringLiteral("percent");
}

QJsonObject prepare(const QString &path, const QJsonObject &request, const std::atomic_bool &cancel)
{
    const QString version = QString::fromLatin1(QvFile::version(path));
    if (version.isEmpty())
        return failure("source-unreadable");
    auto item = callWorker({ { "source", path }, { "version", version }, { "options", request } },
                           cancel);
    if (item.contains("error"))
        return item;
    const QString target = request.value("target").toString();
    const QString type = item.value("type").toString();
    const auto sizes = item.value("sizes").toArray();
    const int count = item.value("count").toInt();
    QString sequence = request.value("sequence").toString();
    const bool animation = type == "animation";
    const bool pages = type == "pages";
    const bool canPreserve =
            (animation && (target == "gif" || target == "webp") && !item.contains("timelineError"))
            || (pages && target == "tiff");
    if (count < 1 || count > MaxFrames || sizes.size() != count)
        return failure("source-count");
    if (!animation && !pages)
        sequence = "first";
    else if (animation && (target != "gif" && target != "webp"))
        sequence = "first";
    else if (sequence.isEmpty() && canPreserve)
        sequence = "preserve";
    else if (animation && (sequence.isEmpty() || sequence == "selected" || sequence == "split"))
        sequence = "first";
    else if (sequence.isEmpty() && request.value("standardDefaults").toBool())
        sequence = "first";
    if (sequence == "preserve" && !canPreserve)
        return failure("sequence-unavailable");
    if (sequence != "preserve" && sequence != "split" && sequence != "first"
        && sequence != "selected") {
        item.insert("error", "choose-sequence");
        return item;
    }
    const bool split = sequence == "split";
    const bool preserve = sequence == "preserve";
    const int first = sequence == "selected" ? request.value("index").toInt(-1) : 0;
    if (first < 0 || first >= count)
        return failure("frame-index");
    QJsonArray dimensions;
    qint64 estimatedBytes = 0;
    bool stretches = false;
    const bool explicitStretch = sizeMode(request) == "custom"
            && !request.value("lock").toBool(true) && request.value("width").toDouble() > 0
            && request.value("height").toDouble() > 0;
    const bool lossless = request.value("lossless").toBool()
            || (request.value("standardDefaults").toBool() && target == "webp" && animation
                && preserve);
    for (int i = first; i < ((split || preserve) ? count : first + 1); ++i) {
        const auto sourceSize = sizes.at(i).toArray();
        const QSize original(sourceSize.at(0).toInt(), sourceSize.at(1).toInt());
        const QSize size = plannedSize(original, request, type == "vector");
        if (!validSize(size, target)) {
            item.insert("first", first);
            item.insert("sequence", sequence);
            item.insert("error", size.isEmpty() ? "dimension-invalid" : "dimension-limit");
            return item;
        }
        if (explicitStretch
            && qint64(original.width()) * size.height()
                    != qint64(original.height()) * size.width()) {
            stretches = true;
        }
        dimensions.append(QJsonArray{ size.width(), size.height() });
        if (target == "bmp")
            estimatedBytes += 54 + ((qint64(size.width()) * 3 + 3) & ~3LL) * size.height();
    }

    QJsonArray impacts = item.value("impacts").toArray();
    if (!preserve && (animation || pages))
        impacts.append(animation ? "animation-timeline" : "page-structure");
    if (stretches)
        impacts.append("stretch");
    item.insert("version", version);
    item.insert("dimensions", dimensions);
    item.insert("sequence", sequence);
    if (estimatedBytes > 0)
        item.insert("estimatedBytes", double(estimatedBytes));
    item.insert("lossless", lossless);
    item.insert("first", first);
    item.insert("impacts", impacts);
    return item;
}

QJsonArray outputNames(const QJsonObject &options, const QJsonObject &item)
{
    const auto base = outputBase(options, item.value("source").toString(),
                                 options.value("sources").toArray().size());
    const auto target = options.value("target").toString();
    const bool split = item.value("sequence") == "split";
    const int count = split ? item.value("dimensions").toArray().size() : 1;
    QJsonArray names;
    for (int i = 0; i < count; ++i) {
        QString name = base;
        if (split) {
            name += item.value("type") == "animation" ? "-frame-" : "-page-";
            name += QString("%1").arg(item.value("first").toInt() + i + 1, 4, 10, QChar('0'));
        }
        name += '.' + target;
        if (!validName(name))
            return { };
        names.append(name);
    }
    return names;
}

QJsonObject applyOutputNames(QJsonObject plan, const std::atomic_bool &cancel)
{
    const auto options = plan.value("options").toObject();
    const auto directory = QDir(plan.value("directory").toString());
    const bool hasDirectory = !plan.value("directoryIdentity").toString().isEmpty();
    QSet<QString> destinations;
    QJsonArray namedItems;
    int outputCount = 0;
    for (const auto &entry : plan.value("items").toArray()) {
        if (cancel)
            return failure("cancelled");
        auto item = entry.toObject();
        if (item.value("error") == "output-name")
            item.remove("error");
        if (item.contains("error")) {
            namedItems.append(item);
            continue;
        }
        const auto names = outputNames(options, item);
        if (names.isEmpty())
            item.insert("error", "output-name");
        int conflicts = 0;
        for (const auto &entry : names) {
            const auto name = entry.toString();
            const QFileInfo candidate(directory.filePath(name));
            const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
            if (destinations.contains(key)
                || (hasDirectory && (candidate.exists() || candidate.isSymLink())))
                ++conflicts;
            destinations.insert(key);
        }
        item.insert("outputs", names);
        item.insert("conflicts", conflicts);
        outputCount += names.size();
        namedItems.append(item);
    }
    plan.insert("items", namedItems);
    plan.insert("outputCount", outputCount);
    if (plan.value("error") == "batch-output-limit")
        plan.remove("error");
    if (!plan.contains("error") && outputCount > MaxOutputs)
        plan.insert("error", "batch-output-limit");
    return plan;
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

void cleanAbandoned()
{
    recoverStaging();
}

QStringList formats()
{
    return { "jpg", "png", "webp", "gif", "bmp", "tiff" };
}

bool accessibleOutput(const QString &path, const QString &identity)
{
    struct stat info{ };
    return !path.isEmpty() && !identity.isEmpty() && lstat(QFile::encodeName(path), &info) == 0
            && S_ISREG(info.st_mode) && inodeIdentity(info) == identity;
}

int encoderSideLimit(const QString &target)
{
    return target == "webp" ? WEBP_MAX_DIMENSION : 0;
}

qint64 conversionMemoryBudget()
{
    static const qint64 budget = []() -> qint64 {
        quint64 physicalMemory = 0;
        size_t length = sizeof(physicalMemory);
        if (sysctlbyname("hw.memsize", &physicalMemory, &length, nullptr, 0) == 0
            && length == sizeof(physicalMemory) && physicalMemory > 0)
            return physicalMemory / 8;
        return 512LL * 1024 * 1024;
    }();
    return budget;
}

bool validSize(QSize size, const QString &target)
{
    const int side = encoderSideLimit(target);
    return !size.isEmpty() && (!side || (size.width() <= side && size.height() <= side));
}

double pixelsPerUnit(const QString &unit, int originalAxis)
{
    if (unit == "px")
        return 1;
    if (unit == "percent")
        return originalAxis / 100.0;
    if (unit == "in")
        return PixelsPerInch;
    if (unit == "cm")
        return PixelsPerInch / 2.54;
    if (unit == "mm")
        return PixelsPerInch / 25.4;
    return 0;
}

QSize plannedSize(QSize original, const QJsonObject &options, bool vector)
{
    if (original.isEmpty())
        return { };

    const QString mode = sizeMode(options);
    double w = original.width();
    double h = original.height();
    if (mode == "percent") {
        const auto requestedPercent = options.value("percent");
        const int percent = requestedPercent.isUndefined() ? 100 : requestedPercent.toInt();
        if (percent <= 0)
            return { };
        w = w * percent / 100.0;
        h = h * percent / 100.0;
    } else if (mode == "custom") {
        const auto width = options.value("width");
        const auto height = options.value("height");
        if ((!width.isUndefined() && !width.isDouble())
            || (!height.isUndefined() && !height.isDouble()))
            return { };
        const QString unit = options.value("unit").toString("px");
        const double widthFactor = pixelsPerUnit(unit, original.width());
        const double heightFactor = pixelsPerUnit(unit, original.height());
        if (widthFactor <= 0 || heightFactor <= 0)
            return { };
        const double requestedWidth = width.toDouble() * widthFactor;
        const double requestedHeight = height.toDouble() * heightFactor;
        if (!std::isfinite(requestedWidth) || !std::isfinite(requestedHeight) || requestedWidth < 0
            || requestedHeight < 0
            || qMax(requestedWidth, requestedHeight) > std::numeric_limits<int>::max()
            || (unit == "px"
                && (requestedWidth != std::floor(requestedWidth)
                    || requestedHeight != std::floor(requestedHeight)))) {
            return { };
        }
        if (requestedWidth || requestedHeight) {
            const bool fit = options.value("lock").toBool(true);
            if (requestedHeight == 0
                || (requestedWidth > 0 && fit && requestedWidth * h <= requestedHeight * w)) {
                h = h * requestedWidth / w;
                w = requestedWidth;
            } else if (requestedWidth == 0 || fit) {
                w = w * requestedHeight / h;
                h = requestedHeight;
            } else {
                w = requestedWidth;
                h = requestedHeight;
            }
        }
    }
    const bool limitEnlarge =
            options.value("limitEnlarge").toBool(options.value("sizeMode") != "custom");
    if (!vector && limitEnlarge) {
        w = qMin(w, double(original.width()));
        h = qMin(h, double(original.height()));
    }
    w = std::round(w);
    h = std::round(h);
    if (!std::isfinite(w) || !std::isfinite(h) || qMax(w, h) > std::numeric_limits<int>::max())
        return { };
    return { qMax(1, int(w)), qMax(1, int(h)) };
}

QJsonObject measureSizes(QJsonObject plan, const std::atomic_bool &cancel, bool quick)
{
    constexpr qint64 maxOutputPixels = 48 * 1000 * 1000;
    const qint64 maxPreviewPixels = quick ? 4 * 1000 * 1000 : 96 * 1000 * 1000;
    const qint64 maxSourcePixels = quick ? 1500 * 1000 : maxPreviewPixels;
    const qint64 maxPreviewTime = quick ? 350 : 12000;
    const qint64 maxSourceTime = quick ? 250 : 10000;
    QElapsedTimer clock;
    clock.start();
    qint64 remainingPixels = maxPreviewPixels;
    auto items = plan.value("items").toArray();
    for (qsizetype index = 0; index < items.size(); ++index) {
        const qint64 remainingTime = maxPreviewTime - clock.elapsed();
        if (cancel || remainingTime <= 0 || remainingPixels <= 0)
            break;
        auto item = items.at(index).toObject();
        if (item.contains("estimatedBytes") || item.contains("error"))
            continue;
        const auto dimensions = item.value("dimensions").toArray();
        const auto sources = item.value("sizes").toArray();
        const int first = item.value("first").toInt();
        qint64 decodePixels = 0;
        qint64 outputPixels = 0;
        for (qsizetype frame = 0; frame < dimensions.size(); ++frame) {
            const auto output = dimensions.at(frame).toArray();
            const auto source = sources.at(first + frame).toArray();
            outputPixels += qint64(output.at(0).toInt()) * output.at(1).toInt();
            if (item.value("type") != "vector")
                decodePixels += qint64(source.at(0).toInt()) * source.at(1).toInt();
            if (outputPixels > maxOutputPixels || decodePixels > remainingPixels)
                break;
        }
        if (outputPixels <= 0 || outputPixels > maxOutputPixels
            || decodePixels > qMin(remainingPixels, maxSourcePixels) - outputPixels)
            continue;
        remainingPixels -= decodePixels + outputPixels;
        auto options = plan.value("options").toObject();
        options.insert("lossless", item.value("lossless"));
        const auto measurement = callWorker({ { "source", item.value("source") },
                                              { "version", item.value("version") },
                                              { "options", options },
                                              { "plan", item },
                                              { "measure", true } },
                                            cancel, -1, -1, qMin(remainingTime, maxSourceTime));
        if (measurement.value("bytes").toDouble() > 0) {
            item.insert("estimatedBytes", measurement.value("bytes"));
            items.replace(index, item);
        }
    }
    plan.insert("items", items);
    return plan;
}

QJsonObject preflight(const QJsonObject &request, const std::atomic_bool &cancel, bool measure)
{
    const auto sources = request.value("sources").toArray();
    if (sources.isEmpty() || sources.size() > MaxSources
        || !formats().contains(request.value("target").toString()))
        return failure("input-options");
    const QString directory = outputDirectory(request, sources);
    const Descriptor destination(
            open(QFile::encodeName(directory), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    const QString identity = directoryIdentity(destination.fd);
    QJsonObject result{ { "directory", directory },
                        { "directoryIdentity", identity },
                        { "options", request } };
    QJsonArray items;
    QSet<QString> seen;
    for (const auto source : sources) {
        if (cancel)
            return failure("cancelled");
        const QString path = source.toString();
        const auto version = QString::fromLatin1(QvFile::version(path));
        if (!version.isEmpty() && seen.contains(version))
            continue;
        if (!version.isEmpty())
            seen.insert(version);
        auto item = prepare(path, request, cancel);
        item.insert("source", path);
        items.append(item);
    }
    result.insert("items", items);
    if (identity.isEmpty())
        result.insert("error",
                      directory.isEmpty() ? "destination-required" : "destination-unavailable");
    result = applyOutputNames(result, cancel);
    return measure ? measureSizes(result, cancel) : result;
}

QJsonObject replanBatchNames(QJsonObject plan, const QString &suffix,
                             const std::atomic_bool &cancel)
{
    auto options = plan.value("options").toObject();
    options.insert("suffix", suffix);
    plan.insert("options", options);
    return applyOutputNames(plan, cancel);
}

int pendingSources(const QJsonObject &plan)
{
    const auto items = plan.value("items").toArray();
    const auto handled = plan.value("options").toObject().value("published").toObject();
    int count = 0;
    for (int position = 0; position < items.size(); ++position) {
        const auto item = items.at(position).toObject();
        if (!item.contains("error")
            && handled.value(QString::number(position)).toArray().size()
                    < item.value("outputs").toArray().size())
            ++count;
    }
    return count;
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
        QJsonObject work;
        Staging staging(destination.fd);
        if (cancel)
            work = failure("cancelled");
        else if (!pausedDirectoryError.isEmpty())
            work = failure(pausedDirectoryError);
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

int runCommand(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly))
        return 1;
    const QByteArray payload = input.read(MaxMessage + 1);
    const auto request = QJsonDocument::fromJson(payload).object();
    if (payload.size() > MaxMessage || request.isEmpty())
        return 1;
    QJsonObject result;
    if (QByteArray(argv[1]) == "--conversion-worker") {
        if (request.value("protocol").toInt() != Protocol || getpgrp() != getpid()
            || fcntl(SupervisorDescriptor, F_GETFD) < 0)
            return 1;
        std::thread([] {
            char byte;
            while (read(SupervisorDescriptor, &byte, 1) < 0 && errno == EINTR) { }
            kill(-getpid(), SIGKILL);
        }).detach();
        result = worker(request);
        result.insert("protocol", Protocol);
    } else {
        cleanAbandoned();
        const std::atomic_bool cancel{ false };
        const auto plan = preflight(request, cancel, request.value("probe").toBool());
        result = request.value("probe").toBool() ? plan : execute(plan, cancel);
    }
    const QByteArray output = QJsonDocument(result).toJson(QJsonDocument::Compact);
    return fwrite(output.constData(), 1, output.size(), stdout) == size_t(output.size()) ? 0 : 1;
}
} // namespace ImageConversion
