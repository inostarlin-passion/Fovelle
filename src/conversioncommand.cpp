#include "conversioncommand.h"
#include "conversionexecution.h"
#include "conversionplanning.h"
#include "conversionprocess.h"
#include "conversionprotocol.h"
#include "conversionworker.h"

#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <cstdio>
#include <memory>
#include <new>

namespace ImageConversion {
int runCommand(int argc, char *argv[])
{
    if (argc != 2)
        return 1;
    const bool workerMode = QByteArray(argv[1]) == "--conversion-worker";
    std::unique_ptr<QCoreApplication> app;
    if (workerMode) {
        // Qt SVG needs the platform font database for static text.
        qputenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1");
        app = std::make_unique<QGuiApplication>(argc, argv);
    } else {
        app = std::make_unique<QCoreApplication>(argc, argv);
    }
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly))
        return 1;
    const QByteArray payload = input.read(Protocol::MaxMessage + 1);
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
