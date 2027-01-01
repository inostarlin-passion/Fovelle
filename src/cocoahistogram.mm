#include "histogram.h"
#include "cocoaimagerendering_p.h"
#include <QColorSpace>
#include <QRegion>
#include <QScopeGuard>
#include <cmath>
#include <new>

namespace Histogram {
namespace {
bool integral(CGRect r)
{
    return !CGRectIsEmpty(r) && !CGRectIsInfinite(r) && CGRectEqualToRect(r, CGRectIntegral(r));
}
} // namespace

Status Scanner::scanNative(const Source &source)
{
    @autoreleasepool {
        using namespace CocoaImageInternal;
        const auto *sdr = dynamic_cast<const NativeSDRGraph *>(source.sdr.get());
        const auto *frame = dynamic_cast<const NativeMetalImageGraph *>(source.hdr.get());
        CIImage *full = frame ? frame->sdrCIImage() : sdr ? sdr->fullSingleCIImage() : nil;
        if (!full && source.hdr) {
            if (source.pixels.isNull())
                return Status::Failed;
            result.description.preview = true;
            result.description.size = source.pixels.size();
            return scanImage(source.pixels);
        }
        if (!full && !sdr)
            return Status::Failed;

        static CIContext *context = [[CIContext contextWithOptions:@{
            kCIContextCacheIntermediates : @NO,
            kCIContextWorkingFormat : @(kCIFormatRGBAf)
        }] retain];
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!space)
            return Status::ColorError;
        const auto release = qScopeGuard([&] { CGColorSpaceRelease(space); });
        QImage buffer(edge, edge, QImage::Format_RGBA32FPx4);
        if (buffer.isNull())
            return Status::Memory;
        auto render = [&](CIImage *image, CGRect area) -> Status {
            if (!image || !integral(area) || !CGRectContainsRect(image.extent, area))
                return Status::Failed;
            for (int y = 0; y < area.size.height;) {
                const int h = qMin(edge, int(area.size.height) - y);
                for (int x = 0; x < area.size.width;) {
                    if (stop())
                        return Status::Canceled;
                    const int w = qMin(edge, int(area.size.width) - x);
                    @autoreleasepool {
                        const CGRect rect = CGRectMake(area.origin.x + x, area.origin.y + y, w, h);
                        auto *destination = [[[CIRenderDestination alloc]
                                initWithBitmapData:buffer.bits()
                                             width:w
                                            height:h
                                       bytesPerRow:buffer.bytesPerLine()
                                            format:kCIFormatRGBAf] autorelease];
                        destination.colorSpace = space;
                        destination.alphaMode = CIRenderDestinationAlphaUnpremultiplied;
                        auto *task = [context startTaskToRender:image
                                                       fromRect:rect
                                                  toDestination:destination
                                                        atPoint:CGPointZero
                                                          error:nullptr];
                        if (![task waitUntilCompletedAndReturnError:nullptr])
                            return Status::Failed;
                        QImage block(buffer.constBits(), w, h, buffer.bytesPerLine(),
                                     buffer.format());
                        block.setColorSpace(QColorSpace::SRgb);
                        const auto status = scanImage(block);
                        if (status != Status::Ready)
                            return status;
                    }
                    x += w;
                }
                y += h;
            }
            return Status::Ready;
        };
        auto &size = result.description.size;
        if (full) {
            const auto extent = full.extent;
            if (!integral(extent) || extent.size.width > INT_MAX || extent.size.height > INT_MAX)
                return Status::Failed;
            const QSize actual(int(extent.size.width), int(extent.size.height));
            if (actual != size)
                result.description.preview = true;
            size = actual;
            return render(full, extent);
        }
        const auto bounds = CGRectMake(0, 0, size.width(), size.height());
        QRegion remaining(QRect(QPoint(), size));
        for (const auto &tile : sdr->sourceTiles()) {
            const auto core = tile.coreRect;
            const auto data = tile.dataRect;
            if (!tile.image || !integral(core) || !integral(data)
                || !CGRectContainsRect(bounds, data) || !CGRectContainsRect(data, core)
                || !CGSizeEqualToSize(data.size, tile.image.extent.size))
                return Status::Failed;
            const QRect rect(int(core.origin.x), int(core.origin.y), int(core.size.width),
                             int(core.size.height));
            if (!(QRegion(rect) - remaining).isEmpty())
                return Status::Failed;
            remaining -= rect;
            const auto local = CGRectOffset(core, tile.image.extent.origin.x - data.origin.x,
                                            tile.image.extent.origin.y - data.origin.y);
            const auto status = render(tile.image, local);
            if (status != Status::Ready)
                return status;
        }
        return remaining.isEmpty() ? Status::Ready : Status::Failed;
    }
}

Result calculate(const Source &source, const Stop &stop)
{
    Result result;
    result.description = source.description;
    auto status = source.invalidColor ? Status::ColorError : result.description.key.status;
    if (status == Status::Ready) {
        const int initialEdge = QvImage::underMemoryPressure() ? 128 : 512;
        for (int edge = initialEdge; edge >= 32; edge /= 2) {
            if (stop()) {
                status = Status::Canceled;
                break;
            }
            // A visible histogram shares the displayed image. Only charge its
            // bounded scratch space, even when prefetch headroom is exhausted.
            try {
                auto lease = QvImage::reserveResources(1024 * 1024 + 48 * edge * edge, true);
                if (!lease) {
                    status = Status::Memory;
                    continue;
                }
                Scanner scanner(result, stop, edge);
                if (source.hdr || source.sdr)
                    status = scanner.scanNative(source);
                else {
                    result.description.size = source.pixels.size();
                    status = scanner.scanImage(source.pixels);
                }
            } catch (const std::bad_alloc &) {
                status = Status::Memory;
            }
            if (stop())
                status = Status::Canceled;
            if (status != Status::Memory)
                break;
            // Allocation can fail mid-scan. Restart with smaller blocks and
            // discard all partial counts and fallback metadata.
            result = { };
            result.description = source.description;
        }
        if (status == Status::Ready) {
            if (!result.complete())
                status = Status::Failed;
            else if (!result.count)
                status = Status::Transparent;
        }
    }
    if (status != Status::Ready && status != Status::Transparent) {
        result.bins = { };
        result.count = result.skipped = 0;
    }
    result.status = status;
    return result;
}
} // namespace Histogram
