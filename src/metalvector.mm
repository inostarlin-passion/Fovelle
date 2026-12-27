#include "metalvector.h"
#include "imagedecoding.h"
#include <QPainter>
#include <algorithm>
#import <MetalPerformanceShaders/MetalPerformanceShaders.h>

namespace QVCocoaFunctions {
namespace {
constexpr qint64 megapixel = 1024 * 1024;
constexpr auto format = MTLPixelFormatBGRA8Unorm;

class Filter final : public VectorTexture
{
public:
    ~Filter() override
    {
        [scale release];
        [input release];
        [buffer release];
    }

    bool init(const QImage &image)
    {
        static id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device || !MPSSupportsMTLDevice(device))
            return false;
        static id<MTLCommandQueue> sharedQueue = [device newCommandQueue];
        queue = sharedQueue;
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                                       width:image.width()
                                                                      height:image.height()
                                                                   mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        desc.usage = MTLTextureUsageShaderRead;
        const auto allocation = [device heapTextureSizeAndAlignWithDescriptor:desc];
        upload = QvImage::reserveResources(
                qMax(quint64(allocation.size), quint64(image.sizeInBytes())), false);
        if (!upload || !queue)
            return false;
        sourceFormat = image.format();
        input = [device newTextureWithDescriptor:desc];
        scale = [[MPSImageBilinearScale alloc] initWithDevice:device];
        if (!input || !scale)
            return false;
        [input replaceRegion:MTLRegionMake2D(0, 0, input.width, input.height)
                 mipmapLevel:0
                   withBytes:image.constBits()
                 bytesPerRow:image.bytesPerLine()];
        scale.edgeMode = MPSImageEdgeModeClamp;
        // Compile the pipeline off the GUI thread. The tiny scratch target
        // also exercises the shared-buffer layout before publishing a tile.
        static const bool warmed = render(nullptr, QRectF(0, 0, 16, 16), QRectF(0.5, 0.5, 18, 18));
        return warmed;
    }

    bool draw(QPainter &painter, QRectF dest, QRectF source) override
    {
        return render(&painter, dest, source);
    }

    bool render(QPainter *painter, QRectF dest, QRectF source)
    {
        @autoreleasepool {
            const QRect bounds = dest.toRect();
            const qint64 pixels = qint64(bounds.width()) * bounds.height();
            if (source.isEmpty() || bounds.isEmpty() || (painter && pixels < 2 * megapixel)
                || pixels > 12 * megapixel || bounds.width() > 16384 || bounds.height() > 16384
                || QvImage::underMemoryPressure())
                return false;
            const auto device = queue.device;
            const auto alignment = [device minimumLinearTextureAlignmentForPixelFormat:format];
            if (!alignment)
                return false;
            const auto stride = (4 * bounds.width() + alignment - 1) / alignment * alignment;
            const auto length = stride * bounds.height();
            if (buffer.length < length) {
                // A growing pinch must not allocate and fault a new Metal
                // buffer at every scale step. Charge the unused rows as well.
                const auto capacity = length + std::min<NSUInteger>(length / 2, 8 * megapixel);
                auto lease = QvImage::reserveResources(capacity, false);
                if (!lease)
                    return false;
                auto larger = [device newBufferWithLength:capacity
                                                  options:MTLResourceStorageModeShared];
                if (!larger)
                    return false;
                [buffer release];
                buffer = larger;
                readback = std::move(lease);
            }
            auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                                           width:bounds.width()
                                                                          height:bounds.height()
                                                                       mipmapped:NO];
            desc.storageMode = MTLStorageModeShared;
            desc.usage = MTLTextureUsageShaderWrite;
            auto output = [[buffer newTextureWithDescriptor:desc offset:0
                                                bytesPerRow:stride] autorelease];
            auto command = [queue commandBuffer];
            if (!output || !command)
                return false;
            const double sx = dest.width() / source.width(), sy = dest.height() / source.height();
            MPSScaleTransform transform{ sx, sy, dest.x() - bounds.x() - sx * source.x(),
                                         dest.y() - bounds.y() - sy * source.y() };
            scale.scaleTransform = &transform;
            [scale encodeToCommandBuffer:command sourceTexture:input destinationTexture:output];
            scale.scaleTransform = nullptr;
            [command commit];
            // The raster backing store consumes the shared rows immediately.
            [command waitUntilCompleted];
            if (command.status != MTLCommandBufferStatusCompleted)
                return false;
            const QImage result(static_cast<const uchar *>(buffer.contents), bounds.width(),
                                bounds.height(), stride, sourceFormat);
            if (result.isNull())
                return false;
            if (painter)
                painter->drawImage(bounds.topLeft(), result);
            return true;
        }
    }

private:
    QImage::Format sourceFormat = QImage::Format_Invalid;
    QvImage::ResourceReservation upload, readback;
    id<MTLCommandQueue> queue = nil;
    id<MTLTexture> input = nil;
    id<MTLBuffer> buffer = nil;
    MPSImageBilinearScale *scale = nil;
};
} // namespace
std::shared_ptr<VectorTexture> VectorTexture::create(const QImage &image)
{
    @autoreleasepool {
        const auto size = image.sizeInBytes();
        if ((image.format() != QImage::Format_RGB32
             && image.format() != QImage::Format_ARGB32_Premultiplied)
            || size < 8 * megapixel || size > 48 * megapixel || QvImage::underMemoryPressure()
            || qEnvironmentVariableIsSet("FOVELLE_DISABLE_METAL_VECTOR"))
            return { };
        auto texture = std::make_shared<Filter>();
        return texture->init(image) ? texture : nullptr;
    }
}
} // namespace QVCocoaFunctions
