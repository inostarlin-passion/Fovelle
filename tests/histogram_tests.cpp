#include "histogrampanel.h"
#include "nativeimagepresentation.h"
#include "cocoaimagedecoder.h"
#include "cocoawindow.h"
#include <QScrollBar>
#include "qvapplication.h"
#include "qvcomparison.h"
#include <QAccessible>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSemaphore>
#include <QTranslator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QProcess>
#include <QBuffer>
#include <QtTest>
#include <cmath>
#include <limits>
#include <new>

using namespace Histogram;
Result tileHistogram(int scenario);
bool histogramWindowTransition(QWidget *owner, Qt::WindowState state);
bool histogramOnActiveSpace(QWidget *panel);

namespace {
const QString preferencesRoot = qEnvironmentVariable("FOVELLE_HISTOGRAM_TEST_PREFERENCES");
QImage solid(Qt::GlobalColor color, QSize size = { 4, 3 })
{
    QImage image(size, QImage::Format_RGBA8888);
    image.setColorSpace(QColorSpace::SRgb);
    image.fill(color);
    return image;
}

Result scan(const QImage &image)
{
    Source source;
    source.description.key.status = Status::Ready;
    source.pixels = image;
    return calculate(source);
}

QImage strip(std::initializer_list<QRgb> values)
{
    QImage image(int(values.size()), 1, QImage::Format_ARGB32);
    std::copy(values.begin(), values.end(), reinterpret_cast<QRgb *>(image.bits()));
    return image;
}

QString labels(QWidget *widget)
{
    QStringList text;
    for (auto *label : widget->findChildren<QLabel *>())
        text << label->text();
    return text.join(" ");
}
} // namespace

class TestApplication final : public QVApplication
{
public:
    using QVApplication::QVApplication;
    QList<double> dispatches;
    bool notify(QObject *receiver, QEvent *event) override
    {
        if (event->type() != QEvent::Timer || receiver->objectName() != "histogramDispatch")
            return QVApplication::notify(receiver, event);
        QElapsedTimer timer;
        timer.start();
        const auto handled = QVApplication::notify(receiver, event);
        dispatches.append(timer.nsecsElapsed() / 1.e6);
        return handled;
    }
};

class HistogramTests final : public QObject
{
    Q_OBJECT
private slots:
    void init()
    {
        if (preferencesRoot.isEmpty())
            QSettings().remove("histogram");
    }

    void examples()
    {
        const auto r = qRgb(255, 0, 0), g = qRgb(0, 255, 0), b = qRgb(0, 0, 255);
        const auto sample = scan(strip({ r, g, b, qRgb(128, 128, 128) }));
        QVERIFY(sample.complete());
        QCOMPARE(sample.count, 4);
        for (int c = 0; c < 3; ++c) {
            QCOMPARE(sample.bins[c][0], 2);
            QCOMPARE(sample.bins[c][128], 1);
            QCOMPARE(sample.bins[c][255], 1);
        }
        for (int bin : { 76, 127, 128, 220 })
            QCOMPARE(sample.bins[Luminance][bin], 1);
        const auto bw = scan(strip({ qRgb(0, 0, 0), qRgb(255, 255, 255) }));
        const auto rc = scan(strip({ r, qRgb(0, 255, 255) }));
        for (int c = 0; c < 3; ++c)
            QVERIFY(bw.bins[c] == rc.bins[c]);
        QCOMPARE(bw.bins[Luminance][0], 1);
        QCOMPARE(bw.bins[Luminance][255], 1);
        QCOMPARE(rc.bins[Luminance][127], 1);
        QCOMPARE(rc.bins[Luminance][229], 1);
        const auto endpoints = scan(strip({ qRgb(1, 0, 0), qRgb(254, 255, 255) }));
        QCOMPARE(endpoints.bins[Luminance][0], 1);
        QCOMPARE(endpoints.bins[Luminance][255], 1);
    }

    void precision()
    {
        QImage gray(256, 256, QImage::Format_Grayscale16);
        QImage ramp(256, 1, QImage::Format_Grayscale8);
        for (int i = 0; i < 65536; ++i)
            reinterpret_cast<quint16 *>(gray.bits())[i] = i;
        for (int i = 0; i < 256; ++i)
            ramp.bits()[i] = i;
        const auto all = scan(gray);
        QVERIFY(all.complete());
        for (const auto &bins : all.bins)
            for (int i = 0; i < 256; ++i)
                QCOMPARE(bins[i], i == 0 || i == 255 ? 129 : 257);
        const auto eight = scan(ramp);
        for (const auto &bins : eight.bins)
            for (auto n : bins)
                QCOMPARE(n, 1);
        QImage image(1, 1, QImage::Format_RGBA64);
        *reinterpret_cast<QRgba64 *>(image.bits()) = QRgba64::fromRgba64(129, 128, 65535, 1);
        const auto high = scan(image);
        QCOMPARE(high.count, 1);
        QCOMPARE(high.bins[Red][1], 1);
        QCOMPARE(high.bins[Green][0], 1);
        QCOMPARE(high.bins[Blue][255], 1);
    }

    void rgbCube()
    {
        double linear[256];
        for (int i = 0; i < 256; ++i) {
            const double s = i / 255.;
            linear[i] = s <= .04045 ? s / 12.92 : std::pow((s + .055) / 1.055, 2.4);
        }
        QImage plane(256, 256, QImage::Format_RGB32);
        for (int r = 0; r < 256; ++r) {
            std::array<quint64, 256> expected{ };
            for (int g = 0; g < 256; ++g) {
                auto *row = reinterpret_cast<QRgb *>(plane.scanLine(g));
                for (int b = 0; b < 256; ++b) {
                    row[b] = qRgb(r, g, b);
                    const double y = .2126 * linear[r] + .7152 * linear[g] + .0722 * linear[b];
                    const double encoded =
                            y <= .0031308 ? 12.92 * y : 1.055 * std::pow(y, 1. / 2.4) - .055;
                    ++expected[int(encoded * 255 + .5)];
                }
            }
            const auto actual = scan(plane);
            QVERIFY(actual.bins[Luminance] == expected);
            QCOMPARE(actual.bins[Red][r], 65536);
        }
    }

    void alphaAndColor()
    {
        const auto clear = scan(solid(Qt::transparent));
        QCOMPARE(clear.status, Status::Transparent);
        QCOMPARE(clear.skipped, 12);
        quint32 padded[] = { qRgba(128, 0, 0, 128), 0, 0xffffffff, 0, 0, 0xffffffff };
        QImage image(reinterpret_cast<uchar *>(padded), 2, 2, 12,
                     QImage::Format_ARGB32_Premultiplied);
        const auto one = scan(image);
        QVERIFY(one.description.assumed);
        QCOMPARE(one.count, 1);
        QCOMPARE(one.skipped, 3);
        QCOMPARE(one.bins[Red][255], 1);
        QCOMPARE(one.bins[Green][0], 1);
        QCOMPARE(one.bins[Blue][0], 1);
        QCOMPARE(one.bins[Luminance][127], 1);
        QImage floating(1, 1, QImage::Format_RGBA32FPx4);
        floating.fill(Qt::white);
        reinterpret_cast<float *>(floating.bits())[0] = NAN;
        QCOMPARE(scan(floating).status, Status::ColorError);
        QCOMPARE(scan(QImage(1, 1, QImage::Format_CMYK8888)).status, Status::ColorError);
        auto p3 = solid(Qt::red);
        p3.fill(QColor(181, 114, 93));
        p3.setColorSpace(QColorSpace::DisplayP3);
        const auto converted = scan(p3);
        QVERIFY(converted.complete());
        QVERIFY(!converted.description.assumed);
        Source native;
        native.description.key.status = Status::Ready;
        native.description.size = p3.size();
        native.sdr = QVCocoaFunctions::createSDRImage(p3, false);
        const auto ci = calculate(native);
        QVERIFY(ci.complete());
        for (int c = 0; c < 4; ++c) {
            const auto peak = [c](const Result &result) {
                const auto &bins = result.bins[c];
                return std::max_element(bins.begin(), bins.end()) - bins.begin();
            };
            QVERIFY(qAbs(peak(ci) - peak(converted)) <= 1);
        }
    }

    void tiles()
    {
        const auto full = tileHistogram(0), tiled = tileHistogram(1);
        QVERIFY(full.complete());
        QVERIFY(tiled.complete());
        QCOMPARE(tiled.count, 4);
        QCOMPARE(tiled.bins[Red][255], 1);
        QVERIFY(full.bins == tiled.bins);
        QVERIFY(full.bins
                == scan(strip({ qRgb(0, 0, 0), qRgb(255, 0, 0), qRgb(0, 0, 255), qRgb(0, 255, 0) }))
                           .bins);
        for (int scenario : { 2, 3, 4 }) {
            const auto failed = tileHistogram(scenario);
            QCOMPARE(failed.status, Status::Failed);
            QCOMPARE(failed.count, 0);
        }
    }

    void admission()
    {
        Source source;
        source.description.key.status = Status::Ready;
        source.pixels = solid(Qt::blue, { 1025, 513 });
        int calls = 0;
        QCOMPARE(calculate(source, [&] { return ++calls > 12; }).status, Status::Canceled);
        const auto headroom = QvImage::speculativeHeadroom();
        auto reservation = QvImage::reserveResources(headroom, true);
        QVERIFY(reservation);
        QCOMPARE(QvImage::speculativeHeadroom(), 0);
        QVERIFY(!QvImage::reserveResources(1, false));
        const auto foreground = calculate(source);
        QCOMPARE(foreground.status, Status::Ready);
        QVERIFY(foreground.complete());
        QCOMPARE(foreground.bins[Blue][255], 1025 * 513);
        QVERIFY(!QvImage::reserveResources(1, false));
        reservation.reset();
        QCOMPARE(QvImage::speculativeHeadroom(), headroom);

        // Inject an allocation failure during accumulation, after some rows
        // have already contributed to the result.
        calls = 0;
        const auto retried = calculate(source, [&] {
            if (++calls == 4)
                throw std::bad_alloc();
            return false;
        });
        QCOMPARE(retried.status, Status::Ready);
        QVERIFY(retried.bins == foreground.bins);
        QCOMPARE(retried.count, foreground.count);
        QCOMPARE(QvImage::speculativeHeadroom(), headroom);

        // Saturate accounting only. No pixel buffers of this size are allocated.
        auto full = QvImage::reserveResources(0, true);
        full->resize(std::numeric_limits<quint64>::max());
        const auto refused = calculate(source);
        QCOMPARE(refused.status, Status::Memory);
        QCOMPARE(refused.count, 0);
        full.reset();
        QCOMPARE(QvImage::speculativeHeadroom(), headroom);
    }

    void panel()
    {
        auto white = solid(Qt::white, { 500, 200 });
        white.setPixelColor(0, 0, QColor(128, 128, 128));
        HistogramPanel panel(nullptr, 0, 0);
        panel.show();
        panel.display(scan(white), { });
        auto *chart = panel.findChild<HistogramChart *>();
        auto *mode = panel.findChild<QComboBox *>("histogramMode");
        auto *scale = panel.findChild<QComboBox *>("histogramScale");
        QVERIFY(chart && mode && scale);
        panel.activateWindow();
        chart->setFocus();
        QTRY_VERIFY(chart->hasFocus());
        const auto access = QAccessible::queryAccessibleInterface(chart);
        QVERIFY(access && access->valueInterface());
        QCOMPARE(access->valueInterface()->maximumValue().toInt(), 255);
        qInfo() << "focus selection" << chart->selection() << "ring"
                << chart->testAttribute(Qt::WA_MacShowFocusRect);
        QCOMPARE(chart->selection(), -1);
        QVERIFY(!chart->testAttribute(Qt::WA_MacShowFocusRect));
        const auto focused = chart->grab().toImage();
        mode->setFocus();
        QCOMPARE(chart->grab().toImage(), focused);
        chart->setFocus();
        const auto move = [chart](QPoint point) {
            QMouseEvent event(QEvent::MouseMove, point, chart->mapToGlobal(point), Qt::NoButton,
                              Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(chart, &event);
        };
        move({ 75, 40 });
        QCOMPARE(chart->selection(), chart->binAt(75));
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(chart, &leave);
        QCOMPARE(chart->selection(), -1);
        move({ 90, 40 });
        QCOMPARE(chart->selection(), chart->binAt(90));
        mode->setCurrentIndex(1);
        QCOMPARE(chart->selection(), -1);
        mode->setCurrentIndex(0);
        QTest::keyClick(chart, Qt::Key_Home);
        const auto before = chart->grab().toImage();
        scale->setCurrentIndex(1);
        QVERIFY(chart->grab().toImage() != before);
        chart->setValue(128);
        QVERIFY(labels(&panel).contains("<0.01%"));
        QTest::keyClick(chart, Qt::Key_End);
        QCOMPARE(chart->selection(), 255);
        QVERIFY(labels(&panel).contains(">99.99%"));
        QTest::keyClick(chart, Qt::Key_Home);
        QCOMPARE(chart->selection(), 0);
        QTest::keyClick(chart, Qt::Key_Right);
        QCOMPARE(chart->selection(), 1);
        QTest::keyClick(chart, Qt::Key_Space);
        mode->setFocus();
        scale->setCurrentIndex(0);
        QApplication::sendEvent(chart, &leave);
        QCOMPARE(chart->selection(), 1);
        for (int i = 0; i < 256; ++i)
            QCOMPARE(chart->binAt(3 + (i + .5) * (chart->width() - 6) / 256), i);
        QCOMPARE(chart->binAt(chart->width()), 255);
        QTest::mouseClick(chart, Qt::LeftButton, Qt::NoModifier, QPoint(50, 40));
        QTest::mouseClick(chart, Qt::LeftButton, Qt::NoModifier, QPoint(75, 40));
        QCOMPARE(chart->selection(), chart->binAt(75));
        panel.findChildren<QPushButton *>().at(1)->click();
        QCOMPARE(chart->selection(), 255);
        mode->setFocus();
        panel.setLayoutDirection(Qt::RightToLeft);
        QCOMPARE(chart->layoutDirection(), Qt::LeftToRight);
        mode->setCurrentIndex(1);
        QCOMPARE(panel.result().count, 100000);
        panel.display(scan(solid(Qt::blue)), { });
        QCOMPARE(chart->selection(), -1);
        QVERIFY(!labels(&panel).contains("99.99"));
        if (qEnvironmentVariableIsSet("FOVELLE_HISTOGRAM_CAPTURE")) {
            panel.setLayoutDirection(Qt::LeftToRight);
            mode->setCurrentIndex(0);
            panel.display(scan(QImage(FOVELLE_FIXTURES "focus_transparency.png")), { });
            panel.grab().save(qEnvironmentVariable("FOVELLE_HISTOGRAM_CAPTURE"));
        }
    }

    void inspectorFocus()
    {
        MainWindow window;
        window.show();
        window.activateWindow();
        window.openFile(FOVELLE_FIXTURES "portable-hdr/gain-map.jpg");
        auto *view = window.findChild<QVGraphicsView *>("graphicsView");
        const auto frame = [&] {
            return view->nativePresentation().nativeMetalRendererDiagnostics();
        };
        QTRY_VERIFY(window.isActiveWindow() && frame().firstFramePresented);
        window.toggleHistogram();
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        QTRY_COMPARE(panel->result().status, Status::Ready);
        QTest::qWait(900);
        const auto initial = frame();
        QVERIFY(initial.presentationActiveRequested);
        qInfo() << "initial HDR" << initial.presentedHDRBlend << initial.presentedHeadroom;
        panel->activateWindow();
        QTRY_VERIFY(panel->isActiveWindow());
        const auto controls = panel->findChildren<QComboBox *>();
        QCOMPARE(controls.size(), 2);
        for (auto *combo : controls) {
            combo->setFocus();
            combo->showPopup();
            QTest::qWait(450);
            const auto during = frame();
            const bool opened = QApplication::activePopupWidget() != nullptr;
            qInfo() << combo->objectName() << "popup" << QApplication::activePopupWidget() << "HDR"
                    << during.presentationActiveRequested << during.presentedHDRBlend
                    << during.presentedHeadroom;
            combo->setCurrentIndex(1);
            combo->hidePopup();
            QTest::qWait(350);
            QVERIFY(opened);
            QVERIFY(during.presentationActiveRequested);
            QVERIFY(frame().presentationActiveRequested);
            QVERIFY(during.presentedHDRBlend + .01f >= initial.presentedHDRBlend);
            QVERIFY(frame().presentedHDRBlend + .01f >= initial.presentedHDRBlend);
            QCOMPARE(panel->findChild<HistogramChart *>()->selection(), -1);
        }
        // Committing a new image while the inspector is key must use the same
        // activation rule as the original transfer of keyboard focus.
        window.openFile(FOVELLE_FIXTURES "portable-hdr/bayer.dng");
        QTRY_VERIFY(view->histogramSource().description.raw && frame().firstFramePresented);
        QTRY_VERIFY(frame().presentationActiveRequested);
        MainWindow other;
        other.show();
        other.activateWindow();
        QTRY_VERIFY(other.isActiveWindow());
        QTRY_VERIFY(!frame().presentationActiveRequested);
        window.activateWindow();
        QTRY_VERIFY(frame().presentationActiveRequested);
    }

    void picture_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<bool>("openFirst");
        QTest::newRow("png") << QString() << false;
        QTest::newRow("hdr") << QString(FOVELLE_FIXTURES "portable-hdr/gain-map.jpg") << false;
        QTest::newRow("hdr-open") << QString(FOVELLE_FIXTURES "portable-hdr/gain-map.jpg") << true;
        if (qEnvironmentVariableIsSet("FOVELLE_HISTOGRAM_SAMPLE")) {
            const auto file = qEnvironmentVariable("FOVELLE_HISTOGRAM_SAMPLE");
            QTest::newRow("sample") << file << false;
            QTest::newRow("sample-open") << file << true;
        }
    }

    void picture()
    {
        QFETCH(QString, file);
        QFETCH(bool, openFirst);
        QTemporaryDir dir;
        if (file.isEmpty()) {
            file = dir.filePath("test.png");
            QVERIFY(solid(Qt::red, { 1000, 700 }).save(file));
        }
        MainWindow window;
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        QvImage::ResourceReservation occupied;
        if (openFirst) {
            window.toggleHistogram();
            occupied = QvImage::reserveResources(QvImage::speculativeHeadroom(), true);
            QCOMPARE(QvImage::speculativeHeadroom(), 0);
        }
        window.openFile(file);
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 30000);
        auto *view = window.findChild<QVGraphicsView *>("graphicsView");
        QVERIFY(view);
        const auto frame = [&] {
            return view->nativePresentation().nativeMetalRendererDiagnostics();
        };
        QTRY_VERIFY_WITH_TIMEOUT(frame().firstFramePresented, 30000);
        const auto key = view->histogramKey();
        const auto source = view->histogramSource();
        const auto size = source.description.size;
        if (source.hdr)
            qInfo() << "source" << source.hdr->metadata().sourceKind;
        if (qstrcmp(QTest::currentDataTag(), "sample") == 0)
            QTest::qWait(4500); // Include lazy HDR surfaces and neighboring file preloads.
        qInfo() << "input" << size << "headroom" << QvImage::speculativeHeadroom() << "pressure"
                << QvImage::underMemoryPressure();

        // A covered CALayer can still report a successful first frame. Check
        // the native widget hierarchy and optionally the composited pixels.
        const auto visible = [&] {
            if (!view->isVisible() || window.centralWidget()->internalWinId()
                || !frame().firstFramePresented || frame().layerOpacity != 1.f)
                return false;
            if (!qEnvironmentVariableIsSet("FOVELLE_HISTOGRAM_PIXELS"))
                return true;
            const auto grab = window.screen()->grabWindow(window.winId()).toImage();
            if (grab.isNull())
                return false;
            const auto center = grab.pixelColor(grab.rect().center());
            qInfo() << "window center" << center;
            if (qstrcmp(QTest::currentDataTag(), "png") == 0)
                return center.red() > 190 && center.green() < 90 && center.blue() < 90;
            // HDR brightness can change when focus moves to the panel. Look
            // for contrast across the image instead of comparing exact values.
            int low = 255, high = 0;
            for (int i = 1; i < 16; ++i) {
                const int y = qGray(grab.pixel(i * grab.width() / 16, grab.height() / 2));
                low = qMin(low, y);
                high = qMax(high, y);
            }
            return high - low > 15;
        };
        QTRY_VERIFY(visible());
        if (!openFirst)
            window.toggleHistogram();
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        QTRY_VERIFY_WITH_TIMEOUT(panel->result().status != Status::Loading, 60000);
        const auto &result = panel->result();
        qInfo() << "output" << result.description.size << "count" << result.count << "skipped"
                << result.skipped << "preview" << result.description.preview << "headroom"
                << QvImage::speculativeHeadroom();
        QCOMPARE(result.status, Status::Ready);
        QVERIFY(result.complete());
        QCOMPARE(result.description.size, size);
        QVERIFY(result.description.key == key);
        QVERIFY(panel->isVisible());
        QTest::qWait(250);
        QVERIFY(visible());
        panel->activateWindow();
        panel->findChild<QComboBox *>("histogramMode")->setCurrentIndex(1);
        QTRY_VERIFY(panel->isActiveWindow());
        QTest::qWait(300);
        QVERIFY(visible());
        panel->close();
        QTRY_VERIFY(!panel->isVisible());
        QVERIFY(visible());
        QVERIFY(view->histogramKey() == key);
    }

    void window()
    {
        MainWindow window;
        window.show();
        window.activateWindow();
        auto *view = window.findChild<QVGraphicsView *>("graphicsView");
        QVERIFY(view);
        auto &core = view->thumbnailImageCore();
        core.loadClipboardImage(solid(Qt::red));
        view->setFocus();
        QTRY_VERIFY(window.isActiveWindow());
        QLineEdit input(&window);
        input.show();
        input.setFocus();
        QTest::keyClick(&input, Qt::Key_H);
        QCOMPARE(input.text(), QString("h"));
        input.hide();
        view->setFocus();
        QVERIFY(!window.findChild<HistogramPanel *>());
        QTest::keyClick(view, Qt::Key_H);
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        QTRY_COMPARE(panel->result().status, Status::Ready);
        QCOMPARE(panel->result().bins[Luminance][127], 12);
        window.getContextMenuForTesting();
        const auto actions =
                qvApp->getActionManager().getAllClonesOfAction("togglehistogram", &window);
        QCOMPARE(actions.size(), 2);
        for (auto *action : actions)
            QCOMPARE(action->text(), QString("Hide Histogram"));
        auto *mode = panel->findChild<QComboBox *>("histogramMode");
        mode->setCurrentIndex(1);
        panel->activateWindow();
        mode->setFocus();
        QTest::keyClick(mode, Qt::Key_Escape);
        QTRY_VERIFY(!panel->isVisible());
        QVERIFY(window.isVisible());
        QCOMPARE(panel->result().count, 0);
        actions.first()->trigger();
        QTRY_VERIFY(panel->isVisible());
        QTRY_COMPARE(panel->result().status, Status::Ready);
        panel->close();
        QVERIFY(!QSettings().contains("histogram/visible"));
        window.toggleHistogram();
        QTRY_COMPARE(panel->result().status, Status::Ready);
        {
            MainWindow second;
            second.show();
            second.activateWindow();
            QTRY_VERIFY(second.isActiveWindow());
            QTRY_VERIFY(!panel->isVisible());
            QVERIFY(!second.findChild<HistogramPanel *>());
            second.findChild<QVGraphicsView *>("graphicsView")
                    ->thumbnailImageCore()
                    .loadClipboardImage(solid(Qt::blue));
            QVERIFY(!second.findChild<HistogramPanel *>());
            second.toggleHistogram();
            auto *other = second.findChild<HistogramPanel *>();
            QVERIFY(other);
            QTRY_COMPARE(other->result().status, Status::Ready);
            QCOMPARE(other->result().bins[Luminance][76], 12);
            QCOMPARE(other->findChild<QComboBox *>("histogramMode")->currentIndex(), 1);
            other->findChild<QComboBox *>("histogramMode")->setCurrentIndex(2);
        }
        window.activateWindow();
        QTRY_COMPARE(panel->result().status, Status::Ready);
        QCOMPARE(mode->currentIndex(), 1);
        QCOMPARE(panel->result().bins[Red][255], 12);
        window.toggleHistogram();
    }

    void shortcuts()
    {
        auto &shortcuts = qvApp->getShortcutManager();
        QSettings settings;
        settings.setValue("shortcuts/zoomcustom", QStringList{ "H" });
        shortcuts.updateShortcuts();
        auto *action = qvApp->getActionManager().getAction("togglehistogram");
        QVERIFY(action->shortcuts().isEmpty());
        settings.remove("shortcuts/zoomcustom");
        shortcuts.updateShortcuts();
        QCOMPARE(action->shortcut(), QKeySequence(Qt::Key_H));
    }

    void superseded()
    {
        MainWindow window;
        window.show();
        window.activateWindow();
        auto &core = window.findChild<QVGraphicsView *>("graphicsView")->thumbnailImageCore();
        auto gate = std::make_shared<QSemaphore>();
        QVERIFY(QvAsync::schedule([gate] { gate->tryAcquire(1, 3000); }, 0,
                                  QvAsync::Lane::Histogram));
        core.loadClipboardImage(solid(Qt::red));
        window.toggleHistogram();
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        const auto first = core.histogramKey();
        core.loadClipboardImage(solid(Qt::green));
        core.loadClipboardImage(solid(Qt::red, { 9, 7 }));
        QVERIFY(!(first == core.histogramKey()));
        QTest::qWait(120);
        QCOMPARE(panel->result().count, 0);
        gate->release();
        QTRY_COMPARE(panel->result().count, 63);
        QVERIFY(panel->result().description.key == core.histogramKey());
        for (int i = 0; i < 100; ++i) {
            core.loadClipboardImage(solid(Qt::blue));
            QCOMPARE(panel->result().count, 0);
        }
        core.noteViewportMotion();
        QTest::qWait(85);
        QCOMPARE(panel->result().count, 0);
        QTRY_COMPARE(panel->result().bins[Blue][255], 12);
        window.toggleHistogram();
        const auto &dispatches = static_cast<TestApplication *>(qApp)->dispatches;
        const auto prior = dispatches.size();
        core.loadClipboardImage(solid(Qt::green));
        QTest::qWait(120);
        QCOMPARE(panel->result().count, 0);
        QCOMPARE(dispatches.size(), prior);
    }

    void benchmark()
    {
        if (!qEnvironmentVariableIsSet("FOVELLE_HISTOGRAM_BENCHMARK"))
            QSKIP("Set FOVELLE_HISTOGRAM_BENCHMARK=1 for the Release latency and memory run.");
        MainWindow window;
        window.show();
        window.activateWindow();
        auto &core = window.findChild<QVGraphicsView *>("graphicsView")->thumbnailImageCore();
        window.toggleHistogram();
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        auto *mode = panel->findChild<QComboBox *>("histogramMode");
        for (const auto size : { QSize(3840, 2160), QSize(6000, 4000) }) {
            QImage pixels(size, QImage::Format_RGB32);
            pixels.setColorSpace(QColorSpace::SRgb);
            QRandomGenerator random(4711);
            for (int y = 0; y < size.height(); ++y) {
                auto *row = reinterpret_cast<QRgb *>(pixels.scanLine(y));
                for (int x = 0; x < size.width(); ++x)
                    row[x] = 0xff000000 | random.generate();
            }
            for (bool native : { false, true }) {
                QVImageCore::ReadData source;
                source.dimensions.oriented = size;
                if (native) {
                    source.sdrImage = QVCocoaFunctions::createSDRImage(pixels, false);
                    QVERIFY(source.sdrImage);
                } else {
                    source.image = pixels;
                }
                QList<double> first, repaint, dispatch;
                QElapsedTimer timer;
                for (int i = -5; i < 50; ++i) {
                    core.commitComparisonImage(source);
                    timer.start();
                    while (panel->result().status == Status::Loading && timer.elapsed() < 5000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
                        QThread::usleep(500);
                    }
                    QCOMPARE(panel->result().status, Status::Ready);
                    QCOMPARE(panel->result().count, quint64(size.width()) * size.height());
                    panel->repaint();
                    const double duration = timer.nsecsElapsed() / 1.e6;
                    timer.restart();
                    mode->setCurrentIndex(1 - mode->currentIndex());
                    panel->repaint();
                    const double paintTime = timer.nsecsElapsed() / 1.e6;
                    const auto &samples = static_cast<TestApplication *>(qApp)->dispatches;
                    QVERIFY(!samples.isEmpty());
                    const double dispatchTime = samples.last();
                    if (i >= 0) {
                        first << duration;
                        repaint << paintTime;
                        dispatch << dispatchTime;
                    }
                    qInfo() << "sample" << size << native << i << duration << paintTime
                            << dispatchTime;
                }
                const auto p95 = [](QList<double> values) {
                    std::sort(values.begin(), values.end());
                    return values.at(47);
                };
                qInfo() << "P95" << size << (native ? "CI" : "Qt")
                        << "first, repaint, dispatch (ms)" << p95(first) << p95(repaint)
                        << p95(dispatch);
            }
        }
        window.toggleHistogram();
        core.closeImage();
        const auto headroom = QvImage::speculativeHeadroom();
        QElapsedTimer elapsed;
        const auto large = solid(Qt::white, { 10000, 10000 });
        elapsed.start();
        const auto measurement = scan(large);
        QCOMPARE(measurement.count, 100000000);
        qInfo() << "100 MP Qt white scan (ms)" << elapsed.elapsed();
        QCOMPARE(QvImage::speculativeHeadroom(), headroom);
        core.loadClipboardImage(solid(Qt::blue, { 1024, 768 }));
        const auto baseline = QvImage::speculativeHeadroom();
        for (int i = 0; i < 100; ++i) {
            window.toggleHistogram();
            QTRY_COMPARE(panel->result().count, 786432);
            window.toggleHistogram();
            QTRY_COMPARE(QvImage::speculativeHeadroom(), baseline);
        }
        qInfo() << "100 show/hide lease balance (bytes)"
                << baseline - QvImage::speculativeHeadroom();
    }

    void navigation()
    {
        if (!qEnvironmentVariableIsSet("FOVELLE_HISTOGRAM_BENCHMARK"))
            QSKIP("Opt-in foreground navigation replay.");
        MainWindow window;
        window.resize(900, 650);
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        auto *view = window.findChild<QVGraphicsView *>("graphicsView");
        auto &core = view->thumbnailImageCore();
        const QImage images[] = { solid(Qt::red, { 3840, 2160 }), solid(Qt::blue, { 3840, 2160 }) };
        QList<double> first[2], pan[2];
        bool visible = false;
        for (int run = 0; run < 8; ++run) {
            // ABBA twice, with the same input order and five warmups per batch.
            const int enabled = (run % 4 == 1 || run % 4 == 2);
            if (enabled != visible) {
                window.toggleHistogram();
                visible = enabled;
            }
            QElapsedTimer elapsed;
            for (int i = 0; i < 30; ++i) {
                elapsed.start();
                core.loadClipboardImage(images[i % 2]);
                view->viewport()->repaint();
                const double duration = elapsed.nsecsElapsed() / 1e6;
                if (i >= 5)
                    first[enabled] << duration;
                QCoreApplication::processEvents();
            }
            view->zoomAbsolute(1.5, Qv::CalculateViewportCenterPos);
            auto *bar = view->horizontalScrollBar();
            QVERIFY(bar->maximum() - bar->minimum() > 240);
            bar->setValue(bar->minimum() + 40);
            if (enabled) {
                auto *panel = window.findChild<HistogramPanel *>();
                QVERIFY(panel);
                QTRY_COMPARE(panel->result().status, Status::Ready);
            }
            QTest::qWait(150);
            elapsed.start();
            double previous = 0;
            for (int i = 0; i < 60; ++i) {
                while (elapsed.nsecsElapsed() < i * 16666667LL) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
                    QThread::usleep(250);
                }
                core.noteViewportMotion();
                bar->setValue(bar->value() + 3);
                view->viewport()->repaint();
                const double end = elapsed.nsecsElapsed() / 1.e6;
                if (i >= 5)
                    pan[enabled] << end - previous;
                previous = end;
            }
        }
        const auto p95 = [](QList<double> values) {
            std::sort(values.begin(), values.end());
            return values.at(int(std::ceil(.95 * values.size())) - 1);
        };
        qInfo() << "P95 Qt first repaint (ms) off/on" << first[0].size() << p95(first[0])
                << p95(first[1]);
        qInfo() << "P95 Qt pan interval (ms) off/on" << pan[0].size() << p95(pan[0]) << p95(pan[1]);
    }

    void appearance()
    {
        HistogramPanel panel(nullptr, 0, 0);
        panel.show();
        panel.display(scan(solid(Qt::red)), { });
        auto *chart = panel.findChild<HistogramChart *>();
        QVERIFY(chart);
        const auto restore =
                qScopeGuard([] { QVCocoaFunctions::setApplicationTheme(Qv::Theme::Dark); });
        for (auto theme : { Qv::Theme::Light, Qv::Theme::Dark }) {
            QVCocoaFunctions::setApplicationTheme(theme);
            QTRY_COMPARE(panel.palette().window().color().lightness() > 128,
                         theme == Qv::Theme::Light);
            const auto grab = chart->grab();
            qInfo() << "chart DPR, light palette" << grab.devicePixelRatio()
                    << (theme == Qv::Theme::Light);
            QVERIFY(!grab.isNull());
            QCOMPARE(chart->binAt(3), 0);
            QCOMPARE(chart->binAt(chart->width() - 3), 255);
            QCOMPARE(panel.result().bins[Red][255], 12);
        }
    }

    void sources()
    {
        QTemporaryDir dir;
        QVImageCore core;
        QFile svg(dir.filePath("shape.svg"));
        QVERIFY(svg.open(QIODevice::WriteOnly));
        svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='5' height='3'><rect width='5' "
                  "height='3'/></svg>");
        svg.close();
        core.loadFile(svg.fileName());
        QTRY_COMPARE(core.histogramKey().status, Status::Vector);

        const QString path = dir.filePath("download.png");
        QVERIFY(solid(Qt::green).save(path));
        auto owner = std::make_shared<int>(0);
        std::weak_ptr<int> weak = owner;
        core.loadFile(path, false, { }, false, owner);
        owner.reset();
        QTRY_COMPARE(core.histogramKey().status, Status::Ready);
        auto source = core.histogramSource();
        QVERIFY(source.lifetime);
        core.closeImage();
        QVERIFY(!weak.expired());
        QCOMPARE(calculate(source).bins[Green][255], 12);
        source = { };
        QTRY_VERIFY(weak.expired());

        QImage high(513, 3, QImage::Format_RGBA64);
        high.setColorSpace(QColorSpace::SRgb);
        high.fill(Qt::white);
        const auto tiff = dir.filePath("high.tiff");
        QVERIFY(high.save(tiff, "TIFF"));
        core.loadFile(tiff);
        QTRY_COMPARE(core.histogramKey().status, Status::Ready);
        const auto highSource = core.histogramSource();
        QCOMPARE(highSource.description.size, high.size());
        QCOMPARE(calculate(highSource).bins[Luminance][255], 1539);

        QVImageCore::ReadData raw;
        raw.image = solid(Qt::white);
        raw.hdrMetadata.isRaw = true;
        raw.hdrMetadata.usedRawJpegPreview = true;
        raw.dimensions.oriented = raw.image.size();
        core.commitComparisonImage(raw);
        QVERIFY(core.histogramSource().description.preview);
        raw.hdrMetadata.usedRawJpegPreview = false;
        raw.hdrMetadata.usesProcessedRawPreview = true;
        core.commitComparisonImage(raw);
        QVERIFY(core.histogramSource().description.preview);
        raw.hdrMetadata = { };
        raw.image.setColorSpace({ });
        raw.sourceColor.iccState = QvColor::ICCState::Invalid;
        core.commitComparisonImage(raw);
        QCOMPARE(calculate(core.histogramSource()).status, Status::ColorError);
    }

    void languages()
    {
#ifdef FOVELLE_CATALOGS
        for (const auto &lang : { "zh_Hans", "zh_Hant", "ja", "es" }) {
            QTranslator translator;
            QVERIFY(translator.load(QString(FOVELLE_CATALOGS "qview_") + lang + ".qm"));
            QCoreApplication::installTranslator(&translator);
            HistogramPanel panel(nullptr, 0, 0);
            auto sample = scan(solid(Qt::blue));
            sample.description.name = QString(200, 'a') + ".png";
            sample.description.raw = sample.description.preview = sample.description.mapped = true;
            panel.display(sample, { });
            panel.show();
            QCoreApplication::processEvents();
            QVERIFY(panel.windowTitle() != "Histogram");
            auto *mode = panel.findChild<QComboBox *>("histogramMode");
            auto *chart = panel.findChild<HistogramChart *>();
            for (int i = 0; i < 5; ++i) {
                mode->setCurrentIndex(i);
                chart->pin(255);
                QCoreApplication::processEvents();
                QVERIFY(chart->width() >= 262 && chart->height() >= 139);
                QVERIFY(labels(&panel).contains("100%") || i == 1 || i == 2 || i == 3);
                QVERIFY(chart->accessibleName().contains(sample.description.name));
            }
            QCoreApplication::removeTranslator(&translator);
        }
#endif
    }

    void destroyed()
    {
        auto gate = std::make_shared<QSemaphore>();
        QVERIFY(QvAsync::schedule([gate] { gate->tryAcquire(1, 3000); }, 0,
                                  QvAsync::Lane::Histogram));
        {
            MainWindow window;
            window.show();
            window.activateWindow();
            auto *view = window.findChild<QVGraphicsView *>("graphicsView");
            view->thumbnailImageCore().loadClipboardImage(solid(Qt::red));
            window.toggleHistogram();
        }
        gate->release();
        MainWindow next;
        next.show();
        next.activateWindow();
        auto *view = next.findChild<QVGraphicsView *>("graphicsView");
        view->thumbnailImageCore().loadClipboardImage(solid(Qt::green));
        QTRY_VERIFY(next.isActiveWindow());
        QVERIFY(!next.findChild<HistogramPanel *>());
        next.toggleHistogram();
        QTRY_VERIFY(next.findChild<HistogramPanel *>());
        auto *panel = next.findChild<HistogramPanel *>();
        QTRY_COMPARE(panel->result().bins[Green][255], 12);
        QTRY_VERIFY(next.windowHandle()->isExposed());
        QVERIFY(histogramWindowTransition(&next, Qt::WindowMinimized));
        QTRY_VERIFY(!panel->isVisible());
        QVERIFY(histogramWindowTransition(&next, Qt::WindowNoState));
        next.activateWindow();
        QTRY_VERIFY(next.windowHandle()->isExposed());
        QTRY_VERIFY(!next.isMinimized());
        QTRY_VERIFY(panel->isVisible());
        QTRY_COMPARE(panel->result().bins[Green][255], 12);
        if (qEnvironmentVariableIsSet("FOVELLE_HISTOGRAM_FULLSCREEN")) {
            QVERIFY(histogramWindowTransition(&next, Qt::WindowFullScreen));
            QTRY_VERIFY(histogramOnActiveSpace(panel));
            QTRY_COMPARE(panel->result().bins[Green][255], 12);
            QVERIFY(histogramWindowTransition(&next, Qt::WindowNoState));
        }
        panel->activateWindow();
        auto *mode = panel->findChild<QComboBox *>("histogramMode");
        mode->setFocus();
        QTest::keyClick(mode, Qt::Key_H);
        QTRY_VERIFY(!panel->isVisible());
    }

    void files()
    {
        QVImageCore core;
        for (const auto *file : { "portable-hdr/bayer.dng", "portable-hdr/gain-map.jpg",
                                  "heif-display/PQ-collection.heic", "remediation.gif" }) {
            core.loadFile(QString(FOVELLE_FIXTURES) + file);
            QTRY_VERIFY(core.histogramKey().status != Status::Loading);
            QVERIFY2(core.getCurrentFileDetails().isPixmapLoaded, file);
            if (core.histogramKey().status == Status::Playing) {
                core.setPaused(true);
                QTRY_COMPARE(core.histogramKey().status, Status::Ready);
            }
            const auto result = calculate(core.histogramSource());
            qInfo() << file << result.description.size << "raw, mapped, preview"
                    << result.description.raw << result.description.mapped
                    << result.description.preview;
            QVERIFY(result.complete());
            if (QString(file).endsWith("dng"))
                QVERIFY(result.description.raw);
            if (QString(file).endsWith("jpg"))
                QVERIFY(result.description.mapped);
            if (QString(file).endsWith("gif")) {
                QCOMPARE(result.count, 256);
                core.seekFrame(2);
                QTRY_COMPARE(core.histogramKey().index, 2);
                QCOMPARE(calculate(core.histogramSource()).bins[Blue][255], 256);
                core.setPaused(false);
                QTRY_COMPARE(core.histogramKey().status, Status::Playing);
            }
            if (QString(file).endsWith("heic")) {
                core.seekFrame(1);
                QTRY_COMPARE(core.histogramKey().index, 1);
                QTRY_COMPARE(core.histogramKey().status, Status::Ready);
                QVERIFY(calculate(core.histogramSource()).complete());
            }
        }
        core.loadFile(FOVELLE_FIXTURES "missing.png");
        QTRY_COMPARE(core.histogramKey().status, Status::Unreadable);
        core.closeImage();
        QCOMPARE(core.histogramKey().status, Status::Empty);
    }

    void comparison()
    {
        MainWindow window;
        window.show();
        window.activateWindow();
        window.openFile(FOVELLE_FIXTURES "focus_transparency.png");
        QTRY_VERIFY(window.getIsPixmapLoaded());
        window.toggleHistogram();
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        QTRY_COMPARE(panel->result().status, Status::Ready);
        const auto ref = panel->result().description.key;
        auto *comparison = window.findChild<QVComparison *>();
        comparison->enter();
        QVERIFY(comparison->isActive());
        comparison->selectFile(FOVELLE_FIXTURES "portable-hdr/gain-map.jpg");
        QTRY_VERIFY(comparison->canSwap());
        // Give Qt and the comparison model the same focus owner, as a
        // mouse press in the candidate pane does.
        auto *candidateView = comparison->candidateView();
        QTest::mouseClick(candidateView->viewport(), Qt::LeftButton);
        QTRY_VERIFY(candidateView->hasFocus());
        QTRY_COMPARE(panel->result().status, Status::Ready);
        const auto candidate = panel->result().description.key;
        QVERIFY(candidate.view != ref.view);
        const auto candidateFrame = [candidateView] {
            return candidateView->nativePresentation().nativeMetalRendererDiagnostics();
        };
        QTRY_VERIFY(candidateFrame().firstFramePresented);
        panel->activateWindow();
        QTRY_VERIFY(panel->isActiveWindow());
        QTest::qWait(300);
        QVERIFY(candidateFrame().presentationActiveRequested);
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        QTRY_VERIFY(candidateView->hasFocus());
        QTRY_VERIFY(candidate == panel->result().description.key);
        comparison->swap();
        QVERIFY(candidate == panel->result().description.key);
        comparison->removeCandidate();
        QTRY_COMPARE(panel->result().description.key.view, ref.view);
        comparison->leave();
    }

    void url()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray png;
        QBuffer output(&png);
        QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(solid(Qt::blue, { 64, 48 }).save(&output, "PNG"));
        int requests = 0;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                socket->readAll();
                ++requests;
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nConnection: "
                              "close\r\nContent-Length: "
                              + QByteArray::number(png.size()) + "\r\n\r\n" + png);
                socket->disconnectFromHost();
            });
        });
        MainWindow window;
        window.show();
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow() && window.windowHandle()->isExposed());
        window.toggleHistogram();
        QTRY_VERIFY(window.findChild<HistogramPanel *>()->windowHandle()->isExposed());
        window.openUrl(QUrl(QString("http://127.0.0.1:%1/sample.png").arg(server.serverPort())));
        QTRY_VERIFY(window.getIsPixmapLoaded());
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        QTRY_COMPARE(panel->result().bins[Blue][255], 3072);
        window.toggleHistogram();
        window.toggleHistogram();
        QTRY_COMPARE(panel->result().bins[Blue][255], 3072);
        QCOMPARE(requests, 1);
    }

    void restart()
    {
        const bool reading = !preferencesRoot.isEmpty();
        {
            MainWindow window;
            window.show();
            window.activateWindow();
            QVERIFY(!window.findChild<HistogramPanel *>());
            auto *view = window.findChild<QVGraphicsView *>("graphicsView");
            view->thumbnailImageCore().loadClipboardImage(solid(Qt::red));
            QTRY_VERIFY(window.isActiveWindow());
            QVERIFY(!window.findChild<HistogramPanel *>());
            window.toggleHistogram();
            QTRY_VERIFY(window.findChild<HistogramPanel *>());
            auto *panel = window.findChild<HistogramPanel *>();
            QTRY_COMPARE(panel->result().status, Status::Ready);
            auto *mode = panel->findChild<QComboBox *>("histogramMode");
            auto *scale = panel->findChild<QComboBox *>("histogramScale");
            if (reading) {
                QCOMPARE(mode->currentIndex(), 1);
                QCOMPARE(scale->currentIndex(), 1);
                return;
            }
            mode->setCurrentIndex(1);
            scale->setCurrentIndex(1);
        }
        QSettings settings;
        QVERIFY(!settings.contains("histogram/visible"));
        // Simulate a previous installation that last quit with the panel open.
        settings.setValue("histogram/visible", true);
        settings.sync();
        QProcess child;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FOVELLE_HISTOGRAM_TEST_PREFERENCES",
                           QFileInfo(settings.fileName()).dir().absolutePath() + "/..");
        child.setProcessEnvironment(environment);
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(), { "restart" });
        QVERIFY(child.waitForFinished(30000));
        const auto log = child.readAll();
        QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                 log.constData());
    }
};

int main(int argc, char **argv)
{
    QTemporaryDir settings;
    QCoreApplication::setOrganizationName("Fovelle");
    QCoreApplication::setApplicationName("HistogramTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       preferencesRoot.isEmpty() ? settings.path() : preferencesRoot);
    QSettings().setValue("options/language", "en");
    TestApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QLocale::setDefault(QLocale::English);
    HistogramTests suite;
    return QTest::qExec(&suite, argc, argv);
}
#include "histogram_tests.moc"
