#include "qvimagecore.h"
#include "qvthumbnailstrip.h"
#include "testimage.h"

#include <QScrollArea>
#include <QtTest>

namespace {
class ThumbnailSurface final : public ThumbnailPresentation
{
public:
    bool usesNativeHDRNavigationOverlay() const override { return true; }
    void setNativeThumbnailContent(const QRect &, const QImage &, const QRectF &,
                                   const QList<ThumbnailTile> &) override
    {
    }
    void setNativeThumbnailSelection(const QRectF &, const QColor &, qreal) override { }
    void setNativeThumbnailOpacity(qreal value) override { opacity = value; }
    void clearNativeThumbnailSurface() override { ++clears; }

    int clears = 0;
    qreal opacity = 0;
};
} // namespace

class ArchitectureThumbnail : public QObject
{
    Q_OBJECT

private slots:
    void genericScrollArea()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto first = createTestImage(dir, "first", Qt::red);
        const auto second = createTestImage(dir, "second", Qt::blue);
        QVERIFY(!first.isEmpty() && !second.isEmpty());

        QScrollArea viewport;
        viewport.resize(720, 480);
        ImageCoreSettings settings;
        settings.extensions = { QStringLiteral(".png") };
        QVImageCore core(settings);
        ThumbnailSurface surface;
        QVThumbnailStrip strip(viewport, viewport, core, surface, [] { return 0; });
        connect(&core, &QVImageCore::fileChanged, &strip, &QVThumbnailStrip::imageCommitted);
        core.loadFile(first);
        QTRY_VERIFY_WITH_TIMEOUT(strip.canOfferFocus(), 5000);
        QCOMPARE(core.getCurrentFileDetails().folderFileInfoList.size(), 2);
        viewport.show();
        viewport.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&viewport));
        strip.focusStrip();
        QTRY_COMPARE(surface.opacity, 1.0);
        const int previousClears = surface.clears;
        strip.suppress(true);
        QCOMPARE(surface.opacity, 0.0);
        QCOMPARE(surface.clears, previousClears);
        viewport.close();
        QVERIFY(surface.clears > previousClears);
    }
};

QTEST_MAIN(ArchitectureThumbnail)
#include "architecture_thumbnail.moc"
