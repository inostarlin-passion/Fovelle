// Fixed-pixel production QPainter measurements. CPU paint time is not a claim
// about physical presentation FPS or the operating system's event scheduling.
static QString writePerformanceVector(const QTemporaryDir &directory, bool eps)
{
    const QString path = directory.filePath(eps ? "motion.eps" : "motion.svg");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return { };
    QByteArray data = eps
            ? QByteArray("%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 2400 1600\n")
            : QByteArray("<svg xmlns='http://www.w3.org/2000/svg' width='2400' height='1600'>");
    for (int i = 0; i < 160; ++i) {
        const int x = i * 137 % 2300, y = i * 89 % 1500;
        if (eps)
            data += QByteArray::number((i % 7 + 1) / 8.0) + " 0.2 0.7 setrgbcolor "
                    + QByteArray::number(x) + ' ' + QByteArray::number(y) + " 100 100 rectfill\n";
        else
            data += "<rect x='" + QByteArray::number(x) + "' y='" + QByteArray::number(y)
                    + "' width='100' height='100' fill='#ce408a' fill-opacity='0.8'/>";
    }
    data += eps ? "showpage\n%%EOF\n" : "</svg>";
    return file.write(data) == data.size() ? path : QString();
}
static Qv::VectorImageData performanceVectorFixture(QTemporaryDir &directory, bool eps)
{
    const auto path = writePerformanceVector(directory, eps);
    if (path.isEmpty())
        return { };
    const auto result = loadImage(path);
    return result && !result->errorData ? result->vectorImage : Qv::VectorImageData{ };
}
static double vectorPercentile(QVector<double> samples, double percentile)
{
    std::sort(samples.begin(), samples.end());
    return samples[qBound<int>(0, int(std::ceil(percentile * samples.size())) - 1,
                               int(samples.size()) - 1)];
}
struct VectorPaintTiming
{
    double cpuMs;
    double wallMs;
};
template <typename Operation>
static std::optional<VectorPaintTiming> measureVectorPaint(Operation operation)
{
    QElapsedTimer wall;
    wall.start();
    const auto cpuStart = currentThreadCpuTimeNanoseconds();
    if (!cpuStart)
        return std::nullopt;
    operation();
    const auto cpuEnd = currentThreadCpuTimeNanoseconds();
    const double wallMs = wall.nsecsElapsed() / 1e6;
    if (!cpuEnd || *cpuEnd < *cpuStart)
        return std::nullopt;
    return VectorPaintTiming{ (*cpuEnd - *cpuStart) / 1e6, wallMs };
}
static double vectorPaintBudget(const QVector<double> &reference)
{
    return qMax(16.67, 4 * vectorPercentile(reference, .95));
}
void ImageLoaderTests::testVectorPaintTimingClockIsolation()
{
    QVERIFY(currentThreadCpuTimeNanoseconds().has_value());
    QVector<double> sleepCpu, sleepWall, busyCpu;
    for (int i = 0; i < 5; ++i) {
        const auto sleeping = measureVectorPaint([] { QThread::msleep(40); });
        QVERIFY(sleeping.has_value());
        sleepCpu.append(sleeping->cpuMs);
        sleepWall.append(sleeping->wallMs);
        bool validClock = true;
        const auto busy = measureVectorPaint([&] {
            const auto start = currentThreadCpuTimeNanoseconds();
            if (!start) {
                validClock = false;
                return;
            }
            while (true) {
                const auto now = currentThreadCpuTimeNanoseconds();
                if (!now) {
                    validClock = false;
                    return;
                }
                if (*now - *start >= 30000000)
                    return;
            }
        });
        QVERIFY(validClock);
        QVERIFY(busy.has_value());
        busyCpu.append(busy->cpuMs);
    }
    const double budget = vectorPaintBudget({ 4.0, 4.0, 4.0, 4.0, 4.0 });
    qInfo() << "VECTOR_CLOCK_ISOLATION sleep_cpu_p95_ms=" << vectorPercentile(sleepCpu, .95)
            << "sleep_wall_p95_ms=" << vectorPercentile(sleepWall, .95)
            << "busy_cpu_p95_ms=" << vectorPercentile(busyCpu, .95) << "budget_ms=" << budget;
    QVERIFY(vectorPercentile(sleepWall, .95) > budget);
    QVERIFY2(vectorPercentile(sleepCpu, .95) <= budget, "Suspended time counted as paint CPU");
    QVERIFY(vectorPercentile(busyCpu, .95) >= 30.0);
    QVERIFY2(vectorPercentile(busyCpu, .95) > budget, "Real CPU regression was not detected");
}
void ImageLoaderTests::testVectorPresentationFrameBudget_data()
{
    QTest::addColumn<bool>("eps");
    QTest::addColumn<int>("pixelScale");
    QTest::newRow("svg-1x") << false << 1;
    QTest::newRow("eps-1x") << true << 1;
    QTest::newRow("svg-2x") << false << 2;
    QTest::newRow("eps-2x") << true << 2;
}
void ImageLoaderTests::testVectorPresentationFrameBudget()
{
    QFETCH(bool, eps);
    QFETCH(int, pixelScale);
    QTemporaryDir directory;
    const auto vector = performanceVectorFixture(directory, eps);
    QVERIFY(vector.isValid());
    const bool originalQuit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([&] { qvApp->setQuitOnLastWindowClosed(originalQuit); });
    QWidget host;
    host.resize(320, 240);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QVGraphicsImageItem item;
    QVERIFY(item.setVectorImage(vector));
    item.setVectorBackgroundBrush(Qt::black);
    item.setVectorInteractionActive(true);
    QImage canvas(1920 * pixelScale, 1200 * pixelScale, QImage::Format_ARGB32_Premultiplied);
    QStyleOptionGraphicsItem option;
    QVector<double> cold, warm, reference, wallCold, wallWarm, wallReference;
    bool warmQueriesStable = true;
    bool timingValid = true;
    const auto paint = [&](double scale, double x, double y, QVector<double> &wallSamples) {
        option.exposedRect = QRectF(x, y, canvas.width() / scale, canvas.height() / scale);
        QPainter painter(&canvas);
        painter.scale(scale, scale);
        painter.translate(-x, -y);
        const auto sample = measureVectorPaint([&] { item.paint(&painter, &option, &host); });
        if (!sample) {
            timingValid = false;
            return 0.0;
        }
        wallSamples.append(sample->wallMs);
        return sample->cpuMs;
    };
    for (int step = 0; step < 12; ++step) {
        const double scale = (1.0 + .0625 * step) * pixelScale;
        const double x = 120 + (step % 3) * 30, y = 130;
        const quint64 before = item.vectorTileGenerationCount();
        cold.append(paint(scale, x, y, wallCold));
        QElapsedTimer deadline;
        deadline.start();
        while (item.vectorTileGenerationCount() == before && deadline.elapsed() < 5000) {
            QTest::qWait(1);
            if (!item.vectorRequestDepth() && item.vectorTileGenerationCount() == before)
                cold.append(paint(scale, x, y, wallCold));
        }
        QVERIFY(item.vectorTileGenerationCount() > before);
        cold.append(paint(scale, x, y, wallCold));
        const auto queries = item.vectorProfileQueries();
        for (int frame = 0; frame < 8; ++frame)
            warm.append(paint(scale, x + frame * 3.0 / scale, y, wallWarm));
        warmQueriesStable = warmQueriesStable && queries == item.vectorProfileQueries();
    }
    QImage fast(canvas.size(), QImage::Format_ARGB32_Premultiplied);
    fast.fill(QColor(30, 80, 120, 200));
    for (int frame = 0; frame < 40; ++frame) {
        QPainter painter(&canvas);
        const auto sample = measureVectorPaint([&] { painter.drawImage(QPoint(), fast); });
        QVERIFY2(sample.has_value(), "Thread CPU clock unavailable for reference paint");
        reference.append(sample->cpuMs);
        wallReference.append(sample->wallMs);
    }
    QVERIFY2(timingValid, "Thread CPU clock unavailable for vector paint");
    QVERIFY(!cold.isEmpty() && !warm.isEmpty() && !reference.isEmpty());
    const QVector<double> all = cold + warm;
    const QVector<double> wallAll = wallCold + wallWarm;
    const double p95 = vectorPercentile(all, .95);
    const QJsonObject metrics{
        { "clock", "thread_cpu" },
        { "budget_ms", vectorPaintBudget(reference) },
        { "cold_samples", cold.size() },
        { "warm_samples", warm.size() },
        { "wall_cold_p95_ms", vectorPercentile(wallCold, .95) },
        { "wall_warm_p50_ms", vectorPercentile(wallWarm, .5) },
        { "wall_paint_p95_ms", vectorPercentile(wallAll, .95) },
        { "wall_max_ms", *std::max_element(wallAll.begin(), wallAll.end()) },
        { "wall_reference_p95_ms", vectorPercentile(wallReference, .95) },
        { "format", eps ? "eps" : "svg" },
        { "pixel_scale", pixelScale },
        { "pixels", canvas.width() * canvas.height() },
        { "cold_p50_ms", vectorPercentile(cold, .5) },
        { "cold_p95_ms", vectorPercentile(cold, .95) },
        { "warm_p50_ms", vectorPercentile(warm, .5) },
        { "paint_p95_ms", p95 },
        { "max_ms", *std::max_element(all.begin(), all.end()) },
        { "reference_p95_ms", vectorPercentile(reference, .95) },
        { "gui_conversions", double(item.vectorGuiColorConversions()) },
        { "worker_conversions", double(item.vectorWorkerColorConversions()) },
        { "retained_raster_bytes", double(item.vectorRetainedRasterBytes()) },
        { "profile_queries", double(item.vectorProfileQueries()) },
        { "display_format", int(item.vectorDisplayFormat()) }
    };
    qInfo().noquote() << "VECTOR_FRAME_BUDGET"
                      << QJsonDocument(metrics).toJson(QJsonDocument::Compact);
    const QString evidence = qEnvironmentVariable("FOVELLE_VECTOR_PERF_EVIDENCE");
    if (!evidence.isEmpty()) {
        QDir().mkpath(evidence);
        QFile file(evidence + QString("/%1-%2x.json").arg(eps ? "eps" : "svg").arg(pixelScale));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(metrics).toJson());
    }
    QCOMPARE(item.vectorGuiColorConversions(), quint64(0));
    QVERIFY(warmQueriesStable);
    QVERIFY(item.vectorWorkerColorConversions() > 0);
    QCOMPARE(item.vectorDisplayFormat(), QImage::Format_ARGB32_Premultiplied);
    const double budget = vectorPaintBudget(reference);
    QVERIFY2(p95 <= budget, "GUI paint CPU exceeds frame budget");
    QVERIFY2(vectorPercentile(cold, .95) <= budget, "First tile paint CPU exceeds frame budget");
}

void ImageLoaderTests::testEpsPanPixelGrid_data()
{
    QTest::addColumn<QString>("location");
    QTest::newRow("interior") << QStringLiteral("interior");
    QTest::newRow("page-edge") << QStringLiteral("edge");
    QTest::newRow("rotated") << QStringLiteral("rotated");
}

static void verifyVectorPanPixelGrid(const Qv::VectorImageData &vector, const QString &location)
{
    QVGraphicsImageItem item;
    QVERIFY(item.setVectorImage(vector));
    item.setVectorBackgroundBrush(Qt::green);
    constexpr qreal Zoom = 43.9453125;
    constexpr qreal DeviceScale = 2 * Zoom;
    const bool pageEdge = location == "edge";
    const bool rotated = location == "rotated";
    const QPointF anchor = pageEdge ? QPointF(118, 38) : QPointF(48, 20);
    const QPointF deviceAnchor(360.25, 270.75);
    QImage canvas(720, 540, QImage::Format_ARGB32_Premultiplied);
    canvas.setDevicePixelRatio(2);
    QTransform deviceTransform;
    const auto paint = [&](int shift) {
        canvas.fill(Qt::magenta);
        QPainter painter(&canvas);
        painter.translate((deviceAnchor.x() + shift) / 2, deviceAnchor.y() / 2);
        painter.scale(Zoom, Zoom);
        if (rotated)
            painter.rotate(90);
        painter.translate(-anchor.x(), -anchor.y());
        deviceTransform = painter.deviceTransform();
        QStyleOptionGraphicsItem option;
        option.exposedRect = deviceTransform.inverted().mapRect(QRectF(QPointF(), canvas.size()));
        item.paint(&painter, &option);
    };
    paint(0);
    QTRY_VERIFY_WITH_TIMEOUT(item.vectorTileGenerationCount() > 0, 5000);
    paint(0);
    if (!rotated) {
        const QRectF source = item.lastVectorSourceRect();
        const QRectF device = deviceTransform.mapRect(source);
        QVERIFY(qAbs(source.width() * DeviceScale - item.lastVectorRasterSize().width()) < 1e-6);
        QVERIFY(qAbs(source.height() * DeviceScale - item.lastVectorRasterSize().height()) < 1e-6);
        QVERIFY(qAbs(device.left() - qRound(device.left())) < 1e-6);
        QVERIFY(qAbs(device.top() - qRound(device.top())) < 1e-6);
        if (pageEdge) {
            QVERIFY(source.right() >= 120 && (source.right() - 120) * DeviceScale < 1);
            QVERIFY(source.bottom() >= 40 && (source.bottom() - 40) * DeviceScale < 1);
        }
    }
    const quint64 generation = item.vectorTileGenerationCount();
    paint(-12);
    QCOMPARE(item.vectorRequestDepth(), 0);
    QCOMPARE(item.vectorTileGenerationCount(), generation);
    const QPointF artwork(49, 20);
    if (!pageEdge)
        QCOMPARE(canvas.pixelColor(deviceTransform.map(artwork).toPoint()), QColor(Qt::white));
    const QPointF clear = pageEdge ? QPointF(119, 39) : QPointF(47, 19);
    QCOMPARE(canvas.pixelColor(deviceTransform.map(clear).toPoint()), QColor(Qt::green));
    if (pageEdge) {
        QCOMPARE(canvas.pixelColor(deviceTransform.map(QPointF(121, 39)).toPoint()),
                 QColor(Qt::magenta));
        if (vector.format == Qv::VectorImageFormat::Svg) {
            const QPointF edge = deviceTransform.map(QPointF(120, 39));
            // The outward-aligned tile includes a pixel centered past the page.
            // Out-of-viewBox artwork must not color that extra pixel.
            const int outside = qCeil(edge.x()) - 1;
            QVERIFY(outside + 0.5 > edge.x());
            QCOMPARE(canvas.pixelColor(outside, qRound(edge.y())), QColor(Qt::magenta));
        }
    }
}

void ImageLoaderTests::testEpsPanPixelGrid()
{
    QFETCH(QString, location);
    QTemporaryDir directory;
    const auto loaded = loadImage(createTransparentEPSVectorImage(directory, "pixel-grid"));
    QVERIFY(loaded && loaded->vectorImage.format == Qv::VectorImageFormat::Pdf);
    verifyVectorPanPixelGrid(loaded->vectorImage, location);
}

void ImageLoaderTests::testSvgPanPixelGrid_data()
{
    QTest::addColumn<QString>("location");
    QTest::newRow("without-viewbox") << QStringLiteral("interior");
    QTest::newRow("offset-viewbox-page-edge") << QStringLiteral("edge");
    QTest::newRow("offset-viewbox-rotated") << QStringLiteral("rotated");
}

void ImageLoaderTests::testSvgPanPixelGrid()
{
    QFETCH(QString, location);
    Qv::VectorImageData vector;
    vector.format = Qv::VectorImageFormat::Svg;
    vector.logicalSize = QSizeF(120, 40);
    vector.colorSpace = QColorSpace::SRgb;
    vector.encodedData = location == "interior"
            ? QByteArray("<svg xmlns='http://www.w3.org/2000/svg' width='120' height='40'>"
                         "<rect x='48' y='12' width='24' height='16' fill='white'/></svg>")
            : QByteArray("<svg xmlns='http://www.w3.org/2000/svg' width='120' height='40' "
                         "viewBox='10 20 240 80'>"
                         "<rect x='106' y='44' width='48' height='32' fill='white'/>"
                         "<rect x='250' y='90' width='12' height='10' fill='blue'/></svg>");
    verifyVectorPanPixelGrid(vector, location);
}

static void verifyPartialVectorTile(const QString &path, Qv::VectorImageFormat format)
{
    const auto loaded = loadImage(path);
    QVERIFY(loaded && loaded->vectorImage.format == format);
    QVGraphicsImageItem item;
    QPixmap preview(120, 40);
    preview.fill(Qt::magenta);
    item.setPixmap(preview);
    QVERIFY(item.setVectorImage(loaded->vectorImage));
    item.setVectorBackgroundBrush(Qt::green);
    QImage canvas(800, 320, QImage::Format_ARGB32_Premultiplied);
    const auto paint = [&](qreal x) {
        canvas.fill(Qt::red);
        QPainter painter(&canvas);
        painter.scale(20, 20);
        painter.translate(-x, -12);
        QStyleOptionGraphicsItem option;
        option.exposedRect = QRectF(x, 12, 40, 16);
        item.paint(&painter, &option);
    };
    paint(5);
    QTRY_VERIFY_WITH_TIMEOUT(item.vectorTileGenerationCount() > 0, 5000);
    paint(5);
    QVERIFY(item.lastVectorSourceRect().right() > 50);
    item.setVectorInteractionActive(true);
    paint(35);
    QCOMPARE(item.vectorTileGenerationCount(), quint64(1));
    QCOMPARE(item.vectorRequestDepth(), 1);
    QCOMPARE(canvas.pixelColor(20, 160), QColor(Qt::green));
    QCOMPARE(canvas.pixelColor(280, 160), QColor(Qt::white));
    QCOMPARE(canvas.pixelColor(780, 160), QColor(Qt::magenta));
    QCOMPARE(item.vectorGuiColorConversions(), quint64(0));

    // The missed strip becomes exact when the worker publishes its tile.
    item.setVectorInteractionActive(false);
    QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(2), 5000);
    paint(35);
    QCOMPARE(canvas.pixelColor(780, 160), QColor(Qt::green));
    QCOMPARE(item.vectorGuiColorConversions(), quint64(0));
}

void ImageLoaderTests::testEpsPanPartialTile()
{
    QTemporaryDir directory;
    verifyPartialVectorTile(createTransparentEPSVectorImage(directory, "partial-tile"),
                            Qv::VectorImageFormat::Pdf);
}

void ImageLoaderTests::testEpsPanTileReuse()
{
    QTemporaryDir directory;
    const auto loaded = loadImage(createTransparentEPSVectorImage(directory, "tile-reuse"));
    QVERIFY(loaded && loaded->vectorImage.format == Qv::VectorImageFormat::Pdf);
    const auto paint = [](QVGraphicsImageItem &item, QPointF origin) {
        QImage canvas(1600, 1040, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::magenta);
        QPainter painter(&canvas);
        painter.translate(-origin);
        painter.scale(48, 48);
        QStyleOptionGraphicsItem option;
        option.exposedRect = painter.deviceTransform().inverted().mapRect(QRectF(canvas.rect()));
        item.paint(&painter, &option);
        painter.end();
        return canvas;
    };
    // Cross both tile edges. Compare the old and new parts (including the
    // joins) against a separately rendered full tile on two backgrounds.
    const QPointF start(35 * 48, 120);
    for (const qreal shift : { 180., 180.5 }) {
        const auto end = start + QPointF(shift, 180);
        QVGraphicsImageItem panned, fresh;
        for (auto *item : { &panned, &fresh }) {
            QVERIFY(item->setVectorImage(loaded->vectorImage));
            item->setVectorBackgroundBrush(Qt::green);
            paint(*item, item == &fresh ? end : start);
            QTRY_COMPARE_WITH_TIMEOUT(item->vectorTileGenerationCount(), quint64(1), 5000);
        }
        panned.setVectorInteractionActive(true);
        paint(panned, end);
        QTRY_COMPARE_WITH_TIMEOUT(panned.vectorTileGenerationCount(), quint64(2), 5000);
        QCOMPARE(panned.lastTileReusedPixels(), shift == 180.);
        panned.setVectorInteractionActive(false);
        for (auto color : { Qt::green, Qt::blue }) {
            fresh.setVectorBackgroundBrush(color);
            panned.setVectorBackgroundBrush(color);
            const auto expected = paint(fresh, end);
            QCOMPARE(expected.pixelColor(500, 500), QColor(Qt::white));
            QCOMPARE(expected.pixelColor(10, 10), QColor(color));
            QCOMPARE(paint(panned, end), expected);
        }
        QCOMPARE(panned.vectorGuiColorConversions(), quint64(0));
    }
}

void ImageLoaderTests::testSvgPanPartialTile()
{
    QTemporaryDir directory;
    verifyPartialVectorTile(createTransparentSVGVectorImage(directory, "partial-tile"),
                            Qv::VectorImageFormat::Svg);
}

void ImageLoaderTests::testEpsPanPaintBudget()
{
    QTemporaryDir directory;
    const QString sample = qEnvironmentVariable("FOVELLE_EPS_SAMPLE");
    const auto loaded = loadImage(
            sample.isEmpty() ? createTransparentEPSVectorImage(directory, "pan-budget") : sample);
    QVERIFY(loaded && loaded->vectorImage.format == Qv::VectorImageFormat::Pdf);
    QVERIFY(!loaded->image.isNull());
    QVGraphicsImageItem item;
    item.setPixmap(QPixmap::fromImage(loaded->image));
    QVERIFY(item.setVectorImage(loaded->vectorImage));
    item.setVectorBackgroundBrush(Qt::black);
    QImage canvas(3422, 2134, QImage::Format_ARGB32_Premultiplied);
    canvas.setDevicePixelRatio(2);
    constexpr qreal Zoom = 43.9453125;
    const auto paint = [&](int pan) {
        QPainter painter(&canvas);
        painter.translate(-1700 - pan, -205);
        painter.scale(Zoom, Zoom);
        QStyleOptionGraphicsItem option;
        option.exposedRect =
                painter.deviceTransform().inverted().mapRect(QRectF(QPointF(), canvas.size()));
        return measureVectorPaint([&] { item.paint(&painter, &option); });
    };
    QVERIFY(paint(0).has_value());
    QTRY_VERIFY_WITH_TIMEOUT(item.vectorTileGenerationCount() > 0, 5000);
    QVERIFY(paint(0).has_value());
    const qreal startingRight = item.lastVectorSourceRect().right();
    QVERIFY(startingRight > (1700 + 1711 + 60) / Zoom);
    QVERIFY(startingRight < (1700 + 1711 + 80) / Zoom);

    QImage reference(canvas.size(), QImage::Format_RGB32);
    reference.setDevicePixelRatio(2);
    reference.fill(Qt::gray);
    QVector<double> cached, partial, raster;
    item.setVectorInteractionActive(true);
    // Suppress publication of replacement tiles during this measured sequence
    // so both the hot cache and the cross-boundary frames are always exercised.
    for (int step = 0; step < 36; ++step) {
        const auto warm = paint(step);
        const auto crossing = paint(90 + 4 * step);
        QPainter painter(&canvas);
        const auto baseline = measureVectorPaint([&] { painter.drawImage(QPoint(), reference); });
        QVERIFY(warm && crossing && baseline);
        cached.append(warm->cpuMs);
        partial.append(crossing->cpuMs);
        raster.append(baseline->cpuMs);
    }
    const double cachedP95 = vectorPercentile(cached, .95);
    const double partialP95 = vectorPercentile(partial, .95);
    const double rasterP95 = vectorPercentile(raster, .95);
    const double budget = qMax(1000.0 / 120, 4 * rasterP95);
    qInfo() << "EPS_PAN_CPU_P95 cached_ms=" << cachedP95 << "partial_ms=" << partialP95
            << "raster_ms=" << rasterP95 << "budget_ms=" << budget;
    QVERIFY(cachedP95 <= budget);
    QVERIFY(partialP95 <= budget);
}

void ImageLoaderTests::testSvgPanOpaqueTile_data()
{
    QTest::addColumn<qreal>("opacity");
    QTest::addColumn<int>("artworkAlpha");
    QTest::newRow("fully-opaque") << qreal(1.0) << 255;
    QTest::newRow("translucent-painter") << qreal(0.5) << 255;
    QTest::newRow("translucent-tile") << qreal(1.0) << 128;
    QTest::newRow("translucent-tile-and-painter") << qreal(0.5) << 128;
}

void ImageLoaderTests::testSvgPanOpaqueTile()
{
    QFETCH(qreal, opacity);
    QFETCH(int, artworkAlpha);
    Qv::VectorImageData vector;
    vector.format = Qv::VectorImageFormat::Svg;
    vector.logicalSize = QSizeF(120, 40);
    vector.colorSpace = QColorSpace::SRgb;
    vector.encodedData = "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='40'>"
                         "<rect width='120' height='40' fill='red' fill-opacity='"
            + QByteArray::number(artworkAlpha / 255.0, 'f', 8) + "'/></svg>";
    QVGraphicsImageItem item;
    QVERIFY(item.setVectorImage(vector));
    item.setVectorBackgroundBrush(Qt::green);

    QImage canvas(600, 400, QImage::Format_ARGB32_Premultiplied);
    const auto paint = [&](qreal scale = 23.75) {
        canvas.fill(Qt::blue);
        QPainter painter(&canvas);
        painter.setOpacity(opacity);
        painter.scale(scale, scale);
        painter.translate(-10, -10);
        QStyleOptionGraphicsItem option;
        option.exposedRect =
                painter.deviceTransform().inverted().mapRect(QRectF(QPointF(), canvas.size()));
        item.paint(&painter, &option);
        QCOMPARE(painter.compositionMode(), QPainter::CompositionMode_SourceOver);
    };
    paint();
    QTRY_VERIFY_WITH_TIMEOUT(item.vectorTileGenerationCount() > 0, 5000);
    paint();
    QVERIFY(item.vectorRenderCount() > 0);

    QImage source(1, 1, canvas.format());
    source.fill(QColor(255, 0, 0, artworkAlpha));
    const auto verifyBackground = [&](const QBrush &background) {
        QImage reference(1, 1, canvas.format());
        reference.fill(Qt::blue);
        QPainter painter(&reference);
        painter.setOpacity(opacity);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(reference.rect(), background);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.drawImage(QPoint(), source);
        painter.end();
        const QColor actual = canvas.pixelColor(300, 200);
        const QColor expected = reference.pixelColor(0, 0);
        const int difference = std::max({ qAbs(actual.red() - expected.red()),
                                          qAbs(actual.green() - expected.green()),
                                          qAbs(actual.blue() - expected.blue()) });
        QVERIFY2(difference <= (opacity == 1.0 ? 1 : 2),
                 qPrintable(actual.name() + " vs. " + expected.name()));
        QVERIFY(qAbs(actual.alpha() - expected.alpha()) <= (opacity == 1.0 ? 0 : 1));
    };
    verifyBackground(QBrush(Qt::green));
    // The worker has not delivered the new scale yet. Filtering the cached
    // tile must agree with the same source-over result at this interior pixel.
    paint(25.5);
    verifyBackground(QBrush(Qt::green));

    item.setVectorBackgroundBrush(Qt::yellow);
    paint();
    verifyBackground(QBrush(Qt::yellow));

    QImage texture(2, 2, QImage::Format_RGB32);
    texture.fill(Qt::yellow);
    const QBrush texturedBackground(texture);
    item.setVectorBackgroundBrush(texturedBackground);
    paint();
    verifyBackground(texturedBackground);
}

void ImageLoaderTests::testVectorZoomReuse()
{
    QTemporaryDir directory;
    // A real viewport supplies the physical pixel grid. The idle speculative
    // tile must serve a reversing pinch without replacing the exact pan tile.
    if (!qEnvironmentVariableIsSet("FOVELLE_DISABLE_VECTOR_PREFETCH")
        && !QvImage::underMemoryPressure()) {
        for (bool eps : { false, true }) {
            QWidget target;
            const qreal dpr = target.devicePixelRatioF();
            target.resize(qRound(1536 / dpr), qRound(900 / dpr));
            QVGraphicsImageItem item;
            QVERIFY(item.setVectorImage(performanceVectorFixture(directory, eps)));
            QImage canvas(1536, 900, QImage::Format_RGB32);
            const auto draw = [&](qreal scale) {
                QPainter painter(&canvas);
                painter.translate(768, 450);
                painter.scale(scale, scale);
                painter.translate(-1200, -800);
                QStyleOptionGraphicsItem option;
                option.exposedRect = painter.transform().inverted().mapRect(QRectF(canvas.rect()));
                item.paint(&painter, &option, &target);
            };
            draw(1.);
            QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(1), 5000);
            draw(1.);
            QCOMPARE(item.vectorRequestDepth(), 1);
            QTRY_COMPARE_WITH_TIMEOUT(item.vectorRequestDepth(), 0, 5000);
            QVERIFY(item.vectorRetainedRasterBytes() <= 96 * 1024 * 1024);
            item.setVectorInteractionActive(true);
            for (qreal scale : { 1.1, 1.6, 1.25, 1. }) {
                draw(scale);
                QCOMPARE(item.vectorRequestDepth(), 0);
                const auto density =
                        item.lastVectorRasterSize().width() / item.lastVectorSourceRect().width();
                QVERIFY(density + 1e-8 >= scale);
                if (scale == 1.)
                    QVERIFY(qAbs(density - 1.) < 1e-8);
            }
            item.setVectorInteractionActive(false);
            draw(1.25);
            QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(2), 5000);
            draw(1.25);
            QVERIFY(qAbs(item.lastVectorRasterSize().width() / item.lastVectorSourceRect().width()
                         - 1.25)
                    < 1e-8);
        }
    }
    // Compare a large, fractionally scaled PDF tile with the serial painter
    // before allowing the event loop to publish a different worker tile.
    {
        QVGraphicsImageItem item;
        QVERIFY(item.setVectorImage(performanceVectorFixture(directory, true)));
        const auto paint = [&](double scale) {
            QImage canvas(1600, 981, QImage::Format_ARGB32_Premultiplied);
            canvas.fill(Qt::black);
            QPainter painter(&canvas);
            painter.translate(-143.25, -89.5);
            painter.scale(scale, scale);
            QStyleOptionGraphicsItem option;
            option.exposedRect = painter.transform().inverted().mapRect(QRectF(canvas.rect()));
            item.paint(&painter, &option);
            painter.end();
            return canvas;
        };
        paint(1.);
        QTRY_VERIFY_WITH_TIMEOUT(item.vectorTileGenerationCount() > 0, 5000);
        for (double scale : { 1.019, .987 }) {
            item.setVectorInteractionActive(false);
            const auto reference = paint(scale);
            item.setVectorInteractionActive(true);
            const auto filtered = paint(scale);
            QVERIFY(sampledChannelDifference(filtered, reference) < 1.);
            for (int i = 1; i < 16; ++i) {
                const int edge = i * filtered.height() / 16;
                for (int y : { edge - 1, edge }) {
                    const QRect row(0, y, filtered.width(), 1);
                    QVERIFY(sampledChannelDifference(filtered.copy(row), reference.copy(row)) < 2.);
                }
            }
        }
    }
    for (bool eps : { false, true }) {
        QVGraphicsImageItem item;
        QVERIFY(item.setVectorImage(performanceVectorFixture(directory, eps)));
        QImage canvas(480, 320, QImage::Format_RGB32);
        const auto paint = [&](double scale, double x = 500.) {
            QPainter painter(&canvas);
            painter.scale(scale, scale);
            painter.translate(-x, -500.);
            QStyleOptionGraphicsItem option;
            option.exposedRect = QRectF(x, 500, 480 / scale, 320 / scale);
            item.paint(&painter, &option);
        };
        paint(2);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(1), 5000);
        item.setVectorInteractionActive(true);
        // Moving into the prefetch margin starts one larger tile. A second
        // nearby request must not queue a nearly identical replacement.
        paint(2, 520);
        QCOMPARE(item.vectorRequestDepth(), 1);
        paint(2, 524);
        QCOMPARE(item.vectorRequestDepth(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(2), 5000);
        paint(2, 526);
        QCOMPARE(item.vectorRequestDepth(), 0);
        // A 240-device-pixel sweep and return fit in the interaction tile.
        paint(2, 640);
        QCOMPARE(item.vectorRequestDepth(), 0);
        paint(2, 520);
        QCOMPARE(item.vectorRequestDepth(), 0);
        paint(1.98);
        QVERIFY(item.vectorRenderCount() > 0);
        QCOMPARE(item.vectorRequestDepth(), 0);
        item.setVectorInteractionActive(false);
        paint(1.98);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(3), 5000);
        paint(1.98);
        const double density =
                item.lastVectorRasterSize().width() / item.lastVectorSourceRect().width();
        QVERIFY(qAbs(density - 1.98) < 1e-8);
        item.setVectorInteractionActive(true);
        paint(2.02);
        QCOMPARE(item.vectorRequestDepth(), 1);
        paint(2.04);
        QCOMPARE(item.vectorRequestDepth(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(4), 5000);
        paint(2.08);
        QCOMPARE(item.vectorRequestDepth(), 0);
        QVERIFY(item.lastVectorRasterSize().width() / item.lastVectorSourceRect().width() >= 2.08);
        item.setVectorInteractionActive(false);
        paint(2.08);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(5), 5000);
        paint(2.08);
        const auto finalDensity =
                item.lastVectorRasterSize().width() / item.lastVectorSourceRect().width();
        QVERIFY(qAbs(finalDensity - 2.08) < 1e-8);

        // The left page edge has no pixels outside it to prefetch.
        paint(2, 0);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(6), 5000);
        item.setVectorInteractionActive(true);
        paint(2, 3);
        QCOMPARE(item.vectorRequestDepth(), 0);

        // Two large steps before the event loop publishes the first tile.
        // Both results should become available, with only the newest pending.
        paint(1.5, 500);
        paint(1.2, 500);
        QCOMPARE(item.vectorRequestDepth(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorTileGenerationCount(), quint64(8), 5000);
        paint(1.2, 500);
        // Zoom out with a 180-device-pixel shift beyond the old 128 px edge.
        paint(1.1, 350);
        QCOMPARE(item.vectorRequestDepth(), 0);
        item.setVectorInteractionActive(false);
        paint(1.1, 350);
        QTRY_COMPARE_WITH_TIMEOUT(item.vectorRequestDepth(), 0, 5000);
        paint(1.1, 350);
        const double settled =
                item.lastVectorRasterSize().width() / item.lastVectorSourceRect().width();
        QVERIFY(qAbs(settled - 1.1) < 1e-8);
    }
}
