#include "cocoaimagerendering_p.h"
#include "histogram.h"

namespace {
class Graph final : public CocoaImageInternal::NativeSDRGraph
{
public:
    Graph(int scenario)
    {
        const uchar bytes[] = { 0, 0, 0, 255, 255, 0, 0, 255, 0, 0, 255, 255, 0, 255, 0, 255 };
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        image = [[CIImage imageWithBitmapData:[NSData dataWithBytes:bytes length:sizeof(bytes)]
                                  bytesPerRow:16
                                         size:CGSizeMake(4, 1)
                                       format:kCIFormatRGBA8
                                   colorSpace:space] retain];
        CGColorSpaceRelease(space);
        single = scenario == 0;
        for (int i = 0; i < 2; ++i) {
            Tile tile;
            tile.dataRect = CGRectMake(i, 0, 3, 1);
            tile.coreRect = CGRectMake(2 * i, 0, 2, 1);
            tile.image = [[[image imageByCroppingToRect:tile.dataRect]
                    imageByApplyingTransform:CGAffineTransformMakeTranslation(10 - i, 5)] retain];
            tiles.append(tile);
        }
        if (scenario == 2)
            tiles[1].coreRect = CGRectMake(1, 0, 2, 1);
        if (scenario == 3)
            tiles[1].coreRect = CGRectMake(3, 0, 1, 1);
        if (scenario == 4)
            tiles[1].coreRect = CGRectMake(3, 0, 2, 1);
    }
    ~Graph() override
    {
        for (const auto &tile : std::as_const(tiles))
            [tile.image release];
        [image release];
    }
    QSize pixelSize() const override { return { 4, 1 }; }
    bool hasAlpha() const override { return false; }
    CIImage *hdrCIImage() const override { return nil; }
    CIImage *sdrCIImage() const override { return nil; }
    CIImage *gainMapCIImage() const override { return nil; }
    const QvImage::HDRMetadata &rendererMetadata() const override { return metadata; }
    bool isHDR() const override { return false; }
    const QVector<Tile> &sourceTiles() const override { return tiles; }
    CIImage *fullSingleCIImage() const override { return single ? image : nil; }
    const QVector<Overview> &overviewLevels() const override { return overviews; }
    quint64 materializedBytes() const override { return 0; }

private:
    QvImage::HDRMetadata metadata;
    QVector<Tile> tiles;
    QVector<Overview> overviews;
    CIImage *image;
    bool single;
};
} // namespace

Histogram::Result tileHistogram(int scenario)
{
    @autoreleasepool {
        Histogram::Source source;
        source.description.key.status = Histogram::Status::Ready;
        source.sdr = std::make_shared<Graph>(scenario);
        source.description.size = source.sdr->pixelSize();
        return Histogram::calculate(source);
    }
}

#import <AppKit/AppKit.h>
#include <QWidget>
#include <QTimer>

// Qt can report both a hidden widget and an unexposed surface before
// AppKit has finished animating the window into the Dock.
bool histogramWindowTransition(QWidget *owner, Qt::WindowState state)
{
    NSWindow *window = reinterpret_cast<NSView *>(owner->winId()).window;
    NSString *name = state == Qt::WindowMinimized ? NSWindowDidMiniaturizeNotification
            : state == Qt::WindowFullScreen       ? NSWindowDidEnterFullScreenNotification
            : owner->isFullScreen()               ? NSWindowDidExitFullScreenNotification
                                                  : NSWindowDidDeminiaturizeNotification;
    QEventLoop loop;
    auto *eventLoop = &loop;
    __block bool complete = false;
    auto *center = [NSNotificationCenter defaultCenter];
    id observer = [center addObserverForName:name
                                      object:window
                                       queue:nil
                                  usingBlock:^(NSNotification *) {
                                      complete = true;
                                      eventLoop->quit();
                                  }];
    QTimer::singleShot(6000, &loop, &QEventLoop::quit);
    owner->setWindowState(state);
    if (!complete)
        loop.exec();
    [center removeObserver:observer];
    return complete;
}

bool histogramOnActiveSpace(QWidget *panel)
{
    NSWindow *window = reinterpret_cast<NSView *>(panel->winId()).window;
    return window.isVisible && window.isOnActiveSpace
            && (window.collectionBehavior & NSWindowCollectionBehaviorFullScreenAuxiliary);
}
