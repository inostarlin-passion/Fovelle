#ifndef COLORINFORMATION_H
#define COLORINFORMATION_H

#include <QByteArray>
#include <QColorSpace>
#include <QImage>
#include <QString>
#include <optional>

class QFile;
class QIODevice;

namespace QvColor {
enum class ICCState { Unknown, Absent, Embedded, Invalid, Unsupported };
enum class Origin { Unspecified, ICC, Container };
struct FileProperties
{
    QString format, colorModel, compression, dateTaken, lensModel;
    int depth = 0, orientation = 0, frames = 0;
    std::optional<bool> alpha, flash;
    std::optional<double> dpiX, dpiY, duration, focalLength, equivalentFocalLength;
    std::optional<double> aperture, exposureTime, iso, exposureBias;
};
struct SourceInfo
{
    ICCState iccState{ ICCState::Unknown };
    Origin origin{ Origin::Unspecified };
    QByteArray iccData;
    QString spaceName;
    QString profileDescription;
    QString decoderSpace;
    QString primaries, transfer;
    FileProperties properties;
    bool isRaw{ false };
    bool isVector{ false };
    bool conflictingDeclarations{ false };
};
struct Information
{
    SourceInfo source;
    QString outputSpace;
    QString hdrEncoding;
    QSize gainMapSize;
    std::optional<double> contentHeadroom, displayHeadroom;
    bool hdrSource{ false };
    bool gainMap{ false };
    bool hasOutput{ false };
    bool nativeOutput{ false };
    bool nativeHDR{ false };
    bool preview{ false };
    bool rawJpegPreview{ false };
    bool sequencePreview{ false };
};
// Container evidence only: never infer embedding from a generated QColorSpace.
bool isStandardNetpbm(const QByteArray &header);
QColorSpace bt709ColorSpace();
QImage readStandardNetpbm(const QString &path, QString *error);
bool isPortableFloatmap(const QByteArray &header);
QSize readPortableFloatmap(QIODevice &file, QImage *pixels = nullptr, float *peak = nullptr);
SourceInfo readSource(const QString &path);
bool ensureJpegIccProfile(QFile &file, const QByteArray &icc, qint64 sizeLimit);
QString spaceName(const QColorSpace &space);
} // namespace QvColor
#endif
