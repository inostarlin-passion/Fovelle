#ifndef HISTOGRAM_H
#define HISTOGRAM_H

#include "imagedecoding.h"
#include "imageresources.h"
#include <array>
#include <functional>

namespace Histogram {
enum class Status {
    Ready,
    Empty,
    Loading,
    Unreadable,
    Vector,
    Playing,
    Transparent,
    ColorError,
    Failed,
    Memory,
    Canceled
};
enum Channel { Red, Green, Blue, Luminance };

struct Key
{
    quint64 view = 0, revision = 0;
    QByteArray version;
    int index = 0;
    Status status = Status::Empty;

    bool operator==(const Key &other) const
    {
        return view == other.view && revision == other.revision && version == other.version
                && index == other.index && status == other.status;
    }
};

struct Description
{
    Key key;
    QString name;
    QSize size;
    bool movie = false, pages = false, preview = false, raw = false, mapped = false,
         assumed = false;
};

struct Source
{
    Description description;
    std::shared_ptr<void> lifetime;
    QvImage::ResourceReservation resources;
    bool invalidColor = false;
    QImage pixels;
    QvImage::SDRImagePtr sdr;
    QvImage::HDRImagePtr hdr;
};

struct Result
{
    Description description;
    Status status = Status::Failed;
    std::array<std::array<quint64, 256>, 4> bins{ };
    quint64 count = 0, skipped = 0;
    bool complete() const;
};

using Stop = std::function<bool()>;
class Scanner
{
public:
    Scanner(Result &result, const Stop &stop, int edge) : result(result), stop(stop), edge(edge) { }
    Status scanImage(const QImage &image);
    Status scanNative(const Source &source);

private:
    template <class Pixel>
    Status accumulate(const QImage &block);
    Result &result;
    const Stop &stop;
    int edge;
};

Result calculate(const Source &source, const Stop &stop = [] { return false; });
} // namespace Histogram
#endif
