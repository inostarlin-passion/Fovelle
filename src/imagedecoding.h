#ifndef IMAGEDECODING_H
#define IMAGEDECODING_H

#include <QImageReader>
#include <optional>
#include <memory>

namespace ImageDecoding {
enum class Error { None, Unreadable, Unsupported, Invalid };
enum class Orientation { Metadata, Encoded };

struct Result
{
    QImage image;
    Error error = Error::None;
    QString diagnostic;
};

class Reader
{
public:
    explicit Reader(const QString &path, Orientation orientation = Orientation::Metadata);
    explicit Reader(QIODevice *device, const QByteArray &format = { },
                    Orientation orientation = Orientation::Metadata);
    QSize size() const { return reader.size(); }
    Result decode();

    // Container probing, scaled reads and frame iteration are scene-specific.
    QImageReader &qtReader() { return reader; }

private:
    QImageReader reader;
};

enum class SizeState { Known, Unknown, Invalid, Overflow };
struct Footprint
{
    SizeState state = SizeState::Unknown;
    quint64 bytes = 0;
};

// bytesPerPixel includes all simultaneously live pixel surfaces. Row alignment
// is specified separately to account for padded CPU and GPU surfaces.
Footprint estimate(QSize size, quint64 bytesPerPixel, quint64 alignment = 1);
std::optional<quint64> decodedBytes(QSize size, quint64 bytesPerPixel);
} // namespace ImageDecoding

namespace QvImage {
class ResourceLease
{
public:
    ~ResourceLease();
    void resize(quint64 actualBytes);
    bool tryResize(quint64 actualBytes);

private:
    friend std::shared_ptr<ResourceLease> reserveResources(quint64, bool);
    friend std::shared_ptr<ResourceLease> reservePresentationResources(quint64);
    explicit ResourceLease(quint64 bytes) : bytes(bytes) { }
    quint64 bytes = 0;
};
using ResourceReservation = std::shared_ptr<ResourceLease>;

// Visible work may exceed the soft limit. Its actual occupancy still reduces
// headroom for speculative work in every window.
ResourceReservation reserveResources(quint64 bytes, bool visible);
quint64 speculativeHeadroom();
// Allow foreground compositor surfaces a bounded margin above the soft limit.
ResourceReservation reservePresentationResources(quint64 bytes);
quint64 presentationHeadroom();
bool underMemoryPressure();
} // namespace QvImage

#endif
