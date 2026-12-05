#ifndef IMAGECORESETTINGS_H
#define IMAGECORESETTINGS_H

#include "qvnamespace.h"
#include <QSet>
#include <QString>

struct ImageCoreSettings
{
    static ImageCoreSettings forInstalledDecoders();

    QSet<QString> extensions;
    QSet<QString> mimeTypes;
    bool discoverFormatsOnScan = false;
    Qv::ColorSpaceConversion colorSpaceConversion = Qv::ColorSpaceConversion::AutoDetect;
    bool loopFolders = false;
    bool allowMimeContentDetection = true;
    bool skipHiddenFiles = true;
};

#endif
