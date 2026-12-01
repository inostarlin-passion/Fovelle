#ifndef IMAGEDECODING_H
#define IMAGEDECODING_H

#include <QImageReader>
#include <optional>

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

std::optional<quint64> decodedBytes(QSize size, quint64 bytesPerPixel);
} // namespace ImageDecoding

#endif
