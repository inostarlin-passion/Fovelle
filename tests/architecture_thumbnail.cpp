#include "cocoawindow.h"
#include "qvimagecore.h"
#include "qvthumbnailstrip.h"
#include "testimage.h"

#include <QScrollArea>
#include <QtTest>
#include <algorithm>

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
    void setNativeThumbnailOpacity(qreal value) override
    {
        opacity = value;
        opacityUpdates.append(value);
    }
    void clearNativeThumbnailSurface() override { ++clears; }

    int clears = 0;
    qreal opacity = 0;
    QList<qreal> opacityUpdates;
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

    void hoverFade()
    {
        if (QVCocoaFunctions::reduceThumbnailMotion())
            QSKIP("The host has Reduce Motion enabled.");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto first = createTestImage(dir, "first", Qt::red);
        QVERIFY(!first.isEmpty());
        QVERIFY(!createTestImage(dir, "second", Qt::blue).isEmpty());

        QScrollArea viewport;
        viewport.resize(720, 480);
        ImageCoreSettings settings;
        settings.extensions = { QStringLiteral(".png") };
        QVImageCore core(settings);
        ThumbnailSurface surface;
        QVThumbnailStrip strip(viewport, viewport, core, surface, [] { return 0; });
        strip.setHoverEnabled(false);
        connect(&core, &QVImageCore::fileChanged, &strip, &QVThumbnailStrip::imageCommitted);
        core.loadFile(first);
        viewport.show();
        viewport.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&viewport));
        QTRY_VERIFY(strip.available());

        auto *content = viewport.viewport();
        content->setMouseTracking(true);
        const auto movePointer = [content](const QPoint &pos) {
            QMouseEvent event(QEvent::MouseMove, pos, pos, content->mapToGlobal(pos), Qt::NoButton,
                              Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(content, &event);
        };
        const auto middle = content->rect().center();
        const QPoint bottom(middle.x(), content->height() - 3);
        movePointer(middle);
        strip.setHoverEnabled(true);

        movePointer(bottom);
        movePointer(middle);
        QTest::qWait(100);
        QVERIFY(strip.isHidden());

        movePointer(bottom);
        QTRY_COMPARE(surface.opacity, 1.0);
        movePointer(strip.panelRect().center());
        QTest::qWait(220);
        QCOMPARE(surface.opacity, 1.0);

        surface.opacityUpdates.clear();
        movePointer(middle);
        QTRY_COMPARE(surface.opacity, 0.0);
        QVERIFY(std::is_sorted(surface.opacityUpdates.crbegin(), surface.opacityUpdates.crend()));

        surface.opacityUpdates.clear();
        movePointer(bottom);
        QTRY_COMPARE(surface.opacity, 1.0);
        QVERIFY(std::is_sorted(surface.opacityUpdates.cbegin(), surface.opacityUpdates.cend()));

        movePointer(middle);
        QTRY_VERIFY(surface.opacity > 0.0 && surface.opacity < 1.0);
        const auto opacityBeforeReversal = surface.opacity;
        surface.opacityUpdates = { opacityBeforeReversal };
        movePointer(strip.panelRect().center());
        QCOMPARE(surface.opacity, opacityBeforeReversal);
        QTRY_COMPARE(surface.opacity, 1.0);
        QVERIFY(std::is_sorted(surface.opacityUpdates.cbegin(), surface.opacityUpdates.cend()));
    }
};

QTEST_MAIN(ArchitectureThumbnail)
#include "architecture_thumbnail.moc"
