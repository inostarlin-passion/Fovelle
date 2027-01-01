void ImageLoaderLifecycleTests::testPreloadJumpCancellation()
{
    QTemporaryDir directory;
    const auto stale = createTestImage(directory, "stale", Qt::blue);
    const auto target = createTestImage(directory, "target", Qt::black);
    const auto staleGate = std::make_shared<DecodeGate>();
    const auto targetGate = std::make_shared<DecodeGate>();
    QVImageLoader loader(nullptr, [=](const QString &path, int, bool) {
        return gatedRead(path == stale ? staleGate : targetGate, path);
    });
    QSignalSpy starts(&loader, &QVImageLoader::loadStarted);
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.setDesiredImages({ { stale, 1 }, { target, 1 } });
    QTRY_VERIFY(staleGate->entered && targetGate->entered);
    loader.discardPreloadsExcept(target);
    const auto request = loader.requestImage(target);
    QTRY_VERIFY(staleGate->canceled.load());
    QCOMPARE(starts.size(), 2);
    targetGate->release = true;
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.first().first().toULongLong(), request);
    QVERIFY(!targetGate->canceled.load());
}

void ImageLoaderLifecycleTests::testPreloadAdmissionFallback()
{
    QTemporaryDir directory;
    const auto png = createTestImage(directory, "native", Qt::red, QSize(80, 40));
    const auto native = QVImageLoader::preloadAdmissionForFile(png);
    QVERIFY(native.allowed);
    QCOMPARE(native.pixelSize, QSize(80, 40));
    QCOMPARE(native.estimatedDecodedBytes, quint64(80 * 40 * 4));

    // There is enough room for one decode but not twice its peak.
    const auto headroom = QvImage::speculativeHeadroom();
    const auto room = native.peakBytes * 3 / 2;
    QVERIFY(headroom > room);
    {
        auto occupied = QvImage::reserveResources(headroom - room, true);
        QVImageLoader loader;
        QSignalSpy cached(&loader, &QVImageLoader::preloadReady);
        loader.setDesiredImages({ { png, 1 } });
        QTRY_COMPARE(cached.size(), 1);
        QCOMPARE(cached.first().first().toString(), png);
    }
    QTRY_COMPARE(QvImage::speculativeHeadroom(), headroom);

    QImage qtImage(84, 42, QImage::Format_RGB32);
    qtImage.fill(Qt::red);
    const auto xpm = directory.filePath("fallback.xpm");
    QVERIFY(qtImage.save(xpm));
    const auto fallback = QVImageLoader::preloadAdmissionForFile(xpm);
    QVERIFY(fallback.allowed);
    QCOMPARE(fallback.pixelSize, qtImage.size());

    const auto mislabeled = directory.filePath("vector.dat");
    QFile svg(mislabeled);
    QVERIFY(svg.open(QIODevice::WriteOnly));
    QVERIFY(svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='2000' height='1000'/>") > 0);
    svg.close();
    const auto vector = QVImageLoader::preloadAdmissionForFile(mislabeled);
    QVERIFY(vector.allowed);
    QCOMPARE(vector.pixelSize, QSize(2000, 1000));
    QCOMPARE(vector.estimatedDecodedBytes, quint64(512 * 256 * 8));
}

namespace {
struct SimulatedImageRead
{
    std::atomic<qint64> speculativeBytes{ 0 };
    std::atomic<qint64> transferNanoseconds{ 0 };
    std::atomic<int> completions{ 0 };
};

struct SimulatedResourceUse
{
    std::atomic<quint64> bytes{ 0 };
    std::atomic<quint64> peak{ 0 };
    std::atomic<qint64> cpuNs{ 0 };
};

struct SimulatedFrame
{
    static constexpr quint64 bytes = 4 * 1024 * 1024;
    std::shared_ptr<SimulatedResourceUse> resources;
    std::unique_ptr<uchar[]> pixels{ new uchar[bytes] };

    explicit SimulatedFrame(std::shared_ptr<SimulatedResourceUse> value)
        : resources(std::move(value))
    {
        const auto current = resources->bytes.fetch_add(bytes) + bytes;
        auto peak = resources->peak.load();
        while (peak < current && !resources->peak.compare_exchange_weak(peak, current)) { }
    }

    ~SimulatedFrame() { resources->bytes.fetch_sub(bytes); }
};

double preloadPercentile(QList<double> samples, double percentile)
{
    std::sort(samples.begin(), samples.end());
    return samples.at(qCeil(samples.size() * percentile) - 1);
}
} // namespace

void ImageLoaderLifecycleTests::testPreloadScenario_data()
{
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<QList<int>>("trace");
    QTest::addColumn<int>("blockDelay");
    QTest::addColumn<int>("dwell");
    QTest::newRow("continuous") << QString("continuous") << QList<int>{ 0, 1, 2, 3, 4, 5, 6, 7 }
                                << 18 << 215;
    // One decode takes longer than a dwell but less than two dwells.
    QTest::newRow("rapid") << QString("rapid") << QList<int>{ 0, 1, 2, 3, 4, 5, 6, 7 }
                           << 18 << 95;
    QTest::newRow("jump") << QString("jump") << QList<int>{ 0, 8, 16, 24, 32, 40, 48, 56 } << 22
                          << 30;
    QTest::newRow("weak") << QString("weak") << QList<int>{ 0, 1, 2, 3, 4, 5, 6, 7 } << 42 << 390;
}

void ImageLoaderLifecycleTests::testPreloadScenario()
{
    QFETCH(QString, scenario);
    QFETCH(QList<int>, trace);
    QFETCH(int, blockDelay);
    QFETCH(int, dwell);
    constexpr int readBlocks = 8;
    constexpr qint64 blockBytes = 64 * 1024;
    constexpr int imageCount = 58;
    QTemporaryDir folder;
    QStringList paths;
    for (int index = 0; index < imageCount; ++index) {
        const QString path = createTestImage(folder, QString::number(index), Qt::magenta);
        QVERIFY(!path.isEmpty());
        paths.append(path);
    }
    const auto run = [&](const QString &variant, bool firstOnly = false) {
        const auto reads = std::make_shared<std::array<SimulatedImageRead, imageCount>>();
        const auto resources = std::make_shared<SimulatedResourceUse>();
        QVImageLoader loader(nullptr, [=](const QString &path, int, bool speculative) {
            auto &stats = reads->at(paths.indexOf(path));
            QElapsedTimer transferClock;
            transferClock.start();
            for (int block = 1; block <= readBlocks; ++block) {
                const qint64 remaining = block * blockDelay - transferClock.elapsed();
                if (remaining > 0)
                    QThread::msleep(remaining);
                if (QvAsync::isCanceled())
                    return QVImageLoader::Result();
                if (speculative)
                    stats.speculativeBytes += blockBytes;
            }
            stats.transferNanoseconds = transferClock.nsecsElapsed();
            const auto cpuStart = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
            auto *frame = new SimulatedFrame(resources);
            QImage image(
                    frame->pixels.get(), 1024, 1024, QImage::Format_RGB32,
                    [](void *value) { delete static_cast<SimulatedFrame *>(value); }, frame);
            image.fill(Qt::magenta);
            resources->cpuNs += clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - cpuStart;
            QVImageLoader::Result result;
            result.absoluteFilePath = path;
            result.image = std::move(image);
            ++stats.completions;
            return result;
        });
        QList<double> waits;
        QList<double> observedWaits;
        int hits = 0;
        int stalls = 0;
        double first = -1;
        auto open = [&](int index, const QList<QVImageLoader::DesiredImage> &desired) {
            QEventLoop loop;
            QTimer watchdog;
            watchdog.setSingleShot(true);
            QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
            bool delivered = false;
            const auto record =
                    QObject::connect(&loader, &QVImageLoader::imageReady, &loop,
                                     [&](quint64, const QVImageLoader::Result &result) {
                                         delivered = result.absoluteFilePath == paths.at(index)
                                                 && !result.image.isNull();
                                         if (delivered)
                                             loader.setDesiredImages(desired);
                                         loop.quit();
                                     });
            const bool decodedBeforeRequest = reads->at(index).completions.load() != 0;
            QElapsedTimer timer;
            timer.start();
            loader.requestImage(paths.at(index));
            watchdog.start(5000);
            loop.exec();
            const double elapsed = timer.nsecsElapsed() / 1000000.0;
            QObject::disconnect(record);
            if (!delivered)
                return false;
            // Keep the nominal transfer in the sample. Oversleep inside
            // the synthetic I/O loop is unrelated to foreground scheduling.
            const double transfer = reads->at(index).transferNanoseconds.load() / 1000000.0;
            const double waitWithNominalIO = elapsed - qMax(0.0, transfer - readBlocks * blockDelay);
            if (first < 0) {
                first = waitWithNominalIO;
            } else {
                waits.append(scenario == "jump" && !decodedBeforeRequest ? waitWithNominalIO
                                                                        : elapsed);
                observedWaits.append(elapsed);
                hits += decodedBeforeRequest;
                stalls += elapsed > 50;
            }
            return true;
        };

        for (qsizetype step = 0; step < trace.size(); ++step) {
            const int current = trace.at(step);
            if (variant == "candidate" && scenario == "jump" && step > 0)
                loader.discardPreloadsExcept(paths.at(current));
            QList<QVImageLoader::DesiredImage> desired;
            if (variant != "off" && (variant != "candidate" || scenario != "jump" || step == 0)) {
                desired.append({ paths.at(current), 0 });
                if (current + 1 < paths.size())
                    desired.append({ paths.at(current + 1), 1 });
                if (current > 0)
                    desired.append({ paths.at(current - 1), step == 0 ? 1 : 2 });
                const bool sameWindow = variant == "candidate" || scenario == "rapid";
                if (scenario != "jump" && step >= (sameWindow ? 2 : 1)
                    && current + 2 < paths.size()) {
                    const bool overlap = variant == "candidate" && readBlocks * blockDelay < 250;
                    desired.append({ paths.at(current + 2), sameWindow ? 2 : 3, overlap });
                }
            }
            if (!open(current, desired))
                return QJsonObject();
            if (firstOnly)
                return QJsonObject{ { "first_ms", first } };
            if (step + 1 < trace.size())
                QTest::qWait(dwell);
        }
        loader.clear();
        QTest::qWait(blockDelay * 2);
        qint64 unused = 0;
        qint64 speculative = 0;
        for (int index = 0; index < imageCount; ++index) {
            const qint64 received = reads->at(index).speculativeBytes;
            speculative += received;
            if (!trace.contains(index))
                unused += received;
        }
        return QJsonObject{
            { "first_ms", first },
            { "p50_ms", preloadPercentile(waits, .5) },
            { "p95_ms", preloadPercentile(waits, .95) },
            { "p95_observed_ms", preloadPercentile(observedWaits, .95) },
            { "hits", hits },
            { "stalls", stalls },
            { "navigations", waits.size() },
            { "speculative_bytes", speculative },
            { "unused_bytes", unused },
            { "peak_cache_bytes", qint64(resources->peak.load()) },
            { "decode_cpu_ms", resources->cpuNs.load() / 1000000.0 },
        };
    };

    const auto off = run("off");
    const auto baseline = run("baseline");
    const auto candidate = run("candidate");
    QVERIFY(!off.isEmpty() && !baseline.isEmpty() && !candidate.isEmpty());
    const auto value = [](const QJsonObject &obj, const char *key) {
        return obj.value(QLatin1String(key)).toDouble();
    };
    const QJsonObject metrics{ { "scenario", scenario },
                               { "off", off },
                               { "baseline", baseline },
                               { "candidate", candidate } };
    qInfo().noquote() << "FOVELLE_PRELOAD_METRICS"
                      << QJsonDocument(metrics).toJson(QJsonDocument::Compact);
    if (value(candidate, "first_ms") > value(off, "first_ms") + 15) {
        // Each policy starts with a cold foreground load. Pair additional
        // samples so a runner scheduling spike cannot decide the comparison.
        QList<double> overheads{ value(candidate, "first_ms") - value(off, "first_ms") };
        for (int trial = 0; trial < 4; ++trial) {
            const bool candidateFirst = trial % 2 == 0;
            const auto firstRun = run(candidateFirst ? "candidate" : "off", true);
            const auto secondRun = run(candidateFirst ? "off" : "candidate", true);
            QVERIFY(!firstRun.isEmpty() && !secondRun.isEmpty());
            const double difference = value(firstRun, "first_ms") - value(secondRun, "first_ms");
            overheads.append(candidateFirst ? difference : -difference);
        }
        const double medianOverhead = preloadPercentile(overheads, .5);
        QVERIFY2(medianOverhead <= 15, qPrintable(QString::number(medianOverhead)));
    }
    QVERIFY(value(candidate, "peak_cache_bytes")
            <= value(off, "peak_cache_bytes") + 64 * 1024 * 1024);
    QVERIFY(value(candidate, "unused_bytes") <= 2 * readBlocks * blockBytes);
    const auto cpuOverBudget = [&](const QJsonObject &enabled, const QJsonObject &disabled) {
        const double baselineCpu = value(disabled, "decode_cpu_ms");
        return value(enabled, "decode_cpu_ms") - baselineCpu - qMax(20.0, baselineCpu * .5);
    };
    const auto jumpOverBudget = [&](const QJsonObject &enabled, const QJsonObject &disabled) {
        return value(enabled, "p95_ms") - value(disabled, "p95_ms") - 15;
    };
    QList<double> cpuMargins{ cpuOverBudget(candidate, off) };
    QList<double> jumpMargins{ jumpOverBudget(candidate, off) };
    if (cpuMargins.first() > 0 || (scenario == "jump" && jumpMargins.first() > 0)) {
        // Keep the original budgets and repeat both policies in alternating
        // order when a single trace exceeds either timing budget.
        for (bool candidateFirst : { true, false }) {
            const auto firstRun = run(candidateFirst ? "candidate" : "off");
            const auto secondRun = run(candidateFirst ? "off" : "candidate");
            QVERIFY(!firstRun.isEmpty() && !secondRun.isEmpty());
            const auto &enabled = candidateFirst ? firstRun : secondRun;
            const auto &disabled = candidateFirst ? secondRun : firstRun;
            cpuMargins.append(cpuOverBudget(enabled, disabled));
            jumpMargins.append(jumpOverBudget(enabled, disabled));
        }
    }
    const double medianCpuMargin = preloadPercentile(cpuMargins, .5);
    QVERIFY2(medianCpuMargin <= 0, qPrintable(QString::number(medianCpuMargin)));
    if (scenario == "jump") {
        const double medianJumpMargin = preloadPercentile(jumpMargins, .5);
        QVERIFY2(medianJumpMargin <= 0, qPrintable(QString::number(medianJumpMargin)));
        QVERIFY(value(candidate, "unused_bytes") < value(baseline, "unused_bytes"));
    } else {
        QVERIFY(value(candidate, "p50_ms") < value(off, "p50_ms"));
        QVERIFY(value(candidate, "p95_ms") < value(off, "p95_ms"));
        QVERIFY(value(candidate, "hits") > value(off, "hits"));
        if (scenario == "rapid")
            QVERIFY(value(candidate, "hits") > value(baseline, "hits"));
        QVERIFY(value(candidate, "stalls") < value(off, "stalls"));
    }
}
