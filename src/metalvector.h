#pragma once

#include <QImage>
#include <memory>

class QPainter;
namespace QVCocoaFunctions {
// The worker publishes immutable pixels. Only the GUI paint path uses draw().
class VectorTexture
{
public:
    virtual ~VectorTexture() = default;
    static std::shared_ptr<VectorTexture> create(const QImage &pixels);
    virtual bool draw(QPainter &painter, QRectF dest, QRectF source) = 0;
};
} // namespace QVCocoaFunctions
