#ifndef GIFPREVIEW_H
#define GIFPREVIEW_H

#include <QImage>
#include <functional>

namespace QvImage {
// Worker-only, single-consumer. An empty reader or null image requests Qt fallback.
std::function<QImage(int)> gifPreviewReader(const QString &path, QSize canvas, int count);
} // namespace QvImage

#endif
