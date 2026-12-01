#ifndef TESTIMAGE_H
#define TESTIMAGE_H

#include <QImage>
#include <QTemporaryDir>

inline QString createTestImage(const QTemporaryDir &dir, const QString &name, const QColor color,
                               const QSize size = QSize(32, 32))
{
    const QString path = dir.filePath(name + ".png");
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    if (!image.save(path))
        return { };
    return path;
}

#endif
