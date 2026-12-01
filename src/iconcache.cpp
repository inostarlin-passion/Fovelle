#include "iconcache.h"

#include <QCache>
#include <QMutex>
#include <QMutexLocker>

QIcon cacheableIcon(const QString &cacheKey, const QIcon &icon)
{
    static QMutex mutex;
    static QCache<QString, QIcon> cache;
    QMutexLocker locker(&mutex);
    QIcon *cacheEntry = cache.take(cacheKey);
    if (cacheEntry == nullptr) {
        cacheEntry = new QIcon();
        // Depending on the source icon's implementation (e.g. if it's backed by a file engine), it
        // may not allow pixmap caching, so get a pixmap of each size once and copy it to a generic
        // QIcon
        const auto iconSizes = icon.availableSizes();
        for (const auto &iconSize : iconSizes)
            cacheEntry->addPixmap(icon.pixmap(iconSize));
    }
    QIcon result = *cacheEntry;
    cache.insert(cacheKey, cacheEntry);
    return result;
}
