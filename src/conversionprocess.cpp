#include "conversionprocess.h"
#include "conversioninternals_p.h"
#include "conversionprotocol.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <cerrno>
#include <csignal>
#include <crt_externs.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace ImageConversion {
using namespace Internal;

namespace {
QJsonObject codecOptions(const QJsonObject &options)
{
    // Batch naming, conflict review and publication history belong to the parent.
    QJsonObject result;
    for (const char *key :
         { "background", "compression", "depth", "exif", "gps", "icc", "lossless", "method",
           "quality", "sequence", "sizeMode", "target", "uncompressed", "unit" }) {
        const auto value = options.constFind(QLatin1String(key));
        if (value != options.constEnd())
            result.insert(value.key(), value.value());
    }
    return result;
}
} // namespace

QJsonObject callWorker(QJsonObject request, const std::atomic_bool &cancel, int stage, int lease,
                       qint64 timeLimit, const QString &workerExecutable)
{
    if (cancel)
        return failure("cancelled");
    const QByteArray path = QFile::encodeName(request.value("source").toString());
    const Descriptor source(open(path.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    struct stat sourceInfo{ };
    if (source.fd < 0 || fstat(source.fd, &sourceInfo) != 0 || !S_ISREG(sourceInfo.st_mode))
        return failure("source-unreadable");
    request.insert("options", codecOptions(request.value("options").toObject()));
    const auto payload = Protocol::encode(std::move(request));
    if (payload.isEmpty())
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
    QByteArray executable =
            QFile::encodeName(workerExecutable.isEmpty() ? QCoreApplication::applicationFilePath()
                                                         : workerExecutable);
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
        if (cancel || elapsed.elapsed() >= timeLimit || response.size() > Protocol::MaxMessage) {
            kill(-pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
            return failure(cancel ? "cancelled" : "worker-limit");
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
    while (response.size() <= Protocol::MaxMessage) {
        const auto count = read(channel.fd, buffer, sizeof(buffer));
        if (count <= 0)
            break;
        response.append(buffer, count);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || response.size() > Protocol::MaxMessage)
        return failure("worker-failed");
    const auto result = Protocol::decode(response);
    return !result.isEmpty() ? result : failure("worker-response");
}

bool monitorSupervisor()
{
    if (getpgrp() != getpid() || fcntl(SupervisorDescriptor, F_GETFD) < 0)
        return false;
    std::thread([] {
        char byte;
        while (read(SupervisorDescriptor, &byte, 1) < 0 && errno == EINTR) { }
        kill(-getpid(), SIGKILL);
    }).detach();
    return true;
}
} // namespace ImageConversion
