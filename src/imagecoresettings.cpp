#include "imagecoresettings.h"
#include "imageformats.h"

ImageCoreSettings ImageCoreSettings::forInstalledDecoders()
{
    auto catalog = ImageFormats::discover();
    ImageCoreSettings settings;
    settings.extensions = std::move(catalog.extensions);
    settings.mimeTypes = std::move(catalog.mimeTypes);
    return settings;
}
