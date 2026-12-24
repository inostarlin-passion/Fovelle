#pragma once
// R1-R20 behavioral regressions. Included in the isolated Qt test executable.
#include "urldownload.h"
#include "asyncwork.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QBuffer>
#include <QNetworkReply>
#include <QCryptographicHash>
#include <QSemaphore>
#include <QSslKey>
#include <QSslServer>

class RemediationHttpServer : public QTcpServer
{
public:
    QByteArray body;
    QByteArray status = "200 OK";
    QByteArray headers;
    QHash<QByteArray, QByteArray> redirectTargets;
    int requests = 0;
    bool stalled = false;
    bool dripping = false;
    bool chunked = false;
    explicit RemediationHttpServer(QObject *parent = nullptr) : QTcpServer(parent)
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto *socket = nextPendingConnection();
                socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    auto request =
                            socket->property("requestData").toByteArray() + socket->readAll();
                    if (socket->property("answered").toBool())
                        return;
                    if (!request.contains("\r\n\r\n")) {
                        socket->setProperty("requestData", request);
                        return;
                    }
                    socket->setProperty("answered", true);
                    ++requests;
                    const auto target = request.split(' ').value(1);
                    if (redirectTargets.contains(target)) {
                        socket->write("HTTP/1.1 302 Found\r\nConnection: close\r\nLocation: "
                                      + redirectTargets.value(target)
                                      + "\r\nContent-Length: 0\r\n\r\n");
                        socket->disconnectFromHost();
                        return;
                    }
                    if (stalled)
                        return;
                    socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\n" + headers
                                  + (chunked ? QByteArray("Transfer-Encoding: chunked\r\n")
                                             : QByteArray())
                                  + "\r\n");
                    if (dripping) {
                        socket->write("x");
                        socket->flush();
                        auto *timer = new QTimer(socket);
                        timer->setTimerType(Qt::PreciseTimer);
                        connect(timer, &QTimer::timeout, socket, [socket] {
                            socket->write("x");
                            socket->flush();
                        });
                        timer->start(30);
                    } else {
                        socket->write(chunked ? QByteArray::number(body.size(), 16) + "\r\n" + body
                                                      + "\r\n0\r\n\r\n"
                                              : body);
                        socket->disconnectFromHost();
                    }
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        if (!listen(QHostAddress::LocalHost))
            qFatal("Cannot start loopback HTTP fixture");
    }
    QUrl url(const QString &suffix = "png") const
    {
        return QUrl(QString("http://127.0.0.1:%1/image.%2").arg(serverPort()).arg(suffix));
    }
};

// Observe the same frame's timer before its single-shot event is consumed.
// Polling isActive() can instead observe an overdue timer or a later frame.
class MovieTimerObservation : public QObject
{
public:
    QVMovie &movie;
    bool &pauseOnFrame;
    int deliveries = 0;
    int interval = -1;
    int remaining = -1;
    bool valid = true;

    MovieTimerObservation(QVMovie &movie, bool &pauseOnFrame)
        : movie(movie), pauseOnFrame(pauseOnFrame)
    {
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Timer) {
            auto *timer = qobject_cast<QTimer *>(object);
            interval = timer->interval();
            remaining = timer->remainingTime();
            valid = valid && timer->isActive() && remaining >= 0 && remaining <= interval
                    && interval <= movie.nextFrameDelay();
            ++deliveries;
            pauseOnFrame = true;
        }
        return false;
    }
};

// Observe actual delivery without assuming a lower bound on remainingTime.
// A decoder or GUI delay may legally leave the frame deadline overdue.
class MovieSpeedTimerObservation : public QObject
{
public:
    QVMovie &movie;
    int deliveries = 0;
    bool valid = true;
    explicit MovieSpeedTimerObservation(QVMovie &movie) : movie(movie) { }
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Timer) {
            auto *timer = qobject_cast<QTimer *>(object);
            valid = valid && timer && timer->isActive() && timer->interval() >= 0
                    && timer->interval() <= movie.nextFrameDelay() && timer->remainingTime() >= 0
                    && timer->remainingTime() <= timer->interval();
            ++deliveries;
        }
        return false;
    }
};

inline QByteArray remediationPng(const QSize &size = QSize(4, 4))
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray encoded;
    QBuffer buffer(&encoded);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG"))
        return { };
    return encoded;
}

inline QByteArray remediationGif(int count)
{
    const auto original =
            QByteArray::fromBase64("R0lGODlhAQABAIABAAAAAP///yH5BAEKAAEALAAAAAABAAEAAAICRAEAOw==");
    const auto firstFrame = original.indexOf(QByteArray::fromHex("21f9"));
    return original.left(firstFrame)
            + original.mid(firstFrame, original.size() - firstFrame - 1).repeated(count)
            + original.right(1);
}

class RemediationTests : public QObject
{
    Q_OBJECT
private slots:
    void testDownloadThreadAffinity()
    {
        RemediationHttpServer server;
        server.body = remediationPng();
        UrlDownload download;
        QSignalSpy done(&download, &UrlDownload::succeeded);
        connect(&download, &UrlDownload::progress, &download, [&] {
            QCOMPARE(QThread::currentThread(), download.thread());
            for (auto *reply : download.findChildren<QNetworkReply *>())
                QCOMPARE(reply->thread(), download.thread());
        });
        download.start(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
        const auto artifact = qvariant_cast<UrlDownload::Artifact>(done.at(0).at(0));
        QFile file(artifact.path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), server.body);
    }
    void testDownloadPreservesSources()
    {
        QImage tagged(4, 4, QImage::Format_ARGB32);
        tagged.fill(Qt::red);
        tagged.setColorSpace(QColorSpace::DisplayP3);
        tagged.setText("Author", "Fovelle regression");
        QByteArray taggedBytes;
        QBuffer taggedBuffer(&taggedBytes);
        taggedBuffer.open(QIODevice::WriteOnly);
        QVERIFY(tagged.save(&taggedBuffer, "png"));
        QList<QPair<QByteArray, QString>> sources{
            { taggedBytes, "png" },
            { QByteArray::fromBase64(tinyAnimatedPngBase64), "png" },
            { "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"20\" height=\"10\"><rect "
              "width=\"20\" height=\"10\" fill=\"red\"/></svg>",
              "svg" }
        };
        for (const QString &name : { QString("gain-map.jpg"), QString("bayer.dng") }) {
            QFile fixture(QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/portable-hdr/" + name);
            QVERIFY(fixture.open(QIODevice::ReadOnly));
            sources.append({ fixture.readAll(), name.section('.', -1) });
        }
        for (const auto &source : sources) {
            RemediationHttpServer server;
            server.body = source.first;
            UrlDownload download;
            QSignalSpy done(&download, &UrlDownload::succeeded);
            download.start(server.url(source.second));
            QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
            auto artifact = qvariant_cast<UrlDownload::Artifact>(done.at(0).at(0));
            QFile file(artifact.path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), source.first);
            QVImageLoader loader;
            QSignalSpy loaded(&loader, &QVImageLoader::imageReady);
            // This is a format-preservation check, not a cold-start benchmark.
            // ImageIO/Core Image can initialize codecs and kernels on first use.
            const int decodeTimeout = source.second == "svg" ? 5000 : 15000;
            QElapsedTimer decodeTimer;
            decodeTimer.start();
            qInfo() << "URL_SOURCE_DECODE" << source.second << "bytes=" << source.first.size()
                    << "budget_ms=" << decodeTimeout;
            loader.requestImage(artifact.path);
            QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, decodeTimeout);
            const auto result = qvariant_cast<QVImageLoader::Result>(loaded.at(0).at(1));
            qInfo() << "URL_SOURCE_DECODE_COMPLETE" << source.second
                    << "wait_ms=" << decodeTimer.elapsed()
                    << "decode_ms=" << result.decodeMilliseconds;
            QVERIFY(!result.errorData);
            if (source.second == "svg")
                QVERIFY(result.vectorImage.isValid());
            else if (source.first == QByteArray::fromBase64(tinyAnimatedPngBase64)) {
                QVMovie movie(artifact.path);
                QCOMPARE(movie.frameCount(), 2);
            } else if (source.second == "png") {
                const QImage image(artifact.path);
                QCOMPARE(image.colorSpace(), QColorSpace(QColorSpace::DisplayP3));
                QCOMPARE(image.text("Author"), QString("Fovelle regression"));
            } else {
                QVERIFY(result.hdrImage);
                QCOMPARE(result.sourceColor.isRaw, source.second == "dng");
            }
        }
    }
    void testWindowUrlAnimationAndArtifactLifetime()
    {
        RemediationHttpServer server;
        server.body = QByteArray::fromBase64(tinyAnimatedPngBase64);
        QString downloadedPath;
        {
            MainWindow window;
            window.setAttribute(Qt::WA_DeleteOnClose, false);
            window.resize(640, 480);
            window.show();
            window.openUrl(server.url());
            QTRY_VERIFY_WITH_TIMEOUT(window.getIsMovieLoaded(), 4000);
            auto *view = window.findChild<QVGraphicsView *>("graphicsView");
            QVERIFY(view);
            auto *core = view->findChild<QVImageCore *>();
            QVERIFY(core);
            QCOMPARE(core->getLoadedMovie().frameCount(), 2);
            downloadedPath = window.getCurrentFileDetails().fileInfo.absoluteFilePath();
            QVERIFY(QFile::exists(downloadedPath));
            QFile original(downloadedPath);
            QVERIFY(original.open(QIODevice::ReadOnly));
            QCOMPARE(original.readAll(), server.body);
            window.close();
        }
        QVERIFY(!QFile::exists(downloadedPath));
    }
    void testOpenUrlPrefersNewestValidRequest()
    {
        RemediationHttpServer slow;
        slow.stalled = true;
        RemediationHttpServer fast;
        RemediationHttpServer redirect;
        redirect.status = "302 Found";
        redirect.headers = "Location: " + fast.url().toEncoded() + "\r\n";
        QBuffer bytes(&fast.body);
        QVERIFY(bytes.open(QIODevice::WriteOnly));
        QImage image(19, 27, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(&bytes, "PNG"));
        bytes.close();

        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openUrl(slow.url());
        auto *older = window.findChild<UrlDownload *>();
        QVERIFY(older);
        QSignalSpy oldCanceled(older, &UrlDownload::canceled);
        QSignalSpy oldSucceeded(older, &UrlDownload::succeeded);
        QTRY_VERIFY(slow.findChild<QTcpSocket *>());

        window.openUrl(QUrl(QStringLiteral("https:/missing-host")));
        const auto dismissAlert = [&] {
            if (auto *alert = window.findChild<QMessageBox *>())
                alert->close();
        };
        const auto cleanup = qScopeGuard(dismissAlert);
        QVERIFY(window.findChild<QMessageBox *>());
        dismissAlert();
        QCOMPARE(window.findChildren<UrlDownload *>().size(), 1);
        QCOMPARE(oldCanceled.count(), 0);

        window.pickUrl();
        auto *input = window.findChild<QInputDialog *>();
        QVERIFY(input);
        input->setTextValue(QStringLiteral("  ") + redirect.url().toString()
                            + QStringLiteral("  "));
        input->accept();
        QCOMPARE(oldCanceled.count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 4000);
        QCOMPARE(window.getCurrentFileDetails().dimensions.source, image.size());
        QCOMPARE(oldSucceeded.count(), 0);
        QTRY_VERIFY(window.findChildren<UrlDownload *>().isEmpty());
        window.close();
    }

    void testDownloadValidatesAbsoluteImageUrl()
    {
        for (const QString &text :
             { QStringLiteral("https:/missing-host"), QStringLiteral("file:///tmp/image.png"),
               QStringLiteral("example.com/image.png") }) {
            UrlDownload download;
            QSignalSpy failed(&download, &UrlDownload::failed);
            download.start(QUrl(text));
            QCOMPARE(failed.count(), 1);
            QVERIFY(download.findChildren<QNetworkReply *>().isEmpty());
        }
    }

    void testDownloadCleanup()
    {
        QString path;
        for (int i = 0; i < 10; ++i) {
            RemediationHttpServer server;
            server.body = remediationPng();
            UrlDownload download;
            QSignalSpy done(&download, &UrlDownload::succeeded);
            download.start(server.url());
            QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
            path = qvariant_cast<UrlDownload::Artifact>(done.at(0).at(0)).path;
            QVERIFY(QFile::exists(path));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QCOMPARE(download.findChildren<QNetworkReply *>().size(), 0);
            done.clear();
        }
        QVERIFY(!QFile::exists(path));
        RemediationHttpServer server;
        server.stalled = true;
        UrlDownload download;
        QSignalSpy canceled(&download, &UrlDownload::canceled);
        download.start(server.url());
        download.cancel();
        QCOMPARE(canceled.count(), 1);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(download.findChildren<QNetworkReply *>().size(), 0);
    }
    void testDownloadHttpFailureCleanup()
    {
        const auto directories = [] {
            return QDir(QDir::tempPath())
                    .entryList({ "FovelleDownload-*" }, QDir::Dirs | QDir::NoDotAndDotDot);
        };
        const auto baseline = directories();
        RemediationHttpServer server;
        server.status = "404 Not Found";
        server.body = "error body";
        UrlDownload download;
        QSignalSpy failed(&download, &UrlDownload::failed);
        download.start(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 2000);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(download.findChildren<QNetworkReply *>().size(), 0);
        QCOMPARE(directories(), baseline);
    }
    void testDownloadIdleTimeout()
    {
        RemediationHttpServer server;
        server.stalled = true;
        UrlDownload::Policy policy;
        policy.idleTimeoutMs = 100;
        policy.totalTimeoutMs = 1000;
        UrlDownload download(policy);
        QSignalSpy failed(&download, &UrlDownload::failed);
        download.start(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 1500);
        QVERIFY(failed.at(0).at(0).toString().contains("idle", Qt::CaseInsensitive));
    }
    void testDownloadTranslatedFailure()
    {
#ifdef FOVELLE_TRANSLATIONS_DIR
        QTranslator translator;
        QVERIFY(translator.load(QString::fromUtf8(FOVELLE_TRANSLATIONS_DIR) + "/qview_zh_Hans.qm"));
        QCoreApplication::installTranslator(&translator);
        const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
        RemediationHttpServer server;
        server.stalled = true;
        UrlDownload::Policy policy;
        policy.idleTimeoutMs = 50;
        UrlDownload download(policy);
        QSignalSpy failed(&download, &UrlDownload::failed);
        download.start(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 1000);
        QCOMPARE(failed.at(0).at(0).toString(), QString::fromUtf8("下载等待数据超时"));
#else
        QCOMPARE(QCoreApplication::translate("UrlDownload", "Download idle timeout"),
                 QString("Download idle timeout"));
#endif
    }
    void testScopedHDRDisplayRestoresEnvironment()
    {
        const bool had = qEnvironmentVariableIsSet("FOVELLE_TEST_DISPLAY_HEADROOM");
        const QByteArray original = qgetenv("FOVELLE_TEST_DISPLAY_HEADROOM");
        const bool hadCurrent = qEnvironmentVariableIsSet("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM");
        const QByteArray originalCurrent = qgetenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM");
        const auto restore = qScopeGuard([&] {
            if (had)
                qputenv("FOVELLE_TEST_DISPLAY_HEADROOM", original);
            else
                qunsetenv("FOVELLE_TEST_DISPLAY_HEADROOM");
            if (hadCurrent)
                qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", originalCurrent);
            else
                qunsetenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM");
        });
        const QList<QPair<bool, QByteArray>> values{
            { false, { } }, { true, { } }, { true, "1" }, { true, "2.75" }
        };
        for (const auto &potentialBefore : values)
            for (const auto &currentBefore : values) {
                if (potentialBefore.first)
                    qputenv("FOVELLE_TEST_DISPLAY_HEADROOM", potentialBefore.second);
                else
                    qunsetenv("FOVELLE_TEST_DISPLAY_HEADROOM");
                if (currentBefore.first)
                    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", currentBefore.second);
                else
                    qunsetenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM");
                {
                    ScopedHDRTestDisplay display;
                    QCOMPARE(qgetenv("FOVELLE_TEST_DISPLAY_HEADROOM"), QByteArray("4"));
                    QCOMPARE(qgetenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM"), QByteArray("4"));
                }
                QCOMPARE(qEnvironmentVariableIsSet("FOVELLE_TEST_DISPLAY_HEADROOM"),
                         potentialBefore.first);
                QCOMPARE(qgetenv("FOVELLE_TEST_DISPLAY_HEADROOM"), potentialBefore.second);
                QCOMPARE(qEnvironmentVariableIsSet("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM"),
                         currentBefore.first);
                QCOMPARE(qgetenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM"), currentBefore.second);
            }
    }
    void testDownloadProgressKeepsIdleAlive()
    {
        RemediationHttpServer server;
        server.dripping = true;
        UrlDownload::Policy policy;
        policy.idleTimeoutMs = 350;
        policy.totalTimeoutMs = 3000;
        UrlDownload download(policy);
        QSignalSpy failed(&download, &UrlDownload::failed);
        QSignalSpy progress(&download, &UrlDownload::progress);
        download.start(server.url());
        QTRY_VERIFY_WITH_TIMEOUT(progress.count() >= 2, 1500);
        QTest::qWait(policy.idleTimeoutMs * 2);
        QCOMPARE(failed.count(), 0);
        QVERIFY(progress.count() >= 3);
        download.cancel();
    }
    void testDownloadTotalTimeout()
    {
        RemediationHttpServer server;
        server.dripping = true;
        UrlDownload::Policy policy;
        policy.idleTimeoutMs = 2000;
        policy.totalTimeoutMs = 600;
        QVERIFY(policy.totalTimeoutMs < policy.idleTimeoutMs);
        UrlDownload download(policy);
        QSignalSpy failed(&download, &UrlDownload::failed);
        QSignalSpy progress(&download, &UrlDownload::progress);
        download.start(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 3000);
        QVERIFY2(progress.count() >= 2,
                 "The total-deadline case must observe actual streaming progress");
        QVERIFY(download.receivedBytes() > 0);
        QCOMPARE(failed.at(0).at(0).toString(),
                 QCoreApplication::translate("UrlDownload", "Download total timeout"));
    }
    void testDownloadRedirectAdmission()
    {
        RemediationHttpServer server;
        server.body = remediationPng();
        const auto run = [&](const QString &suffix, bool accepted, const QString &message = { }) {
            UrlDownload download;
            QSignalSpy done(&download, &UrlDownload::succeeded);
            QSignalSpy failed(&download, &UrlDownload::failed);
            download.start(server.url(suffix));
            QTRY_COMPARE_WITH_TIMEOUT(done.size() + failed.size(), 1, 3000);
            QCOMPARE(done.size(), accepted ? 1 : 0);
            if (accepted) {
                const auto artifact = qvariant_cast<UrlDownload::Artifact>(done.first().first());
                QCOMPARE(QFileInfo(artifact.path).suffix(), QStringLiteral("png"));
                QFile file(artifact.path);
                QVERIFY(file.open(QIODevice::ReadOnly));
                QCOMPARE(file.readAll(), server.body);
            } else if (!message.isEmpty()) {
                QVERIFY2(failed.first().first().toString().contains(message, Qt::CaseInsensitive),
                         qPrintable(failed.first().first().toString()));
            }
        };

        server.redirectTargets.insert("/image.move", "actual.eps");
        run("move", true);
        QCOMPARE(server.requests, 2);
        server.redirectTargets.insert("/image.local-file", "file:///tmp/Fovelle-thumbnail.png");
        run("local-file", false);
        QCOMPARE(server.requests, 3);
        server.redirectTargets.insert("/image.credentials",
                                      "http://name:secret@127.0.0.1:"
                                              + QByteArray::number(server.serverPort())
                                              + "/actual");
        run("credentials", false);
        QCOMPARE(server.requests, 4);
        server.redirectTargets.insert("/image.loop", "/loop-2");
        server.redirectTargets.insert("/loop-2", "/image.loop#other-fragment");
        run("loop", false, "redirect");
        QCOMPARE(server.requests, 6);
        server.redirectTargets.insert("/image.chain", "/hop-1");
        for (int hop = 1; hop <= 5; ++hop)
            server.redirectTargets.insert("/hop-" + QByteArray::number(hop),
                                          "/hop-" + QByteArray::number(hop + 1));
        run("chain", false, "redirect");
        QCOMPARE(server.requests, 12);
        server.redirectTargets.insert("/image.malformed", "http://[invalid-address");
        run("malformed", false, "redirect");
        QCOMPARE(server.requests, 13);
        server.status = "302 Found";
        run("missing-location", false, "redirect");
    }

    void testDownloadRejectsHttpsDowngrade()
    {
        QTemporaryDir identity;
        QVERIFY(identity.isValid());
        QFile keyFile(identity.filePath("key.pem"));
        QFile certificateFile(identity.filePath("certificate.pem"));
        QFile authorityFile(identity.filePath("ca.pem"));
        const QString authorityKey = identity.filePath("ca.key");
        const QString request = identity.filePath("request.pem");
        QFile extensions(identity.filePath("server.ext"));
        QVERIFY(extensions.open(QIODevice::WriteOnly));
        QVERIFY(extensions.write("basicConstraints=critical,CA:FALSE\n"
                                 "keyUsage=critical,digitalSignature,keyEncipherment\n"
                                 "extendedKeyUsage=serverAuth\nsubjectAltName=IP:127.0.0.1\n")
                > 0);
        extensions.close();
        const auto openssl = [](const QStringList &arguments) {
            QProcess process;
            process.start("/usr/bin/openssl", arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit
                    && process.exitCode() == 0;
        };
        QVERIFY(openssl({ "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj",
                          "/CN=Fovelle test CA", "-addext", "basicConstraints=critical,CA:TRUE",
                          "-addext", "keyUsage=keyCertSign", "-keyout", authorityKey, "-out",
                          authorityFile.fileName() }));
        QVERIFY(openssl({ "req", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=localhost",
                          "-keyout", keyFile.fileName(), "-out", request }));
        QVERIFY(openssl({ "x509", "-req", "-in", request, "-CA", authorityFile.fileName(), "-CAkey",
                          authorityKey, "-set_serial", "1", "-days", "1", "-extfile",
                          extensions.fileName(), "-out", certificateFile.fileName() }));
        QVERIFY(keyFile.open(QIODevice::ReadOnly));
        QVERIFY(certificateFile.open(QIODevice::ReadOnly));
        QVERIFY(authorityFile.open(QIODevice::ReadOnly));
        const QSslCertificate certificate(&certificateFile);
        const QSslCertificate authority(&authorityFile);
        const QSslKey key(&keyFile, QSsl::Rsa);
        QVERIFY(!certificate.isNull() && !authority.isNull() && !key.isNull());

        const auto saved = QSslConfiguration::defaultConfiguration();
        auto trust = saved;
        trust.setCaCertificates({ authority });
        QSslConfiguration::setDefaultConfiguration(trust);
        const auto restore =
                qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(saved); });

        auto tls = saved;
        tls.setLocalCertificate(certificate);
        tls.setPrivateKey(key);
        tls.setPeerVerifyMode(
                QSslSocket::VerifyNone); // Server does not require a client certificate.
        QSslServer secure;
        secure.setSslConfiguration(tls);
        QVERIFY(secure.listen(QHostAddress::LocalHost));
        RemediationHttpServer cleartext;
        cleartext.body = remediationPng();
        int secureRequests = 0;
        connect(&secure, &QTcpServer::pendingConnectionAvailable, &secure, [&] {
            auto *socket = secure.nextPendingConnection();
            QVERIFY(socket);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                const auto request = socket->peek(8192);
                if (!request.contains("\r\n\r\n"))
                    return;
                socket->read(request.size());
                ++secureRequests;
                if (request.startsWith("GET /valid ")) {
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                                  + QByteArray::number(cleartext.body.size()) + "\r\n\r\n"
                                  + cleartext.body);
                } else {
                    socket->write("HTTP/1.1 302 Found\r\nConnection: close\r\nContent-Length: "
                                  "0\r\nLocation: "
                                  + cleartext.url().toEncoded() + "\r\n\r\n");
                }
                socket->disconnectFromHost();
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        });
        const auto url = [&](const QString &path) {
            return QUrl(
                    QStringLiteral("https://127.0.0.1:%1/%2").arg(secure.serverPort()).arg(path));
        };

        UrlDownload valid;
        QSignalSpy accepted(&valid, &UrlDownload::succeeded);
        QSignalSpy firstFailure(&valid, &UrlDownload::failed);
        valid.start(url("valid"));
        QTRY_COMPARE_WITH_TIMEOUT(accepted.size() + firstFailure.size(), 1, 5000);
        QVERIFY2(firstFailure.isEmpty(), qPrintable(firstFailure.value(0).value(0).toString()));
        UrlDownload downgrade;
        QSignalSpy delivered(&downgrade, &UrlDownload::succeeded);
        QSignalSpy denied(&downgrade, &UrlDownload::failed);
        downgrade.start(url("downgrade"));
        QTRY_COMPARE_WITH_TIMEOUT(denied.size(), 1, 5000);
        QVERIFY(denied.first().first().toString().contains("redirect", Qt::CaseInsensitive));
        QCOMPARE(secureRequests, 2);
        QCOMPARE(cleartext.requests, 0);
        QVERIFY(delivered.isEmpty());
    }

    void testDownloadRejectsUnsafeContent_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<QByteArray>("headers");
        QTest::addColumn<QByteArray>("status");
        QTest::newRow("html") << QByteArray("<html>not a picture</html>")
                              << QByteArray("Content-Type: image/png\r\n") << QByteArray("200 OK");
        QTest::newRow("empty") << QByteArray() << QByteArray("Content-Length: 0\r\n")
                               << QByteArray("200 OK");
        QTest::newRow("oversized-dimensions")
                << remediationPng(QSize(4100, 4100)) << QByteArray() << QByteArray("200 OK");
        QTest::newRow("too-many-frames")
                << remediationGif(1025) << QByteArray() << QByteArray("200 OK");
        QTest::newRow("partial-response")
                << remediationPng() << QByteArray("Content-Range: bytes 0-19/100\r\n")
                << QByteArray("206 Partial Content");
        QTest::newRow("ambiguous-length")
                << remediationPng() << QByteArray("Content-Length: 18446744073709551615\r\n")
                << QByteArray("200 OK");
        QTest::newRow("encoding") << qCompress(remediationPng()).mid(4)
                                  << QByteArray("Content-Encoding: deflate\r\n")
                                  << QByteArray("200 OK");
        QTest::newRow("svg-external")
                << QByteArray("<svg xmlns='http://www.w3.org/2000/svg' width='20' height='10'>"
                              "<image href='https://example.invalid/example.png'/></svg>")
                << QByteArray() << QByteArray("200 OK");
        QTest::newRow("svg-dtd") << QByteArray(
                "<!DOCTYPE svg><svg xmlns='http://www.w3.org/2000/svg' "
                "width='20' height='10'/>")
                                 << QByteArray() << QByteArray("200 OK");
    }

    void testDownloadRejectsUnsafeContent()
    {
        QFETCH(QByteArray, body);
        QFETCH(QByteArray, headers);
        QFETCH(QByteArray, status);
        const auto temporaries = [] {
            return QDir(QDir::tempPath()).entryList({ "FovelleDownload-*" }, QDir::Dirs);
        };
        const auto baseline = temporaries();
        RemediationHttpServer server;
        server.body = body;
        server.headers = headers;
        server.status = status;
        UrlDownload download;
        QSignalSpy delivered(&download, &UrlDownload::succeeded);
        QSignalSpy failed(&download, &UrlDownload::failed);
        download.start(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(delivered.size() + failed.size(), 1, 3000);
        QVERIFY(delivered.isEmpty());
        QCOMPARE(failed.size(), 1);
        QTRY_COMPARE(temporaries(), baseline);
    }

    void testDownloadLimits()
    {
        for (bool chunked : { false, true })
            for (int length : { 1024, 1025 }) {
                RemediationHttpServer server;
                server.body = remediationPng();
                QVERIFY(!server.body.isEmpty() && server.body.size() < length);
                server.body.resize(length, '\0');
                server.chunked = chunked;
                UrlDownload::Policy policy;
                policy.maxBytes = 1024;
                UrlDownload download(policy);
                QSignalSpy done(&download, &UrlDownload::succeeded);
                QSignalSpy failed(&download, &UrlDownload::failed);
                download.start(server.url());
                QTRY_VERIFY_WITH_TIMEOUT(done.count() + failed.count() == 1, 2000);
                QCOMPARE(done.count(), length == 1024 ? 1 : 0);
                QCOMPARE(failed.count(), length == 1025 ? 1 : 0);
                QVERIFY(download.receivedBytes() <= 1024);
            }
        RemediationHttpServer server;
        server.headers = "Content-Length: 1025\r\n";
        UrlDownload::Policy policy;
        policy.maxBytes = 1024;
        UrlDownload download(policy);
        QSignalSpy failed(&download, &UrlDownload::failed);
        download.start(server.url());
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 2000);
        QCOMPARE(download.receivedBytes(), 0);
    }
    void testDownloadProgressAndCancel()
    {
        RemediationHttpServer server;
        server.dripping = true;
        UrlDownload download;
        QSignalSpy done(&download, &UrlDownload::succeeded);
        QSignalSpy failed(&download, &UrlDownload::failed);
        QSignalSpy canceled(&download, &UrlDownload::canceled);
        download.start(server.url());
        QTest::qWait(80);
        download.cancel();
        download.cancel();
        QTest::qWait(100);
        QCOMPARE(canceled.count(), 1);
        QCOMPARE(done.count(), 0);
        QCOMPARE(failed.count(), 0);
        // Exercise the actual MainWindow route; cancel must not open a native error dialog.
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.openUrl(server.url());
        auto *job = window.findChild<UrlDownload *>();
        QVERIFY(job);
        job->cancel();
        QTest::qWait(30);
        QVERIFY(!QApplication::activeModalWidget());
    }
    void testFolderScanAsync()
    {
        QTemporaryDir directory;
        for (const QString &name : { "10.png", "2.png", "1.png" })
            QVERIFY(QImage(2, 2, QImage::Format_ARGB32).save(directory.filePath(name)));
        QVFileEnumerator enumerator;
        bool finished = false;
        enumerator.scanAsync(directory.path(), this, [&](auto files) {
            QCOMPARE(QThread::currentThread(), thread());
            QCOMPARE(files.size(), 3);
            QCOMPARE(QFileInfo(files.at(0).absoluteFilePath).fileName(), QString("1.png"));
            QCOMPARE(QFileInfo(files.at(1).absoluteFilePath).fileName(), QString("2.png"));
            finished = true;
        });
        QVERIFY(!finished);
        QTRY_VERIFY_WITH_TIMEOUT(finished, 3000);
    }
    void testFolderScanGeneration()
    {
        QTemporaryDir a, b;
        QVERIFY(QImage(2, 2, QImage::Format_ARGB32).save(a.filePath("a.png")));
        QVERIFY(QImage(2, 2, QImage::Format_ARGB32).save(b.filePath("b.png")));
        QVImageCore core;
        core.loadFile(a.path());
        core.loadFile(b.path());
        QTRY_COMPARE_WITH_TIMEOUT(core.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                  b.filePath("b.png"), 4000);
        QTest::qWait(100);
        QCOMPARE(core.getCurrentFileDetails().folderFileInfoList.getBaseDir(), b.path());
        core.closeImage();
        QTest::qWait(50);
        QVERIFY(!core.hasFileOrPendingLoad());
    }
    void testDirectoryOpenAndNavigation()
    {
        QTemporaryDir directory;
        QVERIFY(QImage(2, 2, QImage::Format_ARGB32).save(directory.filePath("1.png")));
        QVERIFY(QImage(2, 2, QImage::Format_ARGB32).save(directory.filePath("2.png")));
        QVImageCore core;
        core.loadFile(directory.path());
        QTRY_VERIFY_WITH_TIMEOUT(core.getCurrentFileDetails().isPixmapLoaded, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(core.getCurrentFileDetails().folderFileInfoList.size(), 2, 4000);
        core.goToFile(Qv::GoToFileMode::Next);
        QTRY_COMPARE_WITH_TIMEOUT(core.getCurrentFileDetails().fileInfo.fileName(),
                                  QString("2.png"), 4000);
    }
    void testReverseSeekCost()
    {
        const auto path = qEnvironmentVariable("FOVELLE_REPLAY_SAMPLE");
        if (path.isEmpty())
            QSKIP("Opt-in reverse seek measurement");
        constexpr int steps = 128;
        QVMovie movie;
        QVMovie::PlaybackSource prepared;
        QvAsync::run(
                movie,
                [path] {
                    QImageReader reader(path);
                    auto source = QVMovie::probePlayback(path, reader);
                    const auto image = source.native ? source.native->frame(0) : reader.read();
                    QVMovie::preparePlayback(source, path, image, { }, reader.nextImageDelay(),
                                             false);
                    return source;
                },
                [&](QVMovie::PlaybackSource result) { prepared = std::move(result); });
        QTRY_VERIFY_WITH_TIMEOUT(!prepared.preparedFrames.isEmpty(), 30000);
        QVERIFY(prepared.count > steps);
        QImageReader reference(path);
        reference.setAutoTransform(true);
        const auto native = QVMovie::probePlayback(path, reference).native;
        QCOMPARE(bool(native), bool(prepared.native));
        QVERIFY(!native || !native->hasNativeFrames());
        QList<QByteArray> hashes;
        QList<int> delays;
        const auto hash = [](const QImage &img) {
            return QCryptographicHash::hash(
                    QByteArray::fromRawData(reinterpret_cast<const char *>(img.constBits()),
                                            int(img.sizeInBytes())),
                    QCryptographicHash::Sha256);
        };
        for (int i = 0; i < prepared.count; ++i) {
            const auto frame = native ? native->frame(i) : reference.read();
            QVERIFY(!frame.isNull());
            if (i >= prepared.count - steps) {
                hashes.append(hash(QPixmap::fromImage(frame).toImage()));
                delays.append(qMax(1, native ? native->frameDelay(i) : reference.nextImageDelay()));
            }
        }
        movie.setCacheMode(QVMovie::CacheAll);
        movie.setAsyncPlayback(true);
        movie.setPreparedFileName(path, prepared, { });
        QVERIFY(movie.jumpToFrame(0));
        QTRY_COMPARE(movie.currentFrameNumber(), 0);
        QVERIFY(movie.jumpToFrame(0, true));
        QCOMPARE(movie.state(), QVMovie::Paused);
        QTest::qWait(500);
        QSignalSpy published(&movie, &QVMovie::frameChanged);
        QSignalSpy errors(&movie, &QVMovie::error);
        const int before = movie.property("readCompletions").toInt();
        quint64 peak = movie.cachedBytes();
        QByteArray times;
        for (int step = 1; step <= steps; ++step) {
            QElapsedTimer elapsed;
            elapsed.start();
            const bool requested = movie.jumpToPreviousFrame();
            if (published.isEmpty())
                QVERIFY(published.wait(30000));
            const qint64 ns = elapsed.nsecsElapsed();
            QVERIFY(requested);
            QVERIFY(errors.isEmpty());
            QCOMPARE(published.size(), 1);
            QCOMPARE(published.takeFirst().at(0).toInt(), prepared.count - step);
            QCOMPARE(movie.currentFrameNumber(), prepared.count - step);
            QCOMPARE(movie.state(), QVMovie::Paused);
            QCOMPARE(hash(movie.currentImage()), hashes.at(steps - step));
            QCOMPARE(movie.nextFrameDelay(), delays.at(steps - step));
            peak = qMax(peak, movie.cachedBytes());
            QVERIFY(peak <= 64ULL * 1024 * 1024);
            if (!times.isEmpty())
                times.append(',');
            times.append(QByteArray::number(ns));
        }
        qInfo().noquote() << "REPLAY_NS" << times << "PEAK" << peak << "READS"
                          << movie.property("readCompletions").toInt() - before << "COUNT"
                          << prepared.count << "SIZE" << movie.currentImage().size() << "NATIVE"
                          << bool(native);
    }
    void testMovieBoundedCache()
    {
        QTemporaryDir dir;
        const auto path = createBase64Image(dir, "movie", "png", tinyAnimatedPngBase64);
        QVMovie movie(path);
        movie.setCacheMode(QVMovie::CacheAll);
        movie.setCacheByteLimit(16);
        QVERIFY(movie.jumpToFrame(0));
        const auto first = movie.currentImage();
        QVERIFY(movie.jumpToFrame(1));
        QVERIFY(movie.cachedBytes() <= 16);
        QVERIFY(movie.jumpToFrame(0));
        QCOMPARE(movie.currentImage(), first);
        QVERIFY(movie.cachedBytes() <= 16);
        movie.setCacheByteLimit(1);
        QVERIFY(movie.jumpToFrame(1));
        QCOMPARE(movie.cachedBytes(), quint64(0));
        QVMovie gif(QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif");
        gif.setCacheMode(QVMovie::CacheAll);
        gif.setCacheByteLimit(1024);
        QCOMPARE(gif.frameCount(), 4);
        QVERIFY(gif.jumpToFrame(0));
        const auto initial = gif.currentImage();
        QVERIFY(gif.jumpToFrame(3));
        QVERIFY(gif.cachedBytes() <= 1024);
        QVERIFY(gif.jumpToFrame(0));
        QCOMPARE(gif.currentImage(), initial);

        // A prepared GIF must service a wrap and the next reverse step
        // synchronously, even with no event-loop turn between the commands.
        const QString file = gif.fileName();
        QVMovie::PlaybackSource prepared;
        QVMovie reverse;
        QvAsync::run(
                reverse,
                [file] {
                    QImageReader reader(file);
                    auto source = QVMovie::probePlayback(file, reader);
                    const auto image = reader.read();
                    QVMovie::preparePlayback(source, file, image, { }, reader.nextImageDelay(),
                                             false);
                    return source;
                },
                [&](QVMovie::PlaybackSource source) { prepared = std::move(source); });
        QTRY_COMPARE(prepared.preparedFrames.size(), 1);
        reverse.setAsyncPlayback(true);
        reverse.setCacheMode(QVMovie::CacheAll);
        reverse.setCacheByteLimit(8192);
        reverse.setPreparedFileName(file, prepared, { });
        QVERIFY(reverse.jumpToFrame(0));
        QTRY_VERIFY(reverse.cachedBytes() > quint64(initial.sizeInBytes()));
        QCOMPARE(reverse.currentFrameNumber(), 0);
        for (int target : { 3, 2 }) {
            QVERIFY(reverse.jumpToPreviousFrame());
            QCOMPARE(reverse.currentFrameNumber(), target);
            QVERIFY(gif.jumpToFrame(target));
            QCOMPARE(reverse.currentImage(), gif.currentImage());
            QVERIFY(reverse.cachedBytes() <= 8192);
        }
        reverse.setCacheByteLimit(1);
        QCOMPARE(reverse.cachedBytes(), quint64(0));

        // Two frames disable both speculative workers. Only the required
        // foreground pass to frame 3 can have supplied frame 2.
        QVMovie narrow;
        narrow.setAsyncPlayback(true);
        narrow.setCacheMode(QVMovie::CacheAll);
        const quint64 limit = 2 * quint64(prepared.preparedFrames.first().image.sizeInBytes());
        narrow.setCacheByteLimit(limit);
        narrow.setPreparedFileName(file, prepared, { });
        QVERIFY(narrow.jumpToFrame(0));
        QVERIFY(narrow.jumpToPreviousFrame());
        QTRY_COMPARE(narrow.currentFrameNumber(), 3);
        QVERIFY(narrow.jumpToPreviousFrame());
        QCOMPARE(narrow.currentFrameNumber(), 2); // no event-loop turn
        QCOMPARE(narrow.currentImage(), gif.currentImage());
        QCOMPARE(narrow.nextFrameDelay(), gif.nextFrameDelay());
        QVERIFY(narrow.cachedBytes() <= limit);
        QVERIFY(narrow.jumpToNextFrame());
        QCOMPARE(narrow.currentFrameNumber(), 3);
        narrow.setCacheByteLimit(1);
        QCOMPARE(narrow.cachedBytes(), quint64(0));

        // Both requests precede the worker's queued completion.
        narrow.setCacheByteLimit(limit);
        QSignalSpy published(&narrow, &QVMovie::frameChanged);
        QVERIFY(narrow.jumpToPreviousFrame());
        QVERIFY(narrow.jumpToPreviousFrame());
        QTRY_COMPARE(narrow.currentFrameNumber(), 1);
        QCOMPARE(published.size(), 1);
        QVERIFY(gif.jumpToFrame(1));
        QCOMPARE(narrow.currentImage(), gif.currentImage());
        QVERIFY(narrow.cachedBytes() <= limit);

        // The wrap is inside the speculative block. Shrinking the cache
        // before its queued completion must wake the waiting request.
        QVMovie canceled;
        canceled.setAsyncPlayback(true);
        canceled.setCacheMode(QVMovie::CacheAll);
        canceled.setCacheByteLimit(8192);
        canceled.setPreparedFileName(file, prepared, { });
        QVERIFY(canceled.jumpToFrame(0));
        QSignalSpy delivered(&canceled, &QVMovie::frameChanged);
        QVERIFY(canceled.jumpToPreviousFrame());
        canceled.setCacheByteLimit(1);
        QTRY_COMPARE(canceled.currentFrameNumber(), 3);
        QCOMPARE(delivered.size(), 1);
        QVERIFY(gif.jumpToFrame(3));
        QCOMPARE(canceled.currentImage(), gif.currentImage());
        QCOMPARE(canceled.cachedBytes(), quint64(0));

        // Stopping invalidates both the old block and the queued retry.
        canceled.setCacheByteLimit(8192);
        canceled.setPreparedFileName(file, prepared, { });
        QVERIFY(canceled.jumpToFrame(0));
        delivered.clear();
        QVERIFY(canceled.jumpToPreviousFrame());
        canceled.setCacheMode(QVMovie::CacheNone);
        canceled.stop();
        QTest::qWait(50);
        QCOMPARE(delivered.size(), 0);
        QCOMPARE(canceled.currentFrameNumber(), 0);
        QCOMPARE(canceled.cachedBytes(), quint64(0));
    }
    void testMoviePauseResume_data()
    {
        QTest::addColumn<bool>("async");
        QTest::addColumn<bool>("apng");
        QTest::addColumn<bool>("boundedCache");
        for (bool async : { false, true })
            for (bool apng : { false, true })
                for (bool cache : { false, true })
                    QTest::newRow(qPrintable(
                            QString("async=%1-apng=%2-cache=%3").arg(async).arg(apng).arg(cache)))
                            << async << apng << cache;
    }
    void testMoviePauseResume()
    {
        QFETCH(bool, async);
        QFETCH(bool, apng);
        QFETCH(bool, boundedCache);
        QTemporaryDir dir;
        const auto path = apng ? createBase64Image(dir, "resume", "png", tinyAnimatedPngBase64)
                               : QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif";
        QVMovie reference(path);
        reference.setCacheMode(QVMovie::CacheAll);
        QVMovie movie(path);
        movie.setAsyncPlayback(async);
        movie.setSpeed(50);
        movie.setCacheMode(boundedCache ? QVMovie::CacheAll : QVMovie::CacheNone);
        movie.setCacheByteLimit(1);
        QSignalSpy errors(&movie, &QVMovie::error);
        QSignalSpy frames(&movie, &QVMovie::frameChanged);
        // Pause from publication, before the next timer can be armed.
        bool pauseOnFrame = true;
        connect(&movie, &QVMovie::frameChanged, &movie, [&](int) {
            if (pauseOnFrame)
                movie.setPaused(true);
        });
        movie.start();
        QTRY_COMPARE_WITH_TIMEOUT(movie.state(), QVMovie::Paused, 1000);
        for (int round = 0; round < 2; ++round) {
            const int previous = movie.currentFrameNumber();
            const int count = frames.count();
            const QImage image = movie.currentImage();
            movie.setPaused(true);
            QTest::qWait(120);
            QCOMPARE(frames.count(), count);
            QCOMPARE(movie.currentImage(), image);
            movie.setPaused(false);
            // The next publication pauses again: detect exact frame order.
            QTRY_COMPARE_WITH_TIMEOUT(frames.count(), count + 1, 1000);
            const int expected = (previous + 1) % movie.frameCount();
            QCOMPARE(movie.currentFrameNumber(), expected);
            QVERIFY(reference.jumpToFrame(expected));
            QCOMPARE(movie.currentImage(), reference.currentImage());
            QCOMPARE(movie.property("decoderCreations").toInt(), async ? 1 : 0);
            QVERIFY(movie.cachedBytes() <= 1);
        }
        auto *timer = movie.findChild<QTimer *>();
        QVERIFY(timer);
        MovieTimerObservation observation(movie, pauseOnFrame);
        timer->installEventFilter(&observation);
        const int count = frames.count();
        const int previous = movie.currentFrameNumber();
        pauseOnFrame = false;
        movie.setPaused(false);
        movie.setPaused(false); // repeated resume must not enqueue duplicate work
        QTRY_COMPARE_WITH_TIMEOUT(observation.deliveries, 1, 1000);
        QVERIFY(observation.valid);
        QTRY_COMPARE_WITH_TIMEOUT(movie.state(), QVMovie::Paused, 1000);
        QCOMPARE(frames.count(), count + 2);
        const int expected = (previous + 2) % movie.frameCount();
        QCOMPARE(movie.currentFrameNumber(), expected);
        QVERIFY(reference.jumpToFrame(expected));
        QCOMPARE(movie.currentImage(), reference.currentImage());
        QCOMPARE(movie.property("decoderCreations").toInt(), async ? 1 : 0);
        QVERIFY(movie.cachedBytes() <= 1);
        movie.stop();
        QCOMPARE(errors.count(), 0);
    }
    void testMovieResumeDelayedDispatch_data()
    {
        QTest::addColumn<bool>("async");
        QTest::newRow("async-queue") << true;
        QTest::newRow("gui-dispatch") << false;
    }
    void testMovieResumeDelayedDispatch()
    {
        QFETCH(bool, async);
        const auto path = QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif";
        QVMovie movie(path);
        movie.setAsyncPlayback(async);
        movie.setSpeed(50);
        QSignalSpy frames(&movie, &QVMovie::frameChanged);
        QSignalSpy errors(&movie, &QVMovie::error);
        bool pauseOnFrame = true;
        connect(&movie, &QVMovie::frameChanged, &movie, [&](int) {
            if (pauseOnFrame)
                movie.setPaused(true);
        });
        movie.start();
        QTRY_COMPARE_WITH_TIMEOUT(movie.state(), QVMovie::Paused, 1000);
        const int previous = movie.currentFrameNumber();
        const int count = frames.count();
        auto *timer = movie.findChild<QTimer *>();
        QVERIFY(timer);
        MovieTimerObservation observation(movie, pauseOnFrame);
        timer->installEventFilter(&observation);
        auto entered = std::make_shared<QSemaphore>();
        auto release = std::make_shared<QSemaphore>();
        const auto unblock = qScopeGuard([release] { release->release(4); });
        if (async) {
            for (int i = 0; i < 4; ++i)
                QvAsync::schedule([entered, release] {
                    entered->release();
                    release->acquire();
                });
            QTRY_COMPARE_WITH_TIMEOUT(entered->available(), 4, 2000);
        }
        pauseOnFrame = false;
        movie.setPaused(false);
        // Intentionally do not pump events: reproduce queue latency or an
        // overdue GUI timer independently of the hosted runner's speed.
        QThread::msleep(static_cast<unsigned long>(movie.nextFrameDelay() + 80));
        if (async) {
            QCOMPARE(frames.count(), count);
            release->release(4);
        } else {
            QVERIFY(timer->isActive());
            QCOMPARE(timer->remainingTime(), 0);
        }
        QTRY_COMPARE_WITH_TIMEOUT(observation.deliveries, 1, 2000);
        QVERIFY(observation.valid);
        if (async) {
            QCOMPARE(observation.remaining, 0);
            QCOMPARE(observation.interval, 0);
        }
        QTRY_COMPARE_WITH_TIMEOUT(movie.state(), QVMovie::Paused, 1000);
        QCOMPARE(frames.count(), count + 2);
        const int expected = (previous + 2) % movie.frameCount();
        QCOMPARE(movie.currentFrameNumber(), expected);
        QVMovie reference(path);
        reference.setCacheMode(QVMovie::CacheAll);
        QVERIFY(reference.jumpToFrame(expected));
        QCOMPARE(movie.currentImage(), reference.currentImage());
        QCOMPARE(errors.count(), 0);
        qInfo() << "DELAYED_RESUME" << "async=" << async << "interval=" << observation.interval
                << "remaining=" << observation.remaining;
        movie.stop();
    }
    void testMoviePauseQueuedRead_data()
    {
        QTest::addColumn<QString>("action");
        for (const auto &action :
             { "completed", "inflight", "stop", "replace", "jump", "destroy", "pending-stop",
               "pending-replace", "pending-jump", "pending-destroy" })
            QTest::newRow(action) << QString::fromLatin1(action);
    }
    void testMoviePauseQueuedRead()
    {
        QFETCH(QString, action);
        auto entered = std::make_shared<QSemaphore>();
        auto release = std::make_shared<QSemaphore>();
        const auto unblock = qScopeGuard([release] { release->release(4); });
        for (int i = 0; i < 4; ++i)
            QvAsync::schedule([entered, release] {
                entered->release();
                release->acquire();
            });
        QTRY_COMPARE_WITH_TIMEOUT(entered->available(), 4, 2000);
        QTemporaryDir dir;
        const auto gif = QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif";
        auto movie = std::make_unique<QVMovie>(gif);
        movie->setCacheMode(QVMovie::CacheAll);
        movie->setAsyncPlayback(true);
        movie->setSpeed(50);
        QSignalSpy frames(movie.get(), &QVMovie::frameChanged);
        QSignalSpy errors(movie.get(), &QVMovie::error);
        movie->start();
        movie->setPaused(true);
        QCOMPARE(movie->currentFrameNumber(), -1);
        if (action == "inflight")
            movie->setPaused(false);
        else if (action == "stop")
            movie->stop();
        else if (action == "replace") {
            const auto path = createBase64Image(dir, "new", "png", tinyAnimatedPngBase64);
            movie->setFileName(path);
        } else if (action == "jump")
            QVERIFY(movie->jumpToFrame(2));
        else if (action == "destroy")
            movie.reset();
        release->release(4);
        // Sentinel verifies that the pool can progress after being released.
        auto completed = std::make_shared<std::atomic<bool>>(false);
        QvAsync::schedule([completed] { completed->store(true); });
        QTRY_VERIFY_WITH_TIMEOUT(completed->load(), 2000);
        QTest::qWait(120);
        if (action == "completed" || action.startsWith("pending-")) {
            QTRY_COMPARE_WITH_TIMEOUT(movie->property("readCompletions").toInt(), 1, 1000);
            QCOMPARE(movie->state(), QVMovie::Paused);
            QCOMPARE(frames.count(), 0);
            if (action == "pending-stop")
                movie->stop();
            else if (action == "pending-replace")
                movie->setFileName(createBase64Image(dir, "new", "png", tinyAnimatedPngBase64));
            else if (action == "pending-jump") {
                QVERIFY(movie->jumpToFrame(2));
                QTRY_COMPARE_WITH_TIMEOUT(movie->currentFrameNumber(), 2, 1000);
            } else if (action == "pending-destroy")
                movie.reset();
        }
        if (action.endsWith("destroy")) {
            QCOMPARE(frames.count(), 0);
            return;
        }
        if (action == "completed") {
            QCOMPARE(movie->state(), QVMovie::Paused);
            QCOMPARE(frames.count(), 0);
            QCOMPARE(movie->currentFrameNumber(), -1);
        }
        if (action == "stop" || action == "replace")
            QCOMPARE(frames.count(), 0);
        if (action != "inflight") {
            const int count = frames.count();
            connect(movie.get(), &QVMovie::frameChanged, movie.get(),
                    [&](int) { movie->setPaused(true); });
            movie->start();
            QTRY_COMPARE_WITH_TIMEOUT(frames.count(), count + 1, 1000);
            const int expected = action.endsWith("jump") ? 3 : 0;
            QCOMPARE(movie->currentFrameNumber(), expected);
            QVMovie reference(movie->fileName());
            reference.setCacheMode(QVMovie::CacheAll);
            QVERIFY(reference.jumpToFrame(expected));
            QCOMPARE(movie->currentImage(), reference.currentImage());
        }
        if (action == "completed" || action == "inflight")
            QCOMPARE(movie->property("decoderCreations").toInt(), 1);
        movie->stop();
        const int count = frames.count();
        QTest::qWait(120);
        QCOMPARE(frames.count(), count);
        QCOMPARE(errors.count(), 0);
    }
    void testMovieAsyncPlayback()
    {
        QTemporaryDir dir;
        const auto path = createBase64Image(dir, "movie", "png", tinyAnimatedPngBase64);
        QVMovie movie(path);
        movie.setAsyncPlayback(true);
        QSignalSpy frames(&movie, &QVMovie::frameChanged);
        movie.start();
        QCOMPARE(frames.count(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(frames.count() >= 2, 2000);
        movie.stop();
        const int count = frames.count();
        QTest::qWait(250);
        QCOMPARE(frames.count(), count);
        movie.setFileName(path);
        movie.start();
        QTRY_VERIFY_WITH_TIMEOUT(frames.count() > count, 2000);
    }
    void testMovieAsyncPlaybackSpeed_data()
    {
        QTest::addColumn<int>("speed");
        QTest::addColumn<int>("guiDelayMs");
        QTest::newRow("slow") << 50 << 0;
        QTest::newRow("normal") << 100 << 0;
        QTest::newRow("fast") << 200 << 0;
        QTest::newRow("gui-delayed") << 200 << 1000;
    }
    void testMovieAsyncPlaybackSpeed()
    {
        QFETCH(int, speed);
        QFETCH(int, guiDelayMs);
        const QString path = QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/remediation.gif";
        QImageReader reader(path);
        QVector<QImage> sourceFrames;
        QVector<int> sourceDelays;
        const int frameCount = reader.imageCount();
        QVERIFY(frameCount > 1);
        for (int frame = 0; frame < frameCount; ++frame) {
            const QImage image = reader.read();
            QVERIFY(!image.isNull());
            sourceFrames.append(image);
            sourceDelays.append(reader.nextImageDelay());
            QVERIFY(sourceDelays.last() > 0);
        }
        QVMovie movie(path);
        movie.setAsyncPlayback(true);
        movie.setSpeed(speed);
        auto *timer = movie.findChild<QTimer *>();
        QVERIFY(timer);
        MovieSpeedTimerObservation observation(movie);
        timer->installEventFilter(&observation);
        QSignalSpy frames(&movie, &QVMovie::frameChanged);
        QSignalSpy errors(&movie, &QVMovie::error);
        qint64 expectedElapsed = 0;
        bool injected = false;
        connect(&movie, &QVMovie::frameChanged, &movie, [&](int frame) {
            const int publication = frames.count();
            QCOMPARE(frame, (publication - 1) % frameCount);
            QCOMPARE(movie.currentImage(), sourceFrames.at(frame));
            const int expectedDelay = qMax(1, sourceDelays.at(frame)) * 100 / speed;
            QCOMPARE(movie.nextFrameDelay(), expectedDelay);
            if (publication < 20)
                expectedElapsed += expectedDelay;
            if (publication == 5 && guiDelayMs > 0) {
                injected = true;
                QThread::msleep(guiDelayMs);
            }
            if (publication == 20)
                movie.stop();
        });
        QElapsedTimer elapsed;
        elapsed.start();
        movie.start();
        QTRY_COMPARE_WITH_TIMEOUT(frames.count(), 20, 10000);
        const qint64 completedMs = elapsed.elapsed();
        QCOMPARE(movie.state(), QVMovie::NotRunning);
        QCOMPARE(errors.count(), 0);
        QCOMPARE(injected, guiDelayMs > 0);
        QVERIFY(observation.deliveries >= 19);
        QVERIFY(observation.valid);
        // Integer deadline rounding may lose <1 ms per scheduled frame.
        // Scheduler delays can increase this duration, never invalidate its lower bound.
        QVERIFY2(completedMs >= expectedElapsed - 20, "Playback skipped required frame holds");
        qInfo() << "MOVIE_SPEED_CONTRACT speed=" << speed << "gui_delay_ms=" << guiDelayMs
                << "elapsed_ms=" << completedMs << "minimum_ms=" << expectedElapsed - 20
                << "timer_events=" << observation.deliveries;
        QTest::qWait(100);
        QCOMPARE(frames.count(), 20);
    }
    void testMovieAsyncInvalidInput()
    {
        QTemporaryDir dir;
        QVMovie movie(dir.filePath("absent.gif"));
        movie.setAsyncPlayback(true);
        QSignalSpy failed(&movie, &QVMovie::error);
        QSignalSpy frames(&movie, &QVMovie::frameChanged);
        movie.start();
        QTRY_COMPARE_WITH_TIMEOUT(movie.state(), QVMovie::NotRunning, 1000);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(frames.count(), 0);
        QCOMPARE(movie.cachedBytes(), quint64(0));
    }
    void testMovieQueuedSourceReplacement()
    {
        auto entered = std::make_shared<QSemaphore>();
        auto release = std::make_shared<QSemaphore>();
        const auto unblock = qScopeGuard([release] { release->release(4); });
        for (int i = 0; i < 4; ++i)
            QvAsync::schedule([entered, release] {
                entered->release();
                release->acquire();
            });
        QTRY_COMPARE_WITH_TIMEOUT(entered->available(), 4, 2000);
        QTemporaryDir dir;
        const auto oldPath = createBase64Image(dir, "old", "png", tinyAnimatedPngBase64);
        QImage replacement(3, 3, QImage::Format_ARGB32);
        replacement.fill(Qt::cyan);
        const auto newPath = dir.filePath("new.png");
        QVERIFY(replacement.save(newPath));
        QVMovie movie(oldPath);
        movie.setAsyncPlayback(true);
        QSignalSpy frames(&movie, &QVMovie::frameChanged);
        movie.start();
        movie.setFileName(newPath);
        movie.start();
        bool heartbeat = false;
        QTimer::singleShot(0, this, [&] { heartbeat = true; });
        QTRY_VERIFY_WITH_TIMEOUT(heartbeat, 500);
        QCOMPARE(frames.count(), 0);
        release->release(4);
        QTRY_VERIFY_WITH_TIMEOUT(frames.count() > 0, 2000);
        QCOMPARE(movie.currentImage().pixelColor(1, 1), QColor(Qt::cyan));
        movie.stop();
    }
    void testLoaderNonblockingShutdown()
    {
        auto gate = std::make_shared<QSemaphore>();
        auto entered = std::make_shared<std::atomic<bool>>(false);
        auto gateTimedOut = std::make_shared<std::atomic<bool>>(false);
        const auto release = qScopeGuard([gate] {
            gate->release();
            QvAsync::drain(5000);
        });
        int deliveries = 0;
        auto loader = std::make_unique<QVImageLoader>(
                nullptr, [gate, entered, gateTimedOut](const QString &path, int, bool) {
                    entered->store(true);
                    // Let a blocking destructor return so the test can report the regression.
                    if (!gate->tryAcquire(1, 10000))
                        gateTimedOut->store(true);
                    QVImageLoader::Result result;
                    result.absoluteFilePath = path;
                    return result;
                });
        connect(loader.get(), &QVImageLoader::imageReady, this, [&] { ++deliveries; });
        loader->requestImage("/nonexistent/test.png");
        QTRY_VERIFY_WITH_TIMEOUT(entered->load(), 1000);
        loader.reset();
        gate->release();
        QVERIFY(QvAsync::drain(5000));
        QCoreApplication::processEvents();
        QVERIFY2(!gateTimedOut->load(), "Loader destruction waited for the blocked decoder");
        QCOMPARE(deliveries, 0);
    }
    void testPortableHDR()
    {
        const QString root = QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/portable-hdr/";
        for (const QString &name : { QString("gain-map.jpg"), QString("bayer.dng") }) {
            const auto result = QVCocoaFunctions::readImageWithImageIO(root + name, 128);
            QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
            QVERIFY2(result.hdrImage != nullptr, qPrintable(name));
            QCOMPARE(result.isRaw, name.endsWith("dng"));
            if (name.endsWith("jpg"))
                QVERIFY(result.hdrMetadata.hasAppleGainMap || result.hdrMetadata.hasISOGainMap);
            const auto pixels = QVCocoaFunctions::probeHDRBrightnessImage(result.hdrImage, 8, 1);
            QCOMPARE(pixels.size(), 64 * 64 * 4);
            for (float value : pixels)
                QVERIFY(std::isfinite(value));
        }
    }
    void testShutdownProcess()
    {
        QTemporaryDir dir;
        for (const int delay : { 30, 10000 }) {
            QProcess child;
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("FOVELLE_READ_SHUTDOWN_PROBE", dir.path());
            environment.insert("FOVELLE_READ_SHUTDOWN_DELAY_MS", QString::number(delay));
            child.setProcessEnvironment(environment);
            child.start(QCoreApplication::applicationFilePath(), { });
            QVERIFY(child.waitForFinished(5000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), delay > QvAsync::ShutdownGraceMs ? 75 : 0);
            QSettings settings(dir.filePath("saved.ini"), QSettings::IniFormat);
            QCOMPARE(settings.value("saved").toBool(), true);
        }
    }
};
