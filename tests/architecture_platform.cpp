#include "cocoawindow.h"
#include "cocoaimagedecoder.h"
#include "cocoahdr.h"
#include "cocoametalrenderer.h"
#include "imagedecoding.h"

#include <QBuffer>
#include <QTemporaryDir>
#include <QWidget>
#include <QtTest>
#include <limits>

class ArchitecturePlatform : public QObject
{
    Q_OBJECT

private slots:
    void nativeCapabilities()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("test.png");
        QImage image(12, 16, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(path));
        QCOMPARE(CocoaImageDecoder::imagePixelSize(path), image.size());
        QCOMPARE(CocoaHDR::effectiveHDRHeadroom(4, 2, 1), 2.0);
        QWidget viewport;
        QVERIFY(!CocoaWindow::getTitlebarHidden(&viewport));
        CocoaMetalRenderer::HDRRenderer renderer(&viewport);
        QVERIFY(!renderer.diagnostics().imageActive);
    }

    void decodePathAndDevice()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("test.png");
        QImage image(10, 6, QImage::Format_RGB32);
        image.fill(Qt::magenta);
        QVERIFY(image.save(path));
        QBuffer buffer;
        QVERIFY(buffer.open(QIODevice::ReadWrite));
        QVERIFY(image.save(&buffer, "PNG"));
        QVERIFY(buffer.seek(0));
        ImageDecoding::Reader file(path);
        ImageDecoding::Reader device(&buffer);
        QCOMPARE(file.size(), image.size());
        QCOMPARE(device.size(), image.size());
        const auto fileResult = file.decode();
        const auto deviceResult = device.decode();
        QCOMPARE(fileResult.error, ImageDecoding::Error::None);
        QCOMPARE(deviceResult.image, fileResult.image);
        QBuffer damaged;
        damaged.setData("bad image");
        QVERIFY(damaged.open(QIODevice::ReadOnly));
        ImageDecoding::Reader broken(&damaged);
        const auto error = broken.decode();
        QCOMPARE(error.error, ImageDecoding::Error::Unsupported);
        QVERIFY(!error.diagnostic.isEmpty());
        QCOMPARE(ImageDecoding::decodedBytes(image.size(), 4), std::optional<quint64>(240));
        QVERIFY(!ImageDecoding::decodedBytes(QSize(), 4));
        QVERIFY(!ImageDecoding::decodedBytes(QSize(2, 2), std::numeric_limits<quint64>::max()));
    }
};

QTEST_MAIN(ArchitecturePlatform)
#include "architecture_platform.moc"
