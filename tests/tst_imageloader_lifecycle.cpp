#include "decodetestgate.h"
#include "qvimageloader.h"
#include "testimage.h"

#include <QBuffer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <array>
#include <time.h>
#include <QtEndian>
#include <QSemaphore>
#include <QtTest>

namespace {
QVImageLoader::Result gatedRead(const std::shared_ptr<DecodeGate> &gate, const QString &path)
{
    gate->entered = true;
    while (!gate->release && !QvAsync::isCanceled())
        QThread::msleep(2);
    gate->canceled = QvAsync::isCanceled();
    QFileInfo info(path);
    QVImageLoader::Result result;
    result.absoluteFilePath = path;
    result.fileSize = info.size();
    result.lastModified = info.lastModified();
    return result;
}
} // namespace

class ImageLoaderLifecycleTests : public QObject
{
    Q_OBJECT

private slots:
    void testImageLoaderPriorities();
    void testContinuousLookAhead();
    void testDecodeFootprintStates();
    void testMissingDimensionsAndMpoPages();
    void testPromotesRunningPreload();
    void testLargeJpegPublishesOnlyFullImage();
    void testSharesAcrossWindows();
    void testSlowVersionProbeDoesNotBlockOrDecodeSuperseded();
    void testSubscriberDuringFinalVersionProbeReadsReplacement();
    void testImageLoaderCacheAndAttachment();
    void testImageLoaderRetainedDuringDelivery();
    void testImageLoaderForegroundRequestPreservesCache();
    void testImageLoaderSupersededForegroundDiscarded();
    void testImageLoaderDisabledRetention();
    void testImageLoaderCachedErrorRetry();
    void testImageLoaderDestructionDuringLoad();
    void testLoaderSupersessionCancellation();
    void testLoaderCancellationLifecycle();
    void testLoaderForegroundIsolation();
    void testLoaderPoolBoundAndDrain();
    void testUninterruptibleReadDoesNotBlockLatestRequest();
    void testPreloadJumpCancellation();
    void testPreloadAdmissionFallback();
    void testPreloadScenario_data();
    void testPreloadScenario();
};

void ImageLoaderLifecycleTests::testDecodeFootprintStates()
{
    using ImageDecoding::SizeState;
    QCOMPARE(ImageDecoding::estimate({ }, 8).state, SizeState::Unknown);
    QCOMPARE(ImageDecoding::estimate({ 0, 0 }, 8).state, SizeState::Unknown);
    QCOMPARE(ImageDecoding::estimate({ 0, 20 }, 8).state, SizeState::Invalid);
    QCOMPARE(ImageDecoding::estimate({ INT_MAX, INT_MAX }, 16).state, SizeState::Overflow);
    const auto aligned = ImageDecoding::estimate({ 9, 2 }, 8, 256);
    QCOMPARE(aligned.state, SizeState::Known);
    QCOMPARE(aligned.bytes, quint64(512));
    const auto headroom = QvImage::speculativeHeadroom();
    if (headroom > 4096) {
        auto lease = QvImage::reserveResources(4096, false);
        QVERIFY(lease);
        QCOMPARE(QvImage::speculativeHeadroom(), headroom - 4096);
        lease->resize(1024);
        QCOMPARE(QvImage::speculativeHeadroom(), headroom - 1024);
        lease.reset();
        QCOMPARE(QvImage::speculativeHeadroom(), headroom);
    }
}

void ImageLoaderLifecycleTests::testMissingDimensionsAndMpoPages()
{
    QTemporaryDir directory;
    const auto save = [&](const QString &name, const QByteArray &bytes) {
        QFile file(directory.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()
                ? file.fileName()
                : QString();
    };
    const auto jpeg = [](const QSize &size, const QColor &color) {
        QByteArray data;
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        QImage image(size, QImage::Format_RGB32);
        image.fill(color);
        image.save(&buffer, "JPEG");
        return data;
    };
    auto primary = jpeg({ 25, 11 }, Qt::red);
    const auto secondary = jpeg({ 17, 31 }, Qt::blue);
    QVERIFY(primary.startsWith(QByteArray::fromHex("ffd8")));
    // APP2 MP Index with two complete JPEG codestreams. Offsets are relative
    // to the MP TIFF header, which immediately follows "MPF".
    auto index =
            QByteArray::fromHex("ffe200584d50460049492a0008000000030000b007000400000030313030"
                                "01b00400010000000200000002b00700200000003200000000000000"
                                "0000030000000000000000000000000000000000000000000000000000000000");
    const auto set32 = [&](int offset, quint32 value) {
        qToLittleEndian(value, index.data() + offset);
    };
    set32(62, quint32(primary.size() + index.size()));
    set32(78, quint32(secondary.size()));
    set32(82, quint32(primary.size() + index.size() - 10));
    primary.insert(2, index);
    const auto mpo = save("pair.mpo", primary + secondary);
    const auto xbm = save("mono.xbm", R"(#define mono_width 9
#define mono_height 3
static unsigned char mono_bits[] = {0x55,0x01,0x55,0x01,0x55,0x01};
)");
    const auto xpm = save("palette.xpm", R"(/* XPM */
static char *palette[] = {"4 3 2 1","a c #ff0000","b c #0000ff","abba","baab","bbbb"};
)");
    QVERIFY(!mpo.isEmpty() && !xbm.isEmpty() && !xpm.isEmpty());

    QVImageLoader loader;
    QSignalSpy delivered(&loader, &QVImageLoader::imageReady);
    const QList<std::tuple<QString, int, QSize, int>> cases = { { mpo, -1, { 25, 11 }, 2 },
                                                                { mpo, 1, { 17, 31 }, 2 },
                                                                { xbm, -1, { 9, 3 }, 1 },
                                                                { xpm, -1, { 4, 3 }, 1 } };
    for (const auto &[path, indexNumber, size, count] : cases) {
        const auto admission = QVImageLoader::preloadAdmissionForFile(path, indexNumber);
        QVERIFY2(admission.allowed, qPrintable(admission.reason));
        const auto id = loader.requestImage(path, false, { }, indexNumber);
        QTRY_VERIFY_WITH_TIMEOUT(!delivered.isEmpty(), 5000);
        const auto event = delivered.takeFirst();
        QCOMPARE(event.first().toULongLong(), id);
        const auto result = qvariant_cast<QVImageLoader::Result>(event.at(1));
        QVERIFY2(!result.errorData,
                 qPrintable(result.errorData ? result.errorData->errorString : QString()));
        QCOMPARE(result.dimensions.source, size);
        QCOMPARE(result.dimensions.oriented, size);
        QCOMPARE(result.imageCount, count);
        QCOMPARE(result.imageIndex, qMax(0, indexNumber));
        if (indexNumber == 1)
            QVERIFY(result.image.pixelColor(2, 2).blue() > 200);
    }
}

void ImageLoaderLifecycleTests::testLargeJpegPublishesOnlyFullImage()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("large.jpg");
    const QSize sourceSize(4200, 3300);
    {
        QImage image(sourceSize, QImage::Format_RGB32);
        QVERIFY(!image.isNull());
        image.fill(Qt::red);
        QVERIFY(image.save(path));
    }

    QVImageLoader loader;
    QSignalSpy final(&loader, &QVImageLoader::imageReady);
    const auto request = loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(final.size(), 1, 10000);
    QCOMPARE(final.first().first().toULongLong(), request);
    const auto full = qvariant_cast<QVImageLoader::Result>(final.first().at(1));
    QVERIFY(!full.deferredByBudget && !full.errorData);
    QVERIFY(full.sdrImage);
    QCOMPARE(full.dimensions.decoded, sourceSize);
}

void ImageLoaderLifecycleTests::testContinuousLookAhead()
{
    QTemporaryDir directory;
    const auto next = createTestImage(directory, "next", Qt::red);
    const auto ahead = createTestImage(directory, "ahead", Qt::green);
    const auto behind = createTestImage(directory, "behind", Qt::blue);
    QVERIFY(!next.isEmpty() && !ahead.isEmpty() && !behind.isEmpty());
    auto gate = std::make_shared<DecodeGate>();
    const auto release = qScopeGuard([gate] { gate->release = true; });
    auto aheadReads = std::make_shared<std::atomic<int>>(0);
    auto secondGate = std::make_shared<DecodeGate>();
    const auto releaseSecond = qScopeGuard([secondGate] { secondGate->release = true; });
    QVImageLoader loader(nullptr, [=](const QString &path, int, bool) {
        if (path == ahead) {
            ++*aheadReads;
            return gatedRead(secondGate, path);
        }
        return gatedRead(gate, path);
    });
    QSignalSpy starts(&loader, &QVImageLoader::loadStarted);
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    const QList<QVImageLoader::DesiredImage> demand{ { next, 1 },
                                                     { behind, 2 },
                                                     { ahead, 2, true } };
    loader.setDesiredImages(demand);
    loader.setDesiredImages(demand);
    QTRY_VERIFY(gate->entered && secondGate->entered);
    QCOMPARE(starts.size(), 2);
    QCOMPARE(starts.first().first().toString(), next);
    QCOMPARE(starts.last().first().toString(), ahead);
    QCOMPARE(starts.last().at(1).toInt(), 2);
    const auto id = loader.requestImage(ahead);
    secondGate->release = true;
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.first().first().toULongLong(), id);
    QCOMPARE(aheadReads->load(), 1);
    QCOMPARE(starts.size(), 2);
    gate->release = true;
    QTRY_COMPARE(starts.size(), 3);
    QCOMPARE(starts.last().first().toString(), behind);
}

void ImageLoaderLifecycleTests::testPromotesRunningPreload()
{
    QTemporaryDir directory;
    const auto path = createTestImage(directory, "promoted", Qt::red);
    auto gate = std::make_shared<DecodeGate>();
    const auto release = qScopeGuard([gate] { gate->release = true; });
    auto calls = std::make_shared<std::atomic<int>>(0);
    QVImageLoader loader(nullptr, [gate, calls](const QString &path, int, bool) {
        ++*calls;
        return gatedRead(gate, path);
    });
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.setDesiredImages({ { path, 1 } });
    QTRY_VERIFY(gate->entered.load());
    const auto id = loader.requestImage(path);
    loader.setDesiredImages({ });
    gate->release = true;
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.first().first().toULongLong(), id);
    QCOMPARE(calls->load(), 1);
    QVERIFY(!gate->canceled.load());
}

void ImageLoaderLifecycleTests::testSharesAcrossWindows()
{
    QTemporaryDir directory;
    const auto path = createTestImage(directory, "shared", Qt::blue);
    QVImageLoader first;
    QVImageLoader second;
    QSignalSpy firstStarted(&first, &QVImageLoader::loadStarted);
    QSignalSpy secondStarted(&second, &QVImageLoader::loadStarted);
    QSignalSpy ready(&second, &QVImageLoader::imageReady);
    first.setDesiredImages({ { path, 1 } });
    const auto id = second.requestImage(path);
    first.clear();
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.first().first().toULongLong(), id);
    QCOMPARE(firstStarted.size(), 1);
    QCOMPARE(secondStarted.size(), 0);
}

void ImageLoaderLifecycleTests::testSlowVersionProbeDoesNotBlockOrDecodeSuperseded()
{
    QTemporaryDir directory;
    const auto first = createTestImage(directory, "slow-version", Qt::red);
    const auto second = createTestImage(directory, "next-version", Qt::blue);
    QVERIFY(!first.isEmpty() && !second.isEmpty());
    auto entered = std::make_shared<QSemaphore>();
    auto release = std::make_shared<QSemaphore>();
    auto returned = std::make_shared<QSemaphore>();
    auto firstReads = std::make_shared<std::atomic<int>>(0);
    auto firstProbes = std::make_shared<std::atomic<int>>(0);
    auto ranOnGui = std::make_shared<std::atomic<bool>>(false);
    auto *guiThread = QThread::currentThread();
    const auto unblock = qScopeGuard([release] { release->release(); });

    QVImageLoader loader(
            nullptr,
            [first, firstReads](const QString &path, int, bool) {
                if (path == first)
                    ++*firstReads;
                QVImageLoader::Result result;
                result.absoluteFilePath = path;
                result.image = QImage(path);
                return result;
            },
            [=](const QString &path) {
                if (QThread::currentThread() == guiThread) {
                    *ranOnGui = true;
                } else if (path == first && ++*firstProbes == 1) {
                    entered->release();
                    release->tryAcquire(1, 5000);
                    returned->release();
                }
                return QVImageLoader::fileVersion(path);
            });
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestImage(first);
    QVERIFY(!ranOnGui->load());
    QTRY_COMPARE(entered->available(), 1);
    bool heartbeat = false;
    QTimer::singleShot(0, &loader, [&] { heartbeat = true; });
    QTRY_VERIFY(heartbeat);
    QVERIFY(ready.isEmpty());

    const auto latest = loader.requestImage(second);
    release->release();
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.first().first().toULongLong(), latest);
    const auto result = qvariant_cast<QVImageLoader::Result>(ready.first().last());
    QCOMPARE(result.absoluteFilePath, second);
    QVERIFY(!result.image.isNull());
    QTRY_COMPARE(returned->available(), 1);
    QVERIFY(QvAsync::drain(2000));
    QCOMPARE(firstReads->load(), 0);
    QCOMPARE(firstProbes->load(), 1);
    QVERIFY(!ranOnGui->load());
}

void ImageLoaderLifecycleTests::testSubscriberDuringFinalVersionProbeReadsReplacement()
{
    QTemporaryDir directory;
    const auto path = createTestImage(directory, "replaced", Qt::red);
    QVERIFY(!path.isEmpty());
    const auto original = QVImageLoader::fileVersion(path);
    auto entered = std::make_shared<QSemaphore>();
    auto release = std::make_shared<QSemaphore>();
    auto probes = std::make_shared<std::atomic<int>>(0);
    const auto unblock = qScopeGuard([release] { release->release(); });
    QVImageLoader first(nullptr, { }, [=](const QString &source) {
        const auto version = QVImageLoader::fileVersion(source);
        if (++*probes == 2) {
            entered->release();
            release->tryAcquire(1, 5000);
        }
        return version;
    });
    QVImageLoader second;
    QSignalSpy firstReady(&first, &QVImageLoader::imageReady);
    QSignalSpy secondReady(&second, &QVImageLoader::imageReady);
    first.requestImage(path);
    QTRY_COMPARE(entered->available(), 1);
    QImage replacement(120, 60, QImage::Format_RGB32);
    replacement.fill(Qt::blue);
    QVERIFY(replacement.save(path));
    const auto updated = QVImageLoader::fileVersion(path);
    QVERIFY(updated != original);
    second.requestImage(path);
    QTRY_COMPARE(secondReady.size(), 1);
    QVERIFY(firstReady.isEmpty());
    const auto latest = qvariant_cast<QVImageLoader::Result>(secondReady.first().last());
    QCOMPARE(latest.fileVersionStamp, updated);
    QCOMPARE(latest.image.pixelColor(latest.image.rect().center()), QColor(Qt::blue));

    release->release();
    QTRY_COMPARE(firstReady.size(), 1);
    const auto earlier = qvariant_cast<QVImageLoader::Result>(firstReady.first().last());
    QCOMPARE(earlier.fileVersionStamp, original);
    QCOMPARE(earlier.image.pixelColor(earlier.image.rect().center()), QColor(Qt::red));
}

void ImageLoaderLifecycleTests::testImageLoaderPriorities()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString target = createTestImage(dir, "target", Qt::red);
    const QString adjacentBefore = createTestImage(dir, "adjacent-before", Qt::green);
    const QString adjacentAfter = createTestImage(dir, "adjacent-after", Qt::blue);
    const QString extendedBefore = createTestImage(dir, "extended-before", Qt::cyan);
    const QString extendedAfter = createTestImage(dir, "extended-after", Qt::magenta);
    QVERIFY(!target.isEmpty());
    QVERIFY(!adjacentBefore.isEmpty());
    QVERIFY(!adjacentAfter.isEmpty());
    QVERIFY(!extendedBefore.isEmpty());
    QVERIFY(!extendedAfter.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    QVERIFY(startedSpy.isValid());
    QVERIFY(readySpy.isValid());

    const quint64 requestId = loader.requestImage(target);
    loader.setDesiredImages({ { target, 0 },
                              { adjacentBefore, 1 },
                              { adjacentAfter, 1 },
                              { extendedBefore, 2 },
                              { extendedAfter, 2 } });

    QCOMPARE(startedSpy.size(), 1);
    QCOMPARE(startedSpy.at(0).at(0).toString(), target);
    QCOMPARE(startedSpy.at(0).at(1).toInt(), 0);

    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(readySpy.at(0).at(0).toULongLong(), requestId);
    const auto result = qvariant_cast<QVImageLoader::Result>(readySpy.at(0).at(1));
    QCOMPARE(result.absoluteFilePath, target);
    QVERIFY(!result.image.isNull());

    QTRY_COMPARE_WITH_TIMEOUT(startedSpy.size(), 5, 5000);
    const QList<int> expectedPriorities{ 0, 1, 1, 2, 2 };
    for (int i = 0; i < expectedPriorities.size(); ++i)
        QCOMPARE(startedSpy.at(i).at(1).toInt(), expectedPriorities.at(i));
}

void ImageLoaderLifecycleTests::testImageLoaderCacheAndAttachment()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = createTestImage(dir, "image", Qt::yellow);
    QVERIFY(!path.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    const QList<QVImageLoader::DesiredImage> desiredImages{ { path, 0 } };

    loader.requestImage(path);
    loader.setDesiredImages(desiredImages);
    const quint64 attachedRequestId = loader.requestImage(path);
    QCOMPARE(startedSpy.size(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(readySpy.at(0).at(0).toULongLong(), attachedRequestId);

    loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    QCOMPARE(startedSpy.size(), 1);

    loader.setDesiredImages({ });
    loader.requestImage(path);
    loader.setDesiredImages(desiredImages);
    QCOMPARE(startedSpy.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 3, 5000);
}

void ImageLoaderLifecycleTests::testImageLoaderRetainedDuringDelivery()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = createTestImage(dir, "image", Qt::yellow);
    QVERIFY(!path.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    connect(&loader, &QVImageLoader::imageReady, this,
            [&loader, path](quint64, const QVImageLoader::Result &) {
                loader.setDesiredImages({ { path, 0 } });
            });

    loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);

    loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    QCOMPARE(startedSpy.size(), 1);
}

void ImageLoaderLifecycleTests::testImageLoaderForegroundRequestPreservesCache()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString cachedPath = createTestImage(dir, "cached", Qt::green);
    const QString foregroundPath = createTestImage(dir, "foreground", Qt::blue);
    QVERIFY(!cachedPath.isEmpty());
    QVERIFY(!foregroundPath.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);

    loader.requestImage(cachedPath);
    loader.setDesiredImages({ { cachedPath, 0 } });
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);

    loader.requestImage(foregroundPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    QCOMPARE(startedSpy.size(), 2);

    loader.requestImage(cachedPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 3, 5000);
    QCOMPARE(startedSpy.size(), 2);
}

void ImageLoaderLifecycleTests::testImageLoaderSupersededForegroundDiscarded()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = createTestImage(dir, "first", Qt::red);
    const QString secondPath = createTestImage(dir, "second", Qt::blue);
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!secondPath.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);

    loader.requestImage(firstPath);
    const quint64 secondRequestId = loader.requestImage(secondPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(readySpy.at(0).at(0).toULongLong(), secondRequestId);

    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    loader.requestImage(firstPath);
    QCOMPARE(startedSpy.size(), 3);
}

void ImageLoaderLifecycleTests::testImageLoaderDisabledRetention()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = createTestImage(dir, "image", Qt::black);
    QVERIFY(!path.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);

    loader.requestImage(path);
    loader.setDesiredImages({ });
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(startedSpy.size(), 1);

    loader.requestImage(path);
    loader.setDesiredImages({ });
    QCOMPARE(startedSpy.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
}

void ImageLoaderLifecycleTests::testImageLoaderCachedErrorRetry()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = dir.filePath("invalid.png");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not an image"), 12);
    file.close();

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    const QList<QVImageLoader::DesiredImage> desiredImages{ { path, 0 } };

    loader.requestImage(path);
    loader.setDesiredImages(desiredImages);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    const auto firstResult = qvariant_cast<QVImageLoader::Result>(readySpy.at(0).at(1));
    QVERIFY(firstResult.errorData.has_value());

    loader.requestImage(path);
    QCOMPARE(startedSpy.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    const auto secondResult = qvariant_cast<QVImageLoader::Result>(readySpy.at(1).at(1));
    QVERIFY(secondResult.errorData.has_value());
}

void ImageLoaderLifecycleTests::testImageLoaderDestructionDuringLoad()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString target = createTestImage(dir, "target", Qt::red);
    const QString queuedPreload = createTestImage(dir, "queued-preload", Qt::blue);
    QVERIFY(!target.isEmpty());
    QVERIFY(!queuedPreload.isEmpty());

    QStringList startedPaths;
    auto *loader = new QVImageLoader;
    connect(loader, &QVImageLoader::loadStarted, this,
            [&startedPaths](const QString &path, int) { startedPaths.append(path); });

    loader->requestImage(target);
    loader->setDesiredImages({ { target, 0 }, { queuedPreload, 1 } });
    QCOMPARE(startedPaths, QStringList{ target });

    delete loader;
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();

    QCOMPARE(startedPaths, QStringList{ target });
}

void ImageLoaderLifecycleTests::testLoaderSupersessionCancellation()
{
    QTemporaryDir dir;
    auto gate = std::make_shared<DecodeGate>();
    const auto cleanup = qScopeGuard([gate] {
        gate->release = true;
        QvAsync::drain(3000);
    });
    QVImageLoader loader(nullptr, [gate](const QString &path, int, bool) {
        if (path.endsWith("old"))
            return gatedRead(gate, path);
        QFileInfo info(path);
        QVImageLoader::Result r;
        r.absoluteFilePath = path;
        r.fileSize = info.size();
        r.lastModified = info.lastModified();
        return r;
    });
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestImage(dir.filePath("old"));
    QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(), 1000);
    const auto latest = loader.requestImage(dir.filePath("latest"));
    QTRY_VERIFY_WITH_TIMEOUT(gate->canceled.load(), 1000);
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 1000);
    QCOMPARE(ready.first().first().toULongLong(), latest);
    QCoreApplication::processEvents();
    QCOMPARE(ready.size(), 1);
}

void ImageLoaderLifecycleTests::testLoaderCancellationLifecycle()
{
    QTemporaryDir dir;
    for (int mode = 0; mode < 3; ++mode) {
        auto gate = std::make_shared<DecodeGate>();
        auto calls = std::make_shared<std::atomic<int>>(0);
        const auto cleanup = qScopeGuard([gate] {
            gate->release = true;
            QvAsync::drain(3000);
        });
        const QString path = dir.filePath(QString::number(mode));
        QVImageLoader loader(nullptr, [gate, calls, path](const QString &p, int, bool) {
            if (p == path && calls->fetch_add(1) == 0)
                return gatedRead(gate, p);
            QFileInfo info(p);
            QVImageLoader::Result r;
            r.absoluteFilePath = p;
            r.fileSize = info.size();
            r.lastModified = info.lastModified();
            return r;
        });
        QSignalSpy ready(&loader, &QVImageLoader::imageReady);
        if (mode == 0)
            loader.requestImage(path);
        else
            loader.setDesiredImages({ { path, 1 } });
        QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(), 1000);
        if (mode == 0)
            loader.clear();
        else if (mode == 1)
            loader.setDesiredImages({ });
        else {
            loader.requestImage(dir.filePath("other"));
            QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 1000);
            QVERIFY(!gate->canceled);
            gate->release = true;
            QVERIFY(QvAsync::drain(3000));
            continue;
        }
        QTRY_VERIFY_WITH_TIMEOUT(gate->canceled.load(), 1000);
        QCOMPARE(ready.size(), 0);
        const auto id = loader.requestImage(path);
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 1000);
        QCOMPARE(ready.first().first().toULongLong(), id);
    }
}

void ImageLoaderLifecycleTests::testLoaderForegroundIsolation()
{
    auto gate = std::make_shared<QSemaphore>();
    auto entered = std::make_shared<std::atomic<int>>(0);
    const auto cleanup = qScopeGuard([gate] {
        gate->release(4);
        QvAsync::drain(3000);
    });
    for (int i = 0; i < 4; ++i)
        QvAsync::schedule([gate, entered] {
            ++*entered;
            gate->acquire();
        });
    QTRY_COMPARE_WITH_TIMEOUT(entered->load(), 4, 1000);
    QTemporaryDir dir;
    const QString path = createTestImage(dir, "isolated", Qt::red);
    QVERIFY(!path.isEmpty());
    auto obsoleteCalls = std::make_shared<std::atomic<int>>(0);
    QVImageLoader obsolete(nullptr, [obsoleteCalls](const QString &, int, bool) {
        ++*obsoleteCalls;
        return QVImageLoader::Result{ };
    });
    obsolete.setDesiredImages({ { dir.filePath("obsolete"), 1 } });
    obsolete.setDesiredImages({ });
    QVImageLoader loader;
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.setDesiredImages({ { path, 1 } });
    loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 1000);
    gate->release(4);
    QVERIFY(QvAsync::drain(3000));
    QCOMPARE(obsoleteCalls->load(), 0);
    QCoreApplication::processEvents();
    loader.requestImage(path, true);
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 1000);
}

void ImageLoaderLifecycleTests::testLoaderPoolBoundAndDrain()
{
    auto gate = std::make_shared<QSemaphore>();
    auto entered = std::make_shared<std::atomic<int>>(0);
    auto queuedCalls = std::make_shared<std::atomic<int>>(0);
    const auto cleanup = qScopeGuard([gate] {
        gate->release(2);
        QvAsync::drain(3000);
    });
    for (int i = 0; i < 2; ++i)
        QvAsync::schedule(
                [gate, entered] {
                    ++*entered;
                    gate->acquire();
                },
                0, QvAsync::Lane::Foreground);
    QTRY_COMPARE_WITH_TIMEOUT(entered->load(), 2, 1000);
    QvAsync::schedule([queuedCalls] { ++*queuedCalls; }, 0, QvAsync::Lane::Foreground);
    QTest::qWait(100);
    QCOMPARE(queuedCalls->load(), 0);
    const bool complete = QvAsync::drain(100);
    QVERIFY(!complete);
    gate->release(2);
    QVERIFY(QvAsync::drain(3000));
    QCOMPARE(queuedCalls->load(), 0);
    QVERIFY(!QvAsync::isCanceled());
    auto delivered = std::make_shared<std::atomic<int>>(0);
    for (auto lane : { QvAsync::Lane::Shared, QvAsync::Lane::Foreground })
        QvAsync::run(
                *this, [] { return 1; }, [delivered](int value) { *delivered += value; }, 0, lane);
    QTRY_COMPARE_WITH_TIMEOUT(delivered->load(), 2, 1000);
}

void ImageLoaderLifecycleTests::testUninterruptibleReadDoesNotBlockLatestRequest()
{
    auto started = std::make_shared<QSemaphore>();
    auto release = std::make_shared<QSemaphore>();
    const auto unblock = qScopeGuard([release] { release->release(); });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString slow = createTestImage(dir, "slow", Qt::red);
    const QString latest = createTestImage(dir, "latest", Qt::blue);
    QVERIFY(!slow.isEmpty() && !latest.isEmpty());

    QVImageLoader loader(nullptr, [=](const QString &path, int, bool) {
        if (path == slow) {
            started->release();
            release->tryAcquire(1, 4000);
        }
        QVImageLoader::Result result;
        result.absoluteFilePath = path;
        result.image = QImage(path);
        return result;
    });
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestImage(slow);
    QVERIFY(started->tryAcquire(1, 2000));
    quint64 newest = 0;
    for (int i = 0; i != 20; ++i)
        newest = loader.requestImage(i == 19 ? latest : dir.filePath(QString::number(i)));
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 2000);
    QCOMPARE(ready.first().first().toULongLong(), newest);
    QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.first().at(1)).image.pixelColor(0, 0),
             QColor(Qt::blue));
    release->release();
    QVERIFY(QvAsync::drain(2000));
    QCoreApplication::processEvents();
    QCOMPARE(ready.size(), 1);
}

#include "preload_performance_acceptance.inc"

QTEST_GUILESS_MAIN(ImageLoaderLifecycleTests)
#include "tst_imageloader_lifecycle.moc"
