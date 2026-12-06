#include "imageformats.h"
#include "cocoaimagedecoder.h"
#include <QImageReader>

namespace {
ImageFormats::Catalog installedCatalog()
{
    ImageFormats::Catalog catalog;
    const auto addExtension = [&](const QString &extension) {
        catalog.extensions.insert(extension);
    };

    // Build extension list
    const auto &byteArrayFormats = QImageReader::supportedImageFormats();
    for (const auto &byteArray : byteArrayFormats) {
        const auto fileExtension = "." + QString::fromUtf8(byteArray);

        // Qt 5.15 seems to have added PDF support for QImageReader, but it is unreliable here.
        if (fileExtension == ".pdf")
            continue;

        addExtension(fileExtension);

        // Register additional file extensions that decoders support but don't advertise
        if (fileExtension == ".jpg") {
            addExtension(".jpe");
            addExtension(".jfi");
            addExtension(".jfif");
        } else if (fileExtension == ".heic") {
            addExtension(".heics");
        } else if (fileExtension == ".heif") {
            addExtension(".heifs");
            addExtension(".hif");
        } else if (fileExtension == ".j2k") {
            addExtension(".j2c");
        }
    }

    // Qt plugins are optional at runtime. On macOS, Image I/O supplies WebP
    // and AVIF when the Qt image-format plugins are absent.
    for (const auto &format : QVCocoaFunctions::getAdditionalImageFormats()) {
        const QString fileExtension = "." + QString::fromUtf8(format);
        addExtension(fileExtension);
        if (format == "avif")
            addExtension(".avifs");
    }
    if (catalog.extensions.contains(".png"))
        addExtension(".apng");
    if (catalog.extensions.contains(".heif"))
        addExtension(".heifs");

    // Image I/O exposes TIFF under both conventional filename tags. Keep both
    // aliases visible in Settings even when a system UTI only reports one
    // preferred tag.
    if (QVCocoaFunctions::supportsAdditionalImageFormat("tif")
        || QVCocoaFunctions::supportsAdditionalImageFormat("tiff")) {
        addExtension(".tif");
        addExtension(".tiff");
    }

    // Build mime type list
    const auto &byteArrayMimeTypes = QImageReader::supportedMimeTypes();
    for (const auto &byteArray : byteArrayMimeTypes) {
        const QString mimeType = QString::fromUtf8(byteArray);

        // Qt 5.15 seems to have added PDF support for QImageReader, but it is unreliable here.
        if (mimeType == "application/pdf")
            continue;

        catalog.mimeTypes << mimeType;
    }
    for (const auto &mimeType : QVCocoaFunctions::getAdditionalImageMimeTypes())
        catalog.mimeTypes << mimeType;

    return catalog;
}
} // namespace

ImageFormats::Catalog ImageFormats::discover()
{
    static const auto catalog = installedCatalog();
    return catalog;
}
