#include "imagedecoding.h"
#include <limits>

namespace ImageDecoding {
Reader::Reader(const QString &path, Orientation orientation) : reader(path)
{
    reader.setAutoTransform(orientation == Orientation::Metadata);
}

Reader::Reader(QIODevice *device, const QByteArray &format, Orientation orientation)
    : reader(device, format)
{
    reader.setAutoTransform(orientation == Orientation::Metadata);
}

Result Reader::decode()
{
    auto image = reader.read();
    if (!image.isNull())
        return { std::move(image), Error::None, { } };
    Error error = Error::Invalid;
    switch (reader.error()) {
    case QImageReader::FileNotFoundError:
    case QImageReader::DeviceError:
        error = Error::Unreadable;
        break;
    case QImageReader::UnsupportedFormatError:
        error = Error::Unsupported;
        break;
    default:
        break;
    }
    return { { }, error, reader.errorString() };
}

std::optional<quint64> decodedBytes(QSize size, quint64 bytesPerPixel)
{
    if (size.isEmpty() || bytesPerPixel == 0)
        return std::nullopt;
    const auto pixels = quint64(size.width()) * quint64(size.height());
    if (pixels > std::numeric_limits<quint64>::max() / bytesPerPixel)
        return std::nullopt;
    return pixels * bytesPerPixel;
}
} // namespace ImageDecoding
