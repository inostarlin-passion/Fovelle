#include <QCryptographicHash>
#include <QScopeGuard>

static QByteArray svgCssTheme()
{
    return R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="120" height="80"
         viewBox="10 20 120 80" style="--paper:#f0f4f8;--ink:#204060;background:var(--paper)">
        <style>
            @import url('https://example.invalid/test-font.css');
            svg {
                --ink: #ff0000;
                --edge: #ff0000 !important;
                --node: #f8fafc;
                --mixed: color-mix(in srgb, var(--ink) 25%, #ffffff);
                --second: color-mix(in srgb, #000000, #ffffff 25%);
                --weighted: color-mix(in srgb, #000000 75%, #ffffff 75%);
            }
            :root { --edge: var(--absent, var(--ink)) !important; }
            .label { fill:var(--ink) }
        </style>
        <defs>
            <marker id="arrow" markerWidth="8" markerHeight="6" refX="8" refY="3"
                    orient="auto-start-reverse" markerUnits="userSpaceOnUse">
                <polygon points="0,0 8,3 0,6" fill="var(--ink)" />
            </marker>
        </defs>
        <rect x="20" y="30" width="52" height="32" fill="var(--node)"
              stroke="var(--edge)" stroke-width="2" />
        <text x="26" y="52" font-size="15" class="label">SVG</text>
        <rect x="80" y="30" width="18" height="28" style="fill:var(--mixed)" />
        <rect x="102" y="30" width="18" height="28" fill="var(--second)" />
        <rect x="102" y="64" width="18" height="12" fill="var(--weighted)" />
        <line x1="26" x2="120" y1="85" y2="85" stroke-width="2"
              stroke="var(--edge)" marker-end="url(#arrow)" />
    </svg>)SVG";
}

static bool svgCssNear(const QColor &actual, const QColor &expected, int tolerance = 1)
{
    return actual.alpha() == expected.alpha() && qAbs(actual.red() - expected.red()) <= tolerance
            && qAbs(actual.green() - expected.green()) <= tolerance
            && qAbs(actual.blue() - expected.blue()) <= tolerance;
}

static int svgCssCountColor(const QImage &image, const QRect &area, const QColor &color,
                            int tolerance)
{
    int count = 0;
    for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x)
            count += svgCssNear(image.pixelColor(x, y), color, tolerance);
    return count;
}

static void verifySvgCssTheme(const QImage &image)
{
    const int width = image.width();
    const int height = image.height();
    const auto sample = [&](int x, int y) {
        return image.pixelColor(x * width / 120, y * height / 80);
    };
    const QColor paper("#f0f4f8");
    const QColor ink("#204060");
    for (const QPoint point : { QPoint(2, 2), QPoint(118, 2), QPoint(2, 78), QPoint(118, 78) })
        QCOMPARE(sample(point.x(), point.y()), paper);
    QCOMPARE(sample(55, 35), QColor("#f8fafc"));
    QCOMPARE(sample(10, 25), ink);
    QCOMPARE(sample(50, 65), ink);
    QCOMPARE(sample(103, 63), ink);
    QVERIFY(svgCssNear(sample(76, 20), QColor("#c7cfd7")));
    QVERIFY(svgCssNear(sample(100, 20), QColor("#404040")));
    QVERIFY(svgCssNear(sample(100, 48), QColor("#808080")));
    QVERIFY(svgCssCountColor(
                    image,
                    QRect(15 * width / 120, 16 * height / 80, 34 * width / 120, 17 * height / 80),
                    ink, 12)
            > 5);
}

void ImageLoaderTests::testSvgCssTheme_data()
{
    QTest::addColumn<QString>("format");
    QTest::newRow("svg") << QStringLiteral("svg");
    QTest::newRow("svgz") << QStringLiteral("svgz");
    QTest::newRow("utf16") << QStringLiteral("utf16");
}

void ImageLoaderTests::testSvgCssTheme()
{
    QFETCH(QString, format);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QByteArray bytes = svgCssTheme();
    if (format == "svgz") {
        bytes = colorAuditGzip(bytes);
        QVERIFY(!bytes.isEmpty());
    } else if (format == "utf16") {
        const QByteArray utf8 = bytes;
        bytes = QByteArray::fromHex("fffe");
        for (QChar character : QString::fromUtf8(utf8)) {
            bytes += char(character.unicode() & 0xff);
            bytes += char(character.unicode() >> 8);
        }
    }
    QFile file(directory.filePath(format == "svgz" ? "theme.svgz" : "theme.svg"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(bytes), qint64(bytes.size()));
    file.close();

    const auto result = loadImage(file.fileName());
    QVERIFY(result && !result->errorData);
    QCOMPARE(result->intrinsicSize, QSize(120, 80));
    QCOMPARE(result->vectorImage.format, Qv::VectorImageFormat::Svg);
    QCOMPARE(result->vectorImage.colorSpace, QColorSpace(QColorSpace::SRgb));
    QVERIFY(!result->image.isNull());
    verifySvgCssTheme(result->image);
}

void ImageLoaderTests::testSvgCssZoomTile()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QFile file(directory.filePath("zoom.svg"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray bytes = svgCssTheme();
    QCOMPARE(file.write(bytes), qint64(bytes.size()));
    file.close();

    const auto result = loadImage(file.fileName());
    QVERIFY(result && !result->errorData);
    QVGraphicsImageItem item;
    item.setPixmap(QPixmap::fromImage(result->image));
    QVERIFY(item.setVectorImage(result->vectorImage));
    QImage image(480, 320, QImage::Format_ARGB32_Premultiplied);
    QStyleOptionGraphicsItem option;
    option.exposedRect = item.boundingRect();
    const auto paintTile = [&]() {
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.scale(4, 4);
        item.paint(&painter, &option);
        return item.vectorRenderCount() > 0;
    };
    QTRY_VERIFY_WITH_TIMEOUT(paintTile(), 5000);
    verifySvgCssTheme(image);
}

void ImageLoaderTests::testSvgCssFallback_data()
{
    QTest::addColumn<QByteArray>("inlineStyle");
    QTest::addColumn<QByteArray>("children");
    QTest::addColumn<QByteArray>("paint");
    QTest::newRow("ordinary") << QByteArray() << QByteArray() << QByteArray("#112233");
    QTest::newRow("cycle") << QByteArray("--a:var(--b);--b:var(--a)") << QByteArray()
                           << QByteArray("var(--a)");
    QTest::newRow("missing") << QByteArray() << QByteArray() << QByteArray("var(--absent)");
    QTest::newRow("descendant-scope")
            << QByteArray("--a:red") << QByteArray("<g style='--a:blue'/>")
            << QByteArray("var(--a)");
    QTest::newRow("conditional-scope")
            << QByteArray("--a:red") << QByteArray("<style>@media all {svg {--a:blue}}</style>")
            << QByteArray("var(--a)");
    QTest::newRow("unsupported-mix")
            << QByteArray() << QByteArray() << QByteArray("color-mix(in oklab, red, blue)");
    QByteArray chain;
    QByteArray branching("--v0:#112233;");
    for (int i = 1; i < 70; ++i) {
        const QByteArray current = "--v" + QByteArray::number(i);
        const QByteArray previous = "var(--v" + QByteArray::number(i - 1) + ")";
        chain += current + ':' + previous + ';';
        if (i <= 20)
            branching += current + ":color-mix(in srgb," + previous + ',' + previous + ");";
    }
    chain += "--v0:#112233";
    QTest::newRow("deep-chain") << chain << QByteArray() << QByteArray("var(--v69)");
    QTest::newRow("expansion-budget") << branching << QByteArray() << QByteArray("var(--v20)");
}

void ImageLoaderTests::testSvgCssFallback()
{
    QFETCH(QByteArray, inlineStyle);
    QFETCH(QByteArray, children);
    QFETCH(QByteArray, paint);
    const QByteArray source =
            "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='10' style='" + inlineStyle
            + "'>" + children + "<rect width='4' height='4' fill='" + paint
            + "'/><rect x='8' width='4' height='4' fill='#aa2233'/></svg>";
    QColorSpace space;
    QString error;
    QElapsedTimer elapsed;
    elapsed.start();
    const QByteArray prepared = QvColor::prepareSvg(source, { }, &space, &error);
    QVERIFY(elapsed.elapsed() < 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(prepared.contains(paint));
    if (QByteArray(QTest::currentDataTag()) == "ordinary")
        QCOMPARE(prepared, source);
    Qv::VectorImageData vector;
    vector.encodedData = prepared;
    vector.logicalSize = QSize(20, 10);
    vector.colorSpace = space;
    const QImage image = colorAuditRenderSvg(vector);
    QCOMPARE(image.pixelColor(2, 8).alpha(), 0);
    QCOMPARE(image.pixelColor(9, 2), QColor("#aa2233"));
}

void ImageLoaderTests::testSvgCssWideColor()
{
    const QByteArray source =
            "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='10' "
            "style='--p:color(display-p3 1 0 0)'><rect width='10' height='10' fill='var(--p)'/>"
            "<rect x='10' width='10' height='10' fill='#ff0000'/></svg>";
    QColorSpace space;
    QString error;
    const QByteArray prepared = QvColor::prepareSvg(source, { }, &space, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(space, QColorSpace(QColorSpace::DisplayP3));
    Qv::VectorImageData vector;
    vector.encodedData = prepared;
    vector.logicalSize = QSize(20, 10);
    vector.colorSpace = space;
    const QImage image = colorAuditRenderSvg(vector);
    QCOMPARE(image.pixelColor(5, 5), QColor("#ff0000"));
    QVERIFY(svgCssNear(image.pixelColor(15, 5), QColor("#ea3323"), 2));
}

void ImageLoaderTests::testSvgCssOriginal()
{
    const QString path = qEnvironmentVariable("FOVELLE_SVG_ORIGINAL");
    if (path.isEmpty())
        QSKIP("Set FOVELLE_SVG_ORIGINAL and FOVELLE_SVG_CHROME_REFERENCE for the local sample.");
    const QImage chrome(qEnvironmentVariable("FOVELLE_SVG_CHROME_REFERENCE"));
    QVERIFY(!chrome.isNull());
    QFile original(path);
    QVERIFY(original.open(QIODevice::ReadOnly));
    const QByteArray originalHash =
            QCryptographicHash::hash(original.readAll(), QCryptographicHash::Sha256);
    original.close();

    const bool quitOnClose = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy =
            qScopeGuard([=]() { qvApp->setQuitOnLastWindowClosed(quitOnClose); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1000, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded() && view->usesVectorRendering(), 5000);
    const auto paintedTile = [view]() {
        view->viewport()->repaint();
        return view->vectorRenderCount() > 0;
    };
    QTRY_VERIFY_WITH_TIMEOUT(paintedTile(), 5000);
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
             QFileInfo(path).absoluteFilePath());
    const auto &vector = view->thumbnailImageCore().getLoadedVectorImage();
    QCOMPARE(vector.format, Qv::VectorImageFormat::Svg);
    QCOMPARE(vector.logicalSize.toSize(), QSize(1724, 1358));
    const QImage image = colorAuditRenderSvg(vector);

    for (const QPoint point : { QPoint(5, 5), QPoint(34, 358), QPoint(520, 65), QPoint(30, 365),
                                QPoint(140, 112), QPoint(379, 112) }) {
        QVERIFY2(svgCssNear(image.pixelColor(point), chrome.pixelColor(point), 3),
                 qPrintable(QStringLiteral("%1,%2: Fovelle %3, Chrome %4")
                                    .arg(point.x())
                                    .arg(point.y())
                                    .arg(image.pixelColor(point).name(QColor::HexArgb),
                                         chrome.pixelColor(point).name(QColor::HexArgb))));
    }
    for (const QImage &rendering : { image, chrome }) {
        QVERIFY(svgCssCountColor(rendering, QRect(505, 45, 255, 22), QColor("#1e293b"), 12) > 5);
        QVERIFY(svgCssCountColor(rendering, QRect(375, 109, 8, 7), QColor("#404958"), 12) > 2);
    }

    const QString evidencePath = qEnvironmentVariable("FOVELLE_SVG_TEST_OUTPUT");
    if (!evidencePath.isEmpty()) {
        QVERIFY(image.save(QDir(evidencePath).filePath("fovelle.png")));
        QVERIFY(view->viewport()->grab().save(QDir(evidencePath).filePath("fovelle-window.png")));
    }
    QVERIFY(original.open(QIODevice::ReadOnly));
    QCOMPARE(QCryptographicHash::hash(original.readAll(), QCryptographicHash::Sha256),
             originalHash);
}
