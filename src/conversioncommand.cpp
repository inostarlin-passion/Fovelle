#include "conversioncommand.h"
#include "conversionexecution.h"
#include "conversionplanning.h"
#include "conversionprocess.h"
#include "conversionprotocol.h"
#include "conversionworker.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <new>
#include <unistd.h>

namespace ImageConversion {
namespace {
QByteArray readRequest()
{
    QByteArray payload;
    char buffer[16384];
    // A pipe or socket can return a prefix while its sender is still writing.
    // Both callers close their write end after sending the request.
    while (payload.size() <= Protocol::MaxMessage) {
        const auto remaining = Protocol::MaxMessage + 1 - payload.size();
        const auto count = read(STDIN_FILENO, buffer, qMin(remaining, qsizetype(sizeof(buffer))));
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            return { };
        if (count == 0)
            break;
        payload.append(buffer, count);
    }
    return payload;
}
} // namespace

int runCommand(int argc, char *argv[])
{
    if (argc != 2)
        return 1;
    const bool workerMode = QByteArray(argv[1]) == "--conversion-worker";
    std::unique_ptr<QCoreApplication> app;
    if (workerMode) {
        // Offscreen keeps CoreText available to Qt SVG without registering a Cocoa app.
        qputenv("QT_QPA_PLATFORM", "offscreen");
        app = std::make_unique<QGuiApplication>(argc, argv);
    } else {
        app = std::make_unique<QCoreApplication>(argc, argv);
    }
    const QByteArray payload = readRequest();
    const auto request = workerMode ? Protocol::decode(payload) : Protocol::decodeCommand(payload);
    if (request.isEmpty())
        return 1;

    QByteArray output;
    if (workerMode) {
        if (!monitorSupervisor())
            return 1;
        // The worker is isolated from the viewer. Let the codec attempt the
        // allocation, and report allocation failures through the worker protocol.
        QImageReader::setAllocationLimit(0);
        try {
            output = Protocol::encode(worker(request));
        } catch (const std::bad_alloc &) {
            output = Protocol::encode(QJsonObject{ { "error", "allocation-failed" } });
        }
        if (output.isEmpty())
            return 1;
    } else {
        cleanAbandoned();
        const std::atomic_bool cancel{ false };
        const bool probe = request.value("probe").toBool();
        const auto plan = preflight(request, cancel, probe);
        output = QJsonDocument(probe ? plan : execute(plan, cancel)).toJson(QJsonDocument::Compact);
    }
    return fwrite(output.constData(), 1, output.size(), stdout) == size_t(output.size()) ? 0 : 1;
}
} // namespace ImageConversion
