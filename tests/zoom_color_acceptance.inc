#include "asyncwork.h"
#include <QSemaphore>

// Detailed six-part cases and criteria are recorded in zoom_color_cases.json.
// All fixtures/settings are scoped and restored even on an assertion return.
void GraphicsViewTests::testKeepZoomAcrossNavigation_data()
{
    QTest::addColumn<QString>("format");
    QTest::addColumn<double>("level");
    for (const auto &format :
         { QStringLiteral("png"), QStringLiteral("xpm"), QStringLiteral("svg") })
        for (double level : { 0.01, 1.2, 64.0 })
            QTest::newRow(qPrintable(format + QString::number(level))) << format << level;
}

void GraphicsViewTests::testKeepZoomAcrossNavigation()
{
    QFETCH(QString, format);
    QFETCH(double, level);
    ScopedOptionValues options({ { "navresetszoom", false }, { "smallimageoneone", false } });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto make = [&](const QString &name, QSize size) {
        if (format == "svg") {
            QString path = dir.filePath(name + ".svg");
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly))
                return QString();
            f.write(QString("<svg xmlns='http://www.w3.org/2000/svg' width='%1' height='%2'><rect "
                            "width='100%%' height='100%%' fill='red'/></svg>")
                            .arg(size.width())
                            .arg(size.height())
                            .replace("%%", "%")
                            .toUtf8());
            return path;
        }
        return format == "png" ? createTestImage(dir, name, Qt::red, size)
                               : createXpmTestFile(dir, name, Qt::red, size);
    };
    const auto a = make("a", QSize(640, 400));
    const auto b = make("b", QSize(220, 700));
    QVERIFY(!a.isEmpty() && !b.isEmpty());
    ScopedWindowGeometry geometry(QSize(640, 480));
    MainWindow window(nullptr, { }, /*deferMenus=*/true);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindow = qScopeGuard([&]() {
        window.close();
        qvApp->setQuitOnLastWindowClosed(quitPolicy);
    });
    window.resize(800, 600);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    window.openFile(a);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    view->zoomAbsolute(level);
    QCOMPARE(view->getZoomLevel(), level);
    window.openFile(b);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), b, 5000);
    QVERIFY(window.getIsPixmapLoaded());
    QCOMPARE(view->getZoomLevel(), level);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    window.resize(700, 550);
    QTest::qWait(120);
    QCOMPARE(view->getZoomLevel(), level);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    window.openFile(a); // Cached reverse navigation uses the same contract.
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), a, 5000);
    QCOMPARE(view->getZoomLevel(), level);
}

void GraphicsViewTests::testBoundaryNavigationKeepsZoom_data()
{
    QTest::addColumn<bool>("previous");
    QTest::addColumn<bool>("singleImage");
    QTest::addColumn<bool>("loop");
    QTest::addColumn<bool>("alternateSpelling");

    QTest::newRow("first-previous") << true << false << false << false;
    QTest::newRow("first-previous-alias") << true << false << false << true;
    QTest::newRow("last-next") << false << false << false << false;
    QTest::newRow("last-next-alias") << false << false << false << true;
    QTest::newRow("single-previous") << true << true << false << false;
    QTest::newRow("single-next") << false << true << false << false;
    QTest::newRow("single-loop-previous-alias") << true << true << true << true;
    QTest::newRow("single-loop-next-alias") << false << true << true << true;
}

void GraphicsViewTests::testBoundaryNavigationKeepsZoom()
{
    QFETCH(bool, previous);
    QFETCH(bool, singleImage);
    QFETCH(bool, loop);
    QFETCH(bool, alternateSpelling);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto currentName =
            previous || singleImage ? QStringLiteral("01-image") : QStringLiteral("02-image");
    const auto path = createTestImage(dir, currentName, Qt::red, QSize(1200, 800));
    QVERIFY(!path.isEmpty());
    if (!singleImage) {
        const auto neighborName =
                previous ? QStringLiteral("02-image") : QStringLiteral("01-image");
        QVERIFY(!createTestImage(dir, neighborName, Qt::blue).isEmpty());
    }
    const auto openPath = alternateSpelling ? dir.filePath(currentName.toUpper() + ".png") : path;
    if (alternateSpelling && !QFile::exists(openPath))
        QSKIP("The test volume does not resolve the alternate spelling of this filename");

    ScopedOptionValues options(
            { { "navresetszoom", true },
              { "loopfoldersenabled", loop },
              { "smallimageoneone", false },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) } });
    const auto closePolicy = qScopeGuard([quitOnClose = qvApp->quitOnLastWindowClosed()] {
        qvApp->setQuitOnLastWindowClosed(quitOnClose);
    });
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeWindow = qScopeGuard([&] { window.close(); });
    window.resize(800, 600);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QVERIFY(view->getNavigationResetsZoom());
    window.openFile(openPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    const auto &details = window.getCurrentFileDetails();
    const int currentIndex = previous || singleImage ? 0 : 1;
    QTRY_COMPARE_WITH_TIMEOUT(details.loadedIndexInFolder, currentIndex, 5000);
    QCOMPARE(details.folderFileInfoList.size(), singleImage ? 1 : 2);
    QCOMPARE(details.folderFileInfoList.at(currentIndex).absoluteFilePath, path);
    QCOMPARE(details.fileInfo.absoluteFilePath(), openPath);

    constexpr double zoom = 1.75;
    view->zoomAbsolute(zoom);
    QCOMPARE(view->getZoomLevel(), zoom);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    const auto transform = view->transform();
    QSignalSpy fileChanged(view, &QVGraphicsView::fileChanged);
    QSignalSpy zoomChanged(view, &QVGraphicsView::zoomLevelChanged);
    QSignalSpy feedback(
            window.findChild<QPropertyAnimation *>("navigationBoundaryHintOpacityAnimation"),
            &QPropertyAnimation::stateChanged);
    QSignalSpy slideshowStopped(view, &QVGraphicsView::cancelSlideshow);
    if (previous)
        window.previousFile();
    else
        window.nextFile();

    if (!singleImage) {
        QTRY_COMPARE(details.loadedIndexInFolder, 1 - currentIndex);
        QCOMPARE(fileChanged.size(), 1);
        QCOMPARE(feedback.size(), 0);
        return;
    }
    // A repeated load can be delivered from cache on a later event-loop turn.
    QTest::qWait(300);
    QCOMPARE(view->getZoomLevel(), zoom);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    QCOMPARE(view->transform(), transform);
    QCOMPARE(details.fileInfo.absoluteFilePath(), openPath);
    QCOMPARE(fileChanged.size(), 0);
    QCOMPARE(zoomChanged.size(), 0);
    QCOMPARE(feedback.size(), 0);
    QCOMPARE(slideshowStopped.size(), 0);
}

void GraphicsViewTests::testSuccessfulNavigationAppliesZoomPreference_data()
{
    QTest::addColumn<bool>("resetZoom");
    QTest::addColumn<bool>("loop");

    QTest::newRow("reset-next") << true << false;
    QTest::newRow("reset-wrap-previous") << true << true;
    QTest::newRow("keep-previous") << false << false;
    QTest::newRow("keep-wrap-next") << false << true;
}

void GraphicsViewTests::testSuccessfulNavigationAppliesZoomPreference()
{
    QFETCH(bool, resetZoom);
    QFETCH(bool, loop);

    constexpr auto fitMode = Qv::CalculatedZoomMode::ZoomToFit;
    ScopedOptionValues options(
            { { "navresetszoom", resetZoom },
              { "loopfoldersenabled", loop },
              { "smallimageoneone", false },
              { "calculatedzoommode", static_cast<int>(fitMode) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) } });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto first = createTestImage(dir, "01-image", Qt::red, QSize(1200, 800));
    const auto last = createTestImage(dir, "02-image", Qt::blue, QSize(900, 1100));
    QVERIFY(!first.isEmpty() && !last.isEmpty());

    const auto closePolicy = qScopeGuard([quitOnClose = qvApp->quitOnLastWindowClosed()] {
        qvApp->setQuitOnLastWindowClosed(quitOnClose);
    });
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeWindow = qScopeGuard([&] { window.close(); });
    window.resize(800, 600);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QCOMPARE(view->getNavigationResetsZoom(), resetZoom);
    window.openFile(resetZoom ? first : last);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, resetZoom ? 0 : 1,
                              5000);

    constexpr double zoom = 1.75;
    view->zoomAbsolute(zoom);
    QCOMPARE(view->getZoomLevel(), zoom);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    QSignalSpy feedback(
            window.findChild<QPropertyAnimation *>("navigationBoundaryHintOpacityAnimation"),
            &QPropertyAnimation::stateChanged);
    if (resetZoom != loop)
        window.nextFile();
    else
        window.previousFile();

    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              resetZoom ? last : first, 5000);
    QVERIFY(window.getIsPixmapLoaded());
    QCOMPARE(feedback.size(), 0);
    if (resetZoom) {
        QVERIFY(view->getCalculatedZoomMode() == fitMode);
        QVERIFY(view->getZoomLevel() != zoom);
    } else {
        QVERIFY(!view->getCalculatedZoomMode().has_value());
        QCOMPARE(view->getZoomLevel(), zoom);
    }
}

void GraphicsViewTests::testKeepCalculatedZoomAndFailedNavigation()
{
    ScopedOptionValues options({ { "navresetszoom", false }, { "smallimageoneone", false } });
    QTemporaryDir dir;
    const auto a = createTestImage(dir, "a", Qt::red, QSize(1600, 1000));
    const auto b = createTestImage(dir, "b", Qt::blue, QSize(240, 700));
    const auto c = createTestImage(dir, "c", Qt::green, QSize(900, 300));
    const auto bad = dir.filePath("broken.png");
    {
        QFile f(bad);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("broken");
    }
    ScopedWindowGeometry geometry(QSize(640, 480));
    MainWindow window(nullptr, { }, /*deferMenus=*/true);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindow = qScopeGuard([&]() {
        window.close();
        qvApp->setQuitOnLastWindowClosed(quitPolicy);
    });
    window.resize(800, 600);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>();
    window.openFile(a);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    const double fit = view->getZoomLevel();
    window.openFile(b);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), b, 5000);
    QCOMPARE(view->getZoomLevel(), fit);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    window.resize(720, 540);
    QTest::qWait(100);
    QCOMPARE(view->getZoomLevel(), fit);
    view->zoomAbsolute(1.2);
    window.openFile(bad);
    QTRY_VERIFY_WITH_TIMEOUT(window.getCurrentFileDetails().errorData.has_value(), 5000);
    window.openFile(c);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), c, 5000);
    QCOMPARE(view->getZoomLevel(), 1.2);
    window.openFile(a);
    window.openFile(b);
    view->zoomAbsolute(1.5);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), b, 5000);
    QCOMPARE(view->getZoomLevel(), 1.5);
    QTest::qWait(150);
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), b);
    QCOMPARE(view->getZoomLevel(), 1.5);
    view->closeImage();
    window.openFile(a);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QVERIFY(view->getCalculatedZoomMode().has_value()); // Fresh opening uses default.
}

void GraphicsViewTests::testKeepZoomWindowIsolationAndSession()
{
    ScopedOptionValues options({ { "navresetszoom", false }, { "smallimageoneone", false } });
    QTemporaryDir dir;
    const auto a = createTestImage(dir, "a", Qt::red, QSize(1600, 1000));
    const auto b = createTestImage(dir, "b", Qt::blue, QSize(100, 200));
    ScopedWindowGeometry geometry(QSize(640, 480));
    MainWindow first(nullptr, { }, /*deferMenus=*/true);
    MainWindow second(nullptr, { }, /*deferMenus=*/true);
    first.setAttribute(Qt::WA_DeleteOnClose, false);
    second.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindows = qScopeGuard([&]() {
        first.close();
        second.close();
        qvApp->setQuitOnLastWindowClosed(quitPolicy);
    });
    first.show();
    second.show();
    auto *v1 = first.findChild<QVGraphicsView *>();
    auto *v2 = second.findChild<QVGraphicsView *>();
    first.openFile(a);
    second.openFile(a);
    QTRY_VERIFY_WITH_TIMEOUT(first.getIsPixmapLoaded() && second.getIsPixmapLoaded(), 5000);
    v1->zoomAbsolute(1.2);
    v2->zoomAbsolute(0.7);
    first.openFile(b);
    second.openFile(b);
    QTRY_COMPARE_WITH_TIMEOUT(first.getCurrentFileDetails().fileInfo.absoluteFilePath(), b, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(second.getCurrentFileDetails().fileInfo.absoluteFilePath(), b, 5000);
    QCOMPARE(v1->getZoomLevel(), 1.2);
    QCOMPARE(v2->getZoomLevel(), 0.7);
    const auto session = v1->getSessionState();
    v2->closeImage();
    v2->loadSessionState(session);
    v2->setLoadIsFromSessionRestore(true);
    second.openFile(a);
    QTRY_VERIFY_WITH_TIMEOUT(second.getIsPixmapLoaded(), 5000);
    QCOMPARE(v2->getZoomLevel(), 1.2);
    QVERIFY(!v2->getCalculatedZoomMode().has_value());
    // Disabling preservation continues to use the historical default policy.
    v2->setNavigationResetsZoom(true);
    second.openFile(b);
    QTRY_COMPARE_WITH_TIMEOUT(second.getCurrentFileDetails().fileInfo.absoluteFilePath(), b, 5000);
    QVERIFY(v2->getCalculatedZoomMode().has_value());
    QCOMPARE(v1->getZoomLevel(), 1.2);
}

void FeatureTests::testKeepZoomPreferenceAndColorTranslations()
{
    ScopedOptionValues options({ { "navresetszoom", true } });
    QVOptionsDialog dialog;
    auto *keep = dialog.findChild<QCheckBox *>("keepZoomCheckbox");
    QVERIFY(keep);
    QVERIFY(!keep->isChecked());
    keep->click();
    QVERIFY(!QSettings().value("options/navresetszoom").toBool());
    QVERIFY(!qvApp->getSettingsManager().getBoolean("navresetszoom"));
    QVOptionsDialog reopened;
    QVERIFY(reopened.findChild<QCheckBox *>("keepZoomCheckbox")->isChecked());
#ifdef FOVELLE_TRANSLATIONS_DIR
    const QStringList keys = {
        "Source Color Space", "Embedded ICC Profile", "Output Color Space", "Unknown",
        "Not embedded",        "Invalid profile",       "Unsupported profile",         "Preview: %1"
    };
    SourceLanguageTranslator sourceTranslator;
    QVERIFY(QCoreApplication::installTranslator(&sourceTranslator));
    const auto restoreSourceLanguage =
            qScopeGuard([&]() { QCoreApplication::removeTranslator(&sourceTranslator); });
    QVInfoDialog info;
    QTemporaryDir fixtures;
    QImage preview(32, 24, QImage::Format_RGB32);
    preview.fill(Qt::red);
    preview.setColorSpace(QColorSpace::DisplayP3);
    const auto previewPath = fixtures.filePath("profile.png");
    QVERIFY(preview.save(previewPath));
    QvColor::Information information;
    information.source = QvColor::readSource(previewPath);
    information.hasOutput = true;
    information.outputSpace = QStringLiteral("Extended Linear Display P3");
    info.setColorInfoProvider([information]() { return information; });
    info.setInfo(QFileInfo(previewPath), preview.size(), 0);
    info.show();
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeSettings = qScopeGuard([&]() { dialog.close(); });
    dialog.prepareForDisplay();
    dialog.show();
    for (const auto &language : { "zh_Hans", "zh_Hant", "es", "ja" }) {
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(FOVELLE_TRANSLATIONS_DIR) + "/qview_" + language
                                + ".qm"));
        for (const auto &key : keys)
            QVERIFY2(!translator.translate("QVInfoDialog", key.toUtf8().constData()).isEmpty(),
                     qPrintable(key));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        QCoreApplication::processEvents();
        QCOMPARE(info.findChild<QLabel *>("sourceColorSpaceCaption")->text(),
                 translator.translate("QVInfoDialog", "Source Color Space"));
        const auto *keepLabel = dialog.findChild<QLabel *>("keepZoomLabel");
        QVERIFY(keepLabel && keepLabel->buddy() == keep);
        QCOMPARE(keepLabel->text(),
                 translator.translate("QVOptionsDialog", "Keep zoom level when switching images"));
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool()
                                         && keep->width() >= keep->sizeHint().width(),
                                 2000);
        const auto *area = dialog.findChild<QScrollArea *>("generalScrollArea");
        QVERIFY(area);
        QVERIFY(area->viewport()->rect().contains(
                QRect(keep->mapTo(area->viewport(), QPoint()), keep->size())));
        auto *profileLabel = info.findChild<QLabel *>("iccProfileLabel");
        QCOMPARE(profileLabel->textFormat(), Qt::PlainText);
        QVERIFY(profileLabel->text().contains(information.source.profileDescription));
        info.layout()->activate();
        for (const auto &name :
             { "sourceColorSpaceLabel", "iccProfileLabel", "outputColorSpaceLabel" }) {
            const auto *value = info.findChild<QLabel *>(name);
            QVERIFY2(value->height() >= value->heightForWidth(value->width()), name);
        }
        const QString evidence = qEnvironmentVariable("FOVELLE_TEST_EVIDENCE_DIR");
        if (!evidence.isEmpty()) {
            QVERIFY(QDir().mkpath(evidence));
            QVERIFY(info.grab().save(evidence + "/file-info-" + language + ".png"));
            QVERIFY(dialog.grab().save(evidence + "/settings-" + language + ".png"));
        }
        QCoreApplication::removeTranslator(&translator);
        QCoreApplication::processEvents();
    }
    QCOMPARE(info.findChild<QLabel *>("sourceColorSpaceCaption")->text(),
             QString("Source Color Space"));
    QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool()
                                     && keep->width() >= keep->sizeHint().width(),
                             2000);
    const QString evidence = qEnvironmentVariable("FOVELLE_TEST_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QVERIFY(info.grab().save(evidence + "/file-info-en.png"));
        QVERIFY(dialog.grab().save(evidence + "/settings-en.png"));
    }
#endif
}

void ImageCoreAndMovieTests::testSourceColorMetadata()
{
    QTemporaryDir dir;
    QImage image(32, 24, QImage::Format_RGB32);
    image.fill(Qt::red);
    image.setColorSpace(QColorSpace::DisplayP3);
    const QString tagged = dir.filePath("tagged.png");
    QVERIFY(image.save(tagged));
    const auto source = QvColor::readSource(tagged);
    QCOMPARE(source.iccState, QvColor::ICCState::Embedded);
    QCOMPARE(QColorSpace::fromIccProfile(source.iccData), QColorSpace(QColorSpace::DisplayP3));
    QVERIFY(!source.spaceName.isEmpty());
    QVERIFY(source.iccData.capacity() <= source.iccData.size() * 2);
    const auto loaded = loadImage(tagged);
    QVERIFY(loaded.has_value());
    QCOMPARE(loaded->sourceColor.iccData, source.iccData);
    const QString untagged = createTestImage(dir, "untagged", Qt::blue);
    const auto absent = QvColor::readSource(untagged);
    QCOMPARE(absent.iccState, QvColor::ICCState::Absent);
    QVERIFY(absent.iccData.isEmpty());
    // A named Qt space generates ICC bytes, but the source still has none.
    QVERIFY(!QColorSpace(QColorSpace::SRgb).iccProfile().isEmpty());
    QCOMPARE(QvColor::readSource(untagged).iccState, QvColor::ICCState::Absent);
    const QString unknown = dir.filePath("unknown.bin");
    {
        QFile f(unknown);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not an image");
    }
    QCOMPARE(QvColor::readSource(unknown).iccState, QvColor::ICCState::Unknown);
    // Corrupt the actual compressed profile (not the PNG image pixels).
    QFile f(tagged);
    QVERIFY(f.open(QIODevice::ReadOnly));
    auto bytes = f.readAll();
    f.close();
    const int pos = bytes.indexOf("iCCP");
    QVERIFY(pos > 0);
    bytes[pos + 4] = char(0); // Invalid empty profile name / CRC.
    const auto corrupt = dir.filePath("corrupt.png");
    {
        QFile out(corrupt);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(bytes);
    }
    QCOMPARE(QvColor::readSource(corrupt).iccState, QvColor::ICCState::Invalid);
    // A truncated recognized container is unknown, never verified absent.
    {
        QFile out(corrupt);
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        out.write(bytes.left(19));
    }
    QCOMPARE(QvColor::readSource(corrupt).iccState, QvColor::ICCState::Unknown);
}

void ImageCoreAndMovieTests::testIccDescription()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    // Reproduce a length-counted mluc record padded with 40 UTF-16 NULs.
    QColorSpace srgb(QColorSpace::SRgb);
    srgb.setDescription(QStringLiteral("sRGB") + QString(40, QChar::Null));
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    image.setColorSpace(srgb);
    QTemporaryDir dir;
    const auto path = dir.filePath("padded.jpg");
    QVERIFY(image.save(path));
    QvColor::Information info;
    info.source = QvColor::readSource(path);
    QCOMPARE(info.source.iccData, srgb.iccProfile());
    QCOMPARE(info.source.iccState, QvColor::ICCState::Embedded);
    QCOMPARE(info.source.origin, QvColor::Origin::ICC);
    QCOMPARE(info.source.spaceName, QStringLiteral("sRGB"));
    QCOMPARE(info.source.profileDescription, QStringLiteral("sRGB"));
    QVInfoDialog dialog;
    dialog.setColorInfoProvider([info] { return info; });
    const auto *label = dialog.findChild<QLabel *>("iccProfileLabel");
    QVERIFY(label);
    QCOMPARE(label->text(),
             QStringLiteral("Embedded ICC (%1 bytes) — sRGB").arg(info.source.iccData.size()));

    QColorSpace custom(QColorSpace::Primaries::SRgb, 2.1f);
    const auto name = QStringLiteral("色彩  P3 🌈");
    custom.setDescription(name);
    QCOMPARE(QvColor::spaceName(custom), name);
    custom.setDescription(name + QStringLiteral("\0ignored"));
    QCOMPARE(QvColor::spaceName(custom), name);
    custom.setDescription(QString(3, QChar::Null));
    QCOMPARE(QvColor::spaceName(custom), QStringLiteral("ICC"));
    const QString prefix(255, u'a');
    custom.setDescription(prefix + QStringLiteral("🌈"));
    QCOMPARE(QvColor::spaceName(custom), prefix);
    custom.setDescription(prefix + QStringLiteral("ab"));
    QCOMPARE(QvColor::spaceName(custom), prefix + u'a');
#else
    QSKIP("QColorSpace descriptions require Qt 6.2");
#endif
}

void ImageCoreAndMovieTests::testColorContainerBoundaries()
{
    QTemporaryDir dir;
    const auto icc = QColorSpace(QColorSpace::DisplayP3).iccProfile();
    const auto be = [](quint32 value) {
        QByteArray b(4, 0);
        qToBigEndian(value, reinterpret_cast<uchar *>(b.data()));
        return b;
    };
    const auto le = [](quint32 value) {
        QByteArray b(4, 0);
        qToLittleEndian(value, reinterpret_cast<uchar *>(b.data()));
        return b;
    };
    auto check = [&](const QString &name, const QByteArray &bytes, QvColor::ICCState state) {
        const auto path = dir.filePath(name);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            return false;
        f.write(bytes);
        f.close();
        return QvColor::readSource(path).iccState == state;
    };
    const auto pngChunk = [&](const QByteArray &type, const QByteArray &data) {
        const QByteArray body = type + data;
        return be(quint32(data.size())) + body
                + be(quint32(crc32(0, reinterpret_cast<const Bytef *>(body.constData()),
                                   uInt(body.size()))));
    };
    // Read a genuine PNG to keep the image payload independent of the parser.
    QFile pngFile(createTestImage(dir, "plain", Qt::red));
    QVERIFY(pngFile.open(QIODevice::ReadOnly));
    const auto plain = pngFile.readAll();
    auto pngWithProfile = [&](const QByteArray &profileBytes) {
        const auto compressed = qCompress(profileBytes).mid(4); // Strip Qt length prefix.
        return plain.left(33) + pngChunk("iCCP", QByteArray("p3\0\0", 4) + compressed)
                + plain.mid(33);
    };
    auto unsupported = icc;
    unsupported[8] = char(5); // Unsupported ICC major version, bounded structure.
    QVERIFY(check("unsupported.png", pngWithProfile(unsupported), QvColor::ICCState::Unsupported));
    auto malformed = icc;
    malformed.replace(36, 4, "xxxx");
    QVERIFY(check("bad-profile.png", pngWithProfile(malformed), QvColor::ICCState::Invalid));
    QVERIFY(check("oversized.png", pngWithProfile(QByteArray(16 * 1024 * 1024 + 1, 'x')),
                  QvColor::ICCState::Unknown));
    const auto srgb = plain.left(33) + pngChunk("sRGB", QByteArray(1, 0)) + plain.mid(33);
    QVERIFY(check("srgb.png", srgb, QvColor::ICCState::Absent));
    QCOMPARE(QvColor::readSource(dir.filePath("srgb.png")).spaceName, QString("sRGB"));
    const auto cicp =
            plain.left(33) + pngChunk("cICP", QByteArray::fromHex("0c0d0001")) + plain.mid(33);
    QVERIFY(check("cicp.png", cicp, QvColor::ICCState::Absent));
    QCOMPARE(QvColor::readSource(dir.filePath("cicp.png")).spaceName, QString("Display P3"));
    // JPEG APP2 is multipart and can arrive out of sequence.
    const auto segment = [](int index, int total, const QByteArray &part) {
        const auto payload = QByteArray("ICC_PROFILE\0", 12) + char(index) + char(total) + part;
        QByteArray length(2, 0);
        qToBigEndian(quint16(payload.size() + 2), reinterpret_cast<uchar *>(length.data()));
        return QByteArray::fromHex("ffe2") + length + payload;
    };
    const auto jpegTail = QByteArray::fromHex("ffc0000b080001000101011100ffda0008010100003f00ffd9");
    const auto first = segment(1, 2, icc.left(icc.size() / 2));
    const auto second = segment(2, 2, icc.mid(icc.size() / 2));
    QVERIFY(check("p3.jpeg", QByteArray::fromHex("ffd8") + second + first + jpegTail,
                  QvColor::ICCState::Embedded));
    QVERIFY(check("missing.jpeg", QByteArray::fromHex("ffd8") + first + jpegTail,
                  QvColor::ICCState::Invalid));
    QVERIFY(check("duplicate.jpeg", QByteArray::fromHex("ffd8") + first + first + jpegTail,
                  QvColor::ICCState::Invalid));
    // TIFF tag 34675 with a bounded offset; nonzero next IFD is unknown.
    auto tiff = QByteArray::fromHex("49492a0008000000010073870700") + le(quint32(icc.size()))
            + le(26) + le(0) + icc;
    QVERIFY(check("p3.tiff", tiff, QvColor::ICCState::Embedded));
    tiff.replace(18, 4, le(0xfffffff0));
    QVERIFY(check("bounds.tiff", tiff, QvColor::ICCState::Unknown));
    auto webpBody = QByteArray("WEBP") + QByteArray("ICCP") + le(quint32(icc.size())) + icc;
    if (icc.size() & 1)
        webpBody += char(0);
    webpBody += QByteArray("VP8L") + le(0);
    const auto webp = QByteArray("RIFF") + le(quint32(webpBody.size())) + webpBody;
    QVERIFY(check("p3.webp", webp, QvColor::ICCState::Embedded));
    QVERIFY(check("truncated.webp", webp.left(webp.size() - 1), QvColor::ICCState::Unknown));
}

void ImageCoreAndMovieTests::testHDRPersistentSurfaceMetadata_data()
{
    QTest::addColumn<QString>("fixture");
    QTest::addColumn<int>("loadDelayMs");
    QTest::newRow("gain-map") << QString("gain-map.jpg") << 0;
    QTest::newRow("raw") << QString("bayer.dng") << 0;
    QTest::newRow("raw-delayed") << QString("bayer.dng") << 5500;
    const auto external = qEnvironmentVariable("FOVELLE_HDR_REPRO_IMAGE");
    if (!external.isEmpty())
        QTest::newRow("user-image") << external << 0;
}

void ImageCoreAndMovieTests::testHDRPersistentSurfaceMetadata()
{
    QFETCH(QString, fixture);
    QFETCH(int, loadDelayMs);
    ScopedEnvironmentValue potential("FOVELLE_TEST_DISPLAY_HEADROOM");
    ScopedEnvironmentValue current("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM");
    qputenv("FOVELLE_TEST_DISPLAY_HEADROOM", "16");
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "16");
    QTemporaryDir isolatedFixture;
    QVERIFY(isolatedFixture.isValid());
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindow = qScopeGuard([&] { window.close(); qvApp->setQuitOnLastWindowClosed(quitPolicy); });
    window.resize(640, 480);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window, 3000));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    // Explicit opens are decoded on the two-worker foreground lane.
    constexpr int foregroundWorkers = 2;
    auto entered = std::make_shared<QSemaphore>();
    auto release = std::make_shared<QSemaphore>();
    const auto unblock = qScopeGuard([release] { release->release(foregroundWorkers); });
    if (loadDelayMs > 0) {
        for (int worker = 0; worker < foregroundWorkers; ++worker)
            QvAsync::schedule([entered, release] {
                entered->release();
                release->acquire();
            }, 0, QvAsync::Lane::Foreground);
        QVERIFY(entered->tryAcquire(foregroundWorkers, 10000));
    }
    QElapsedTimer loadTimer;
    loadTimer.start();
    if (loadDelayMs > 0)
        QTimer::singleShot(loadDelayMs, Qt::PreciseTimer, &window,
                           [release] { release->release(foregroundWorkers); });
    QString path = fixture;
    if (!QDir::isAbsolutePath(fixture)) {
        // Metadata restoration is a single-image test. Keep adjacent RAW files
        // out of navigation preloading and the application's shutdown drain.
        path = isolatedFixture.filePath(fixture);
        QVERIFY(QFile::copy(QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR)
                                   + "/portable-hdr/" + fixture, path));
    }
    window.openFile(path);
    // Functional fixture readiness shares the existing 15 s native decode budget.
    // Pixel identity and metadata below remain the acceptance criteria.
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 15000);
    qInfo() << "HDR_FIXTURE_READY" << fixture << "load_delay_ms=" << loadDelayMs
            << "wait_ms=" << loadTimer.elapsed() << "budget_ms=" << 15000;
    QVERIFY(loadTimer.elapsed() >= loadDelayMs);
    const auto state = [&] {
        return view->nativePresentation().nativeMetalRendererDiagnostics();
    };
    QTRY_VERIFY_WITH_TIMEOUT(state().firstFramePresented, 10000);
    QCOMPARE(observedTransition(state()).firstHeadroom, 1.0F);
    QCOMPARE(state().firstPresentedImageBounds.isValid(), true);
    const float content = window.getCurrentFileDetails().hdrMetadata.contentHeadroom;
    QVERIFY(content > 1.0F && content < 15.0F);
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, content, 3000);
    const auto baseline = state();
    const auto &core = view->thumbnailImageCore();
    const auto original = core.getLoadedHDRImage();
    QVERIFY(original);
    const auto pixels = core.clipboardImage();
    QVERIFY(!pixels.isNull());

    window.showFileInfo();
    auto *dialog = window.findChild<QVInfoDialog *>();
    QVERIFY(dialog);
    const float limited = (content + 1.0F) / 2.0F;
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", QByteArray::number(limited, 'g', 9));
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, 1.0F, 3000);
    QCOMPARE(state().presentedHDRBlend, 0.0F);
    QCOMPARE(state().contentHeadroom, content);
    QCOMPARE(state().geometryGeneration, baseline.geometryGeneration);
    QCOMPARE(observedTransition(state()).firstHeadroom, observedTransition(baseline).firstHeadroom);
    QCOMPARE(state().layerOpacity, 1.0F);
    QVERIFY(view->colorInformation().nativeOutput);
    if (state().usesLayerContentsHeadroomTag)
        QCOMPARE(state().layerContentsHeadroom, 1.0F);

    dialog->close();
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "16");
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, content, 3000);
    QCOMPARE(state().geometryGeneration, baseline.geometryGeneration);
    QCOMPARE(state().contentHeadroom, content);
    QCOMPARE(core.getLoadedHDRImage().get(), original.get());
    QCOMPARE(core.clipboardImage(), pixels);
}

void ImageCoreAndMovieTests::testHDRHeadroomSurfaceRestores_data()
{
    QTest::addColumn<QString>("fixture");
    QTest::newRow("gain-map") << QString("gain-map.jpg");
    QTest::newRow("raw") << QString("bayer.dng");
}

void ImageCoreAndMovieTests::testHDRHeadroomSurfaceRestores()
{
    QFETCH(QString, fixture);
    ScopedEnvironmentValue potential("FOVELLE_TEST_DISPLAY_HEADROOM");
    qputenv("FOVELLE_TEST_DISPLAY_HEADROOM", "4");
    ScopedEnvironmentValue current("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM");
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "4");
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindow = qScopeGuard([&] { window.close(); qvApp->setQuitOnLastWindowClosed(quitPolicy); });
    window.resize(640, 480);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window, 3000));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    window.openFile(QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/portable-hdr/" + fixture);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    const auto state = [&] {
        return view->nativePresentation().nativeMetalRendererDiagnostics();
    };
    QTRY_VERIFY_WITH_TIMEOUT(state().firstFramePresented, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(state().presentedHeadroom > 1.0F, 3000);
    const auto generation = state().geometryGeneration;
    const float target = qMin(4.0F, state().contentHeadroom);
    window.showFileInfo();
    auto *dialog = window.findChild<QVInfoDialog *>();
    QVERIFY(dialog);
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1");
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, 1.0F, 3000);
    QVERIFY(view->colorInformation().nativeOutput);
    dialog->close();
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "4");
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, target, 3000);
    QCOMPARE(state().geometryGeneration, generation);
    QVERIFY(state().wantsExtendedDynamicRangeContent);
    QTemporaryDir dir;
    const auto replacement = createXpmTestFile(dir, "replacement", Qt::red, QSize(20, 20));
    QVERIFY(!replacement.isEmpty());
    window.openFile(replacement);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              replacement, 5000);
    QVERIFY(!window.getCurrentFileDetails().isNativeHDRLoaded);
    QVERIFY(window.getCurrentFileDetails().isNativeSDRLoaded);
    QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 5000);
    QTRY_VERIFY(!state().wantsExtendedDynamicRangeContent);
}

void ImageCoreAndMovieTests::testHDRInfoCloseRestores_data()
{
    QTest::addColumn<QString>("fixture");
    QTest::addColumn<QString>("closePath");
    QTest::addColumn<bool>("dropActivation");
    for (const auto *path : {"close", "reject", "escape", "shortcut", "hide"})
        QTest::newRow(path) << QString("gain-map.jpg") << QString(path) << true;
    QTest::newRow("raw-close") << QString("bayer.dng") << QString("close") << true;
    QTest::newRow("native-close") << QString("gain-map.jpg") << QString("close") << false;
}

void ImageCoreAndMovieTests::testHDRInfoCloseRestores()
{
    QFETCH(QString, fixture);
    QFETCH(QString, closePath);
    QFETCH(bool, dropActivation);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindow = qScopeGuard([&] {
        window.close();
        qvApp->setQuitOnLastWindowClosed(quitPolicy);
    });
    window.resize(640, 480);
    window.show();
    window.activateWindow();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    window.openFile(QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/portable-hdr/" + fixture);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    view->nativePresentation().setHDRPresentationActive(true);
    QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 5000);
    window.showFileInfo();
    auto *dialog = window.findChild<QVInfoDialog *>();
    QVERIFY(dialog);
    // Model the missed-activation case: Qt already considers the owner active,
    // but the native presentation has a late/stale inactive request.
    if (dropActivation && closePath != "escape" && closePath != "shortcut") {
        // This fixture deliberately models Qt activation without native focus events.
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        QApplication::setActiveWindow(&window);
        QT_WARNING_POP
        QVERIFY(window.isActiveWindow());
    } else
        QVERIFY(QTest::qWaitForWindowActive(dialog, 3000));
    QTRY_COMPARE_WITH_TIMEOUT(qvApp->applicationState(), Qt::ApplicationActive, 2000);
    class DropActivationNotifications final : public QObject
    {
        bool eventFilter(QObject *, QEvent *event) override
        {
            return event->type() == QEvent::WindowActivate
                    || event->type() == QEvent::ActivationChange;
        }
    } activationFilter;
    if (dropActivation)
        window.installEventFilter(&activationFilter);
    view->nativePresentation().setHDRPresentationActive(false);
    QTest::qWait(50);
    QVERIFY(view->colorInformation().nativeOutput);
    const auto imageGeneration =
            view->nativePresentation().nativeMetalRendererDiagnostics().geometryGeneration;
    if (closePath == "close") dialog->close();
    else if (closePath == "reject") dialog->reject();
    else if (closePath == "escape" || closePath == "shortcut") {
        QKeyEvent key(QEvent::KeyPress,
                      closePath == "escape" ? Qt::Key_Escape : Qt::Key_I,
                      Qt::NoModifier);
        QCoreApplication::sendEvent(dialog, &key);
    } else dialog->hide();
    QVERIFY(!dialog->isVisible());
    QTest::qWait(150);
    qInfo() << "HDR_INFO_CLOSE_STATE" << closePath << "app" << qvApp->applicationState()
            << "owner_active" << window.isActiveWindow() << "active" << QApplication::activeWindow()
            << "owner" << &window << "dialog" << dialog
            << "requested" << view->nativePresentation().nativeMetalRendererDiagnostics().presentationActiveRequested;
    QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 3000);
    QTest::qWait(700);
    const auto state = view->nativePresentation().nativeMetalRendererDiagnostics();
    QVERIFY(state.presentationActiveRequested);
    QCOMPARE(state.geometryGeneration, imageGeneration);
    QVERIFY(state.layerOpacity > 0.99);
    QVERIFY(state.wantsExtendedDynamicRangeContent);
    QVERIFY(!state.presentationAnimationInFlight);
    QVERIFY(view->colorInformation().nativeOutput);
    QVERIFY(!view->colorInformation().preview);
}

void ImageCoreAndMovieTests::testHDRInfoCloseGuards_data()
{
    QTest::addColumn<QString>("scenario");
    for (const auto *name : {"another-window", "reopen", "hidden-owner", "closing-owner"})
        QTest::newRow(name) << QString(name);
}

void ImageCoreAndMovieTests::testHDRInfoCloseGuards()
{
    QFETCH(QString, scenario);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto quitGuard = qScopeGuard([&] { qvApp->setQuitOnLastWindowClosed(quitPolicy); });
    auto owner = std::make_unique<MainWindow>();
    owner->setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeOwner = qScopeGuard([&] { if (owner) owner->close(); });
    owner->resize(640, 480);
    owner->show();
    auto *view = owner->findChild<QVGraphicsView *>();
    QVERIFY(view);
    owner->openFile(QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/portable-hdr/gain-map.jpg");
    QTRY_VERIFY_WITH_TIMEOUT(owner->getIsPixmapLoaded(), 5000);
    view->nativePresentation().setHDRPresentationActive(true);
    QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 5000);
    owner->showFileInfo();
    auto *dialog = owner->findChild<QVInfoDialog *>();
    QVERIFY(dialog);
    // This fixture deliberately models Qt activation without native focus events.
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    QApplication::setActiveWindow(owner.get());
    QT_WARNING_POP
    view->nativePresentation().setHDRPresentationActive(false);
    QTest::qWait(700);
    QWidget other;
    dialog->hide();
    if (scenario == "another-window") {
        other.show();
        other.activateWindow();
        // This fixture deliberately models Qt activation without native focus events.
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        QApplication::setActiveWindow(&other);
        QT_WARNING_POP
    } else if (scenario == "reopen")
        owner->showFileInfo();
    else if (scenario == "hidden-owner")
        owner->hide();
    else
        owner->close();
    QTest::qWait(700);
    if (scenario == "another-window")
        QVERIFY(other.isActiveWindow());
    else if (scenario == "reopen")
        QVERIFY(dialog->isVisible());
    else
        QVERIFY(!owner->isVisible());
    QVERIFY(!view->nativePresentation().nativeMetalRendererDiagnostics().presentationAnimationInFlight);
    owner->close();
    owner.reset();
    QTest::qWait(50); // context-bound recovery callbacks must not outlive owner
}

void ImageCoreAndMovieTests::testFileInfoColorFallback()
{
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeWindow = qScopeGuard([&] { window.close(); });
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    const auto matchesLive = [&] {
        const auto live = view->colorInformation();
        const auto normal = view->fileInfoColorInformation();
        return normal.hasOutput == live.hasOutput && normal.nativeOutput == live.nativeOutput
                && normal.preview == live.preview && normal.outputSpace == live.outputSpace
                && normal.source.iccData == live.source.iccData;
    };
    QVERIFY(matchesLive());
    QVERIFY(!view->fileInfoColorInformation().hasOutput);
    window.show();
    QTemporaryDir dir;
    QVERIFY(loadQtRaster(view, QSize(20, 20), Qt::red));
    const auto qt = view->colorInformation();
    QVERIFY(qt.hasOutput && !qt.nativeOutput && !qt.preview);
    QVERIFY(matchesLive());
    // Native SDR also uses the real current presentation, not HDR policy.
    QImage p3(30, 20, QImage::Format_RGB32);
    p3.fill(Qt::blue);
    p3.setColorSpace(QColorSpace::DisplayP3);
    const auto p3Path = dir.filePath("native-sdr.png");
    QVERIFY(p3.save(p3Path));
    window.openFile(p3Path);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), p3Path, 5000);
    QVERIFY(window.getCurrentFileDetails().isNativeSDRLoaded);
    QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 5000);
    QVERIFY(matchesLive());
    view->nativePresentation().setHDRPresentationActive(false);
    QTest::qWait(150);
    QVERIFY(matchesLive());
    view->closeImage();
    QVERIFY(matchesLive());
    QVERIFY(!view->fileInfoColorInformation().hasOutput);
}

void ImageCoreAndMovieTests::testHDRInfoUsesNormalOutput_data()
{
    QTest::addColumn<QString>("fixture");
    QTest::newRow("gain-map") << QString("gain-map.jpg");
    QTest::newRow("raw") << QString("bayer.dng");
}

void ImageCoreAndMovieTests::testHDRInfoUsesNormalOutput()
{
    QFETCH(QString, fixture);
    SourceLanguageTranslator english;
    QVERIFY(QCoreApplication::installTranslator(&english));
    const auto translateGuard = qScopeGuard([&] { QCoreApplication::removeTranslator(&english); });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindow = qScopeGuard([&] {
        window.close();
        qvApp->setQuitOnLastWindowClosed(quitPolicy);
    });
    window.resize(640, 480);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    const auto path = QString::fromUtf8(FOVELLE_TEST_FIXTURE_DIR) + "/portable-hdr/" + fixture;
    QVERIFY(QFileInfo::exists(path));
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QVERIFY(window.getCurrentFileDetails().isNativeHDRLoaded);
    view->nativePresentation().setHDRPresentationActive(true);
    QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 5000);
    const auto normal = view->colorInformation();
    QVERIFY(!normal.outputSpace.isEmpty());
    QVERIFY(!normal.preview);
    window.showFileInfo();
    auto *dialog = window.findChild<QVInfoDialog *>();
    QVERIFY(dialog);
    auto *output = dialog->findChild<QLabel *>("outputColorSpaceLabel");
    QVERIFY(output);
    for (int round = 0; round < 2; ++round) {
        // Use the production loss-of-key-window entry point, independent of
        // which window a CI desktop happens to leave focused.
        view->nativePresentation().setHDRPresentationActive(false);
        QTRY_COMPARE_WITH_TIMEOUT(
                view->nativePresentation().nativeMetalRendererDiagnostics().presentedHDRBlend,
                0.0F, 3000);
        QCOMPARE(output->text(), normal.outputSpace);
        QVERIFY(view->colorInformation().nativeOutput);
        QVERIFY(!view->colorInformation().preview);
        QCOMPARE(view->colorInformation().source.iccData, normal.source.iccData);
        dialog->close();
        view->nativePresentation().setHDRPresentationActive(true);
        QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 5000);
        window.showFileInfo();
    }
    // Do not freeze the dialog at the original HDR image.
    QTemporaryDir dir;
    const auto xpmPath = createXpmTestFile(dir, "replacement", Qt::blue, QSize(20, 20));
    QVERIFY(!xpmPath.isEmpty());
    window.openFile(xpmPath);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), xpmPath,
                              5000);
    QVERIFY(!window.getCurrentFileDetails().isNativeHDRLoaded);
    QVERIFY(window.getCurrentFileDetails().isNativeSDRLoaded);
    QTRY_VERIFY_WITH_TIMEOUT(view->colorInformation().nativeOutput, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(output->text(), view->colorInformation().outputSpace, 2000);
    QVERIFY(!view->colorInformation().preview);
    QVERIFY(view->colorInformation().source.iccData.isEmpty());
    view->closeImage();
    QTRY_VERIFY_WITH_TIMEOUT(output->isHidden(), 2000);
    QCOMPARE(view->colorInformation().source.iccState, QvColor::ICCState::Unknown);
}

void ImageCoreAndMovieTests::testColorInformationFollowsPresentation()
{
    ScopedOptionValues options(
            { { "colorspaceconversion", static_cast<int>(Qv::ColorSpaceConversion::SRgb) } });
    QTemporaryDir dir;
    QImage image(80, 60, QImage::Format_RGB32);
    image.fill(Qt::red);
    image.setColorSpace(QColorSpace::DisplayP3);
    const auto path = dir.filePath("p3.png");
    QVERIFY(image.save(path));
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const bool quitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto closeWindow = qScopeGuard([&]() {
        window.close();
        qvApp->setQuitOnLastWindowClosed(quitPolicy);
    });
    window.show();
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    const auto presentedSDR = [view] {
        const auto state = view->nativePresentation().nativeMetalRendererDiagnostics();
        return state.sdrImageActive && state.firstFramePresented && !state.holdingPreviousFrame;
    };
    const auto metalSpace = QStringLiteral("Extended Linear Display P3");
    window.openFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), path,
                              5000);
    QTRY_VERIFY_WITH_TIMEOUT(presentedSDR(), 5000);
    const auto p3 = view->colorInformation();
    QCOMPARE(p3.source.iccState, QvColor::ICCState::Embedded);
    QCOMPARE(QColorSpace::fromIccProfile(p3.source.iccData), QColorSpace(QColorSpace::DisplayP3));
    QVERIFY(p3.nativeOutput && !p3.preview);
    QCOMPARE(p3.outputSpace, metalSpace);

    window.showFileInfo();
    const auto *info = window.findChild<QVInfoDialog *>();
    QVERIFY(info && info->isVisible());
    const auto *icc = info->findChild<QLabel *>("iccProfileLabel");
    const auto *output = info->findChild<QLabel *>("outputColorSpaceLabel");
    QVERIFY(icc && output);
    const auto &description = p3.source.profileDescription.isEmpty() ? p3.source.spaceName
                                                                     : p3.source.profileDescription;
    QVERIFY(!description.isEmpty() && icc->text().contains(description));
    QCOMPARE(output->text(), metalSpace);

    // Qt decodes XPM, but the file loader promotes a static raster to native SDR.
    // Check the path and frame to exclude both the old P3 image and the Qt preview.
    const auto xpm = createXpmTestFile(dir, "qt", Qt::blue, QSize(20, 20));
    QVERIFY(!xpm.isEmpty());
    window.openFile(xpm);
    QTRY_COMPARE_WITH_TIMEOUT(view->getCurrentFileDetails().fileInfo.absoluteFilePath(), xpm, 5000);
    QVERIFY(view->getCurrentFileDetails().isNativeSDRLoaded);
    QTRY_VERIFY_WITH_TIMEOUT(presentedSDR(), 5000);
    const auto xpmInfo = view->colorInformation();
    QVERIFY(xpmInfo.nativeOutput && !xpmInfo.preview);
    QCOMPARE(xpmInfo.outputSpace, metalSpace);
    QCOMPARE(xpmInfo.source.iccState, QvColor::ICCState::Unknown);
    QVERIFY(xpmInfo.source.iccData.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(icc->text(), QVInfoDialog::tr("Unknown"), 2000);
    QTRY_COMPARE_WITH_TIMEOUT(output->text(), metalSpace, 2000);

    // The same pixels without a file URL bypass native promotion and exercise Qt output.
    QMimeData data;
    data.setImageData(QImage(xpm));
    QVERIFY(view->loadMimeData(&data));
    const auto &details = view->getCurrentFileDetails();
    QVERIFY(details.isPixmapLoaded && details.fileInfo.filePath().isEmpty());
    QVERIFY(!details.isNativeSDRLoaded && !details.isNativeHDRLoaded);
    QCOMPARE(details.actualColorSpace, QColorSpace(QColorSpace::SRgb));
    const auto raster = view->colorInformation();
    QVERIFY(raster.hasOutput && !raster.nativeOutput && !raster.preview);
    QCOMPARE(raster.outputSpace, QStringLiteral("sRGB"));
    QVERIFY(raster.source.iccData.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(output->text(), QStringLiteral("sRGB"), 2000);
    QVERIFY(output->isVisible());

    view->closeImage();
    QTRY_VERIFY_WITH_TIMEOUT(output->isHidden(), 2000);
    QVERIFY(output->text().isEmpty());
    QVERIFY(!view->colorInformation().hasOutput);
    QCOMPARE(view->colorInformation().source.iccState, QvColor::ICCState::Unknown);
}

// KZ-P2: seed true/false/missing, run real startup migration twice, and
// inspect disk + fresh SettingsManager + UI. Scoped stores/options restored.
void FeatureTests::testKeepZoomSurvivesStartupMigration_data()
{
    QTest::addColumn<int>("stored");
    QTest::newRow("preserve-enabled") << 0;
    QTest::newRow("preserve-disabled") << 1;
    QTest::newRow("new-profile-default") << -1;
}
void FeatureTests::testKeepZoomSurvivesStartupMigration()
{
    QFETCH(int, stored);
    ScopedSettingPreserver marker(QStringLiteral("firstlaunch"));
    const QString revision = QStringLiteral("settingsMigrationRevision");
    ScopedSettingPreserver migratedRevision(revision);
    ScopedOptionValues options({ { "navresetszoom", true }, { "navigationregionsenabled", true } });
    QSettings disk;
    disk.setValue("firstlaunch", true);
    disk.remove(revision);
    if (stored < 0)
        disk.remove("options/navresetszoom");
    else
        disk.setValue("options/navresetszoom", bool(stored));
    disk.sync();
    QCOMPARE(disk.status(), QSettings::NoError);
    for (int startup = 0; startup < 2; ++startup) {
        SettingsManager::migrateOldSettings();
        disk.sync();
        QCOMPARE(disk.status(), QSettings::NoError);
        QCOMPARE(disk.contains("options/navresetszoom"), stored >= 0);
        QCOMPARE(disk.value("options/navresetszoom", true).toBool(), stored != 0);
        SettingsManager fresh;
        QCOMPARE(fresh.getBoolean("navresetszoom"), stored != 0);
        QVOptionsDialog dialog;
        auto *keep = dialog.findChild<QCheckBox *>("keepZoomCheckbox");
        QVERIFY(keep);
        QCOMPARE(keep->isChecked(), stored == 0);
        // Retired policies must still normalize; removing all migration would
        // preserve zoom but fail this independent compatibility assertion.
        QCOMPARE(disk.value("options/navigationregionsenabled").toBool(), false);
    }
}

// KZ-P3: real independent processes share a test-owned persisted store.
// Seed -> GUI enable -> restart read twice -> GUI disable -> restart read.
// Both INI and macOS native backends run; no desktop Fovelle domain is used.
void FeatureTests::testKeepZoomPersistsAcrossProcesses_data()
{
    QTest::addColumn<QString>("backend");
    QTest::newRow("ini-restart") << QStringLiteral("ini");
    QTest::newRow("macos-native-restart") << QStringLiteral("native");
}
void FeatureTests::testKeepZoomPersistsAcrossProcesses()
{
    QFETCH(QString, backend);
    QTemporaryDir store;
    QVERIFY(store.isValid());
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove("FOVELLE_TEST_SUITE");
    environment.remove("FOVELLE_TEST_EVIDENCE_DIR");
    environment.insert("FOVELLE_KEEP_ZOOM_PROBE_BACKEND", backend);
    environment.insert("FOVELLE_KEEP_ZOOM_PROBE_ROOT", store.path());
    environment.insert("FOVELLE_KEEP_ZOOM_PROBE_DOMAIN",
                       QStringLiteral("org.fovelle.keepzoomtest.")
                               + QUuid::createUuid().toString(QUuid::Id128));
    environment.insert("FOVELLE_DISABLE_AUTO_UPDATE_CHECK", "1");
    auto run = [&](const QString &phase, QByteArray &output) {
        QProcess process;
        auto childEnvironment = environment;
        childEnvironment.insert("FOVELLE_KEEP_ZOOM_PROBE_PHASE", phase);
        process.setProcessEnvironment(childEnvironment);
        process.start(QCoreApplication::applicationFilePath(), QStringList{ });
        if (!process.waitForFinished(10000)) {
            process.kill();
            process.waitForFinished(1000);
            output = process.errorString().toUtf8();
            return false;
        }
        output = process.readAllStandardOutput();
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            output += process.readAllStandardError();
            return false;
        }
        return true;
    };
    const auto cleanup = qScopeGuard([&]() {
        QByteArray ignored;
        run("cleanup", ignored);
    });
    QByteArray output;
    for (const auto &step : QList<QPair<QString, bool>>{ { "seed", false },
                                                         { "enable", true },
                                                         { "read", true },
                                                         { "read", true },
                                                         { "disable", false },
                                                         { "read", false } }) {
        QVERIFY2(run(step.first, output), output.constData());
        const auto object = QJsonDocument::fromJson(output).object();
        QVERIFY2(object.contains("checked"), output.constData());
        qInfo().noquote() << "KEEP_ZOOM_RESTART" << backend << step.first
                          << "checked=" << object.value("checked").toBool()
                          << "storedReset=" << object.value("storedReset").toBool();
        QCOMPARE(object.value("checked").toBool(), step.second);
        QCOMPARE(object.value("storedReset").toBool(), !step.second);
        QCOMPARE(object.value("managerReset").toBool(), !step.second);
        QCOMPARE(object.value("status").toInt(), int(QSettings::NoError));
    }
}

static int runKeepZoomPersistenceProbe(const QString &phase)
{
    QVOptionsDialog dialog;
    auto *keep = dialog.findChild<QCheckBox *>("keepZoomCheckbox");
    if (!keep)
        return 4;
    if (phase == QStringLiteral("enable") && !keep->isChecked())
        keep->click();
    else if (phase == QStringLiteral("disable") && keep->isChecked())
        keep->click();
    else if (phase != QStringLiteral("enable") && phase != QStringLiteral("disable")
             && phase != QStringLiteral("seed") && phase != QStringLiteral("read"))
        return 2;
    QSettings disk;
    disk.sync();
    const QJsonObject result{ { "checked", keep->isChecked() },
                              { "storedReset", disk.value("options/navresetszoom", true).toBool() },
                              { "managerReset",
                                qvApp->getSettingsManager().getBoolean("navresetszoom") },
                              { "status", int(disk.status()) } };
    QTextStream(stdout) << QJsonDocument(result).toJson(QJsonDocument::Compact) << Qt::endl;
    return disk.status() == QSettings::NoError ? 0 : 3;
}
