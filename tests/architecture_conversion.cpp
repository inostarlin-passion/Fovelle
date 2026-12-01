#include "conversioncommand.h"
#include "conversionexecution.h"
#include "conversionplanning.h"
#include "conversionprocess.h"
#include "conversionprotocol.h"

#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QtTest>

class ArchitectureConversion : public QObject
{
    Q_OBJECT

private slots:
    void planAndPublish_data()
    {
        QTest::addColumn<bool>("vector");
        QTest::newRow("png") << false;
        QTest::newRow("svg") << true;
    }

    void planAndPublish()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(13, 17, QImage::Format_RGB32);
        image.fill(Qt::red);
        QFETCH(bool, vector);
        const QString path = dir.filePath(vector ? "input.svg" : "input.png");
        if (vector) {
            QFile svg(path);
            QVERIFY(svg.open(QIODevice::WriteOnly));
            const QByteArray encoded =
                    R"(<svg xmlns="http://www.w3.org/2000/svg" width="13" height="17"><rect width="13" height="17" fill="red"/></svg>)";
            QCOMPARE(svg.write(encoded), encoded.size());
        } else {
            QVERIFY(image.save(path));
        }
        const QJsonObject request{ { "sources", QJsonArray{ path } },
                                   { "target", "bmp" },
                                   { "name", "output" },
                                   { "directory", dir.path() },
                                   { "approved", true } };
        const std::atomic_bool cancel{ false };
        const auto plan = ImageConversion::preflight(request, cancel);
        QVERIFY2(!plan.contains("error"), qPrintable(plan.value("error").toString()));
        QVERIFY(!QFileInfo::exists(dir.filePath("output.bmp")));
        const QJsonObject execution = ImageConversion::execute(plan, cancel);
        QCOMPARE(execution.value("results").toArray().size(), 1);
        const QImage result(dir.filePath("output.bmp"));
        QCOMPARE(result.size(), image.size());
        QCOMPARE(result.pixelColor(0, 0), image.pixelColor(0, 0));
    }

    void protocolAndProcessFailure()
    {
        using namespace ImageConversion;
        const QJsonObject message{ { "source", "/test.png" } };
        const auto encoded = Protocol::encode(message);
        QVERIFY(!encoded.isEmpty());
        QCOMPARE(Protocol::decode(encoded).value("source"), message.value("source"));
        QCOMPARE(Protocol::decode("{\"protocol\":2}").size(), 0);
        QCOMPARE(Protocol::decode("[]").size(), 0);
        QCOMPARE(Protocol::decode(QByteArray(Protocol::MaxMessage + 1, ' ')).size(), 0);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("input");
        QFile source(path);
        QVERIFY(source.open(QIODevice::WriteOnly));
        source.close();
        const std::atomic_bool cancel{ false };
        const auto failed = callWorker({ { "source", path } }, cancel, -1, -1, 1000,
                                       QStringLiteral("/usr/bin/false"));
        QCOMPARE(failed.value("error").toString(), QStringLiteral("worker-failed"));

        qputenv("FOVELLE_TEST_SLOW_CONVERSION_WORKER", "1");
        const auto timedOut = callWorker({ { "source", path } }, cancel, -1, -1, 100);
        qunsetenv("FOVELLE_TEST_SLOW_CONVERSION_WORKER");
        QCOMPARE(timedOut.value("error").toString(), QStringLiteral("worker-limit"));
    }
};

int main(int argc, char **argv)
{
    if (argc > 1 && QByteArray(argv[1]) == "--conversion-worker") {
        if (qEnvironmentVariableIsSet("FOVELLE_TEST_SLOW_CONVERSION_WORKER")) {
            QThread::msleep(2000);
            return 1;
        }
        return ImageConversion::runCommand(argc, argv);
    }
    QCoreApplication app(argc, argv);
    ArchitectureConversion tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "architecture_conversion.moc"
