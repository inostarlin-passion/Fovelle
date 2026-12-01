#ifndef IMAGEFORMATS_H
#define IMAGEFORMATS_H

#include <QSet>
#include <QString>

namespace ImageFormats {
struct Catalog
{
    QSet<QString> extensions;
    QSet<QString> mimeTypes;
};

Catalog discover();
} // namespace ImageFormats

#endif
