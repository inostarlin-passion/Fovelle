#include "qvfileenumerator.h"
#include "imageformats.h"
#include <sys/mount.h>
#include <QCryptographicHash>
#include <QDir>
#include <QMimeDatabase>
#include <QTimeZone>
#include <vector>
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
#  include <QDirIterator>
#endif

QVFileEnumerator::QVFileEnumerator(QObject *parent)
    : QVFileEnumerator(ImageCoreSettings::forInstalledDecoders(), parent)
{
}

QVFileEnumerator::QVFileEnumerator(const ImageCoreSettings &settings, QObject *parent)
    : QObject(parent)
{
    collator.setNumericMode(true);
    applySettings(settings);
}

QVFileEnumerator::ScanOptions QVFileEnumerator::scanOptions() const
{
    ScanOptions options;
    options.extensions = extensions;
    options.mimeTypes = mimeTypes;
    options.sortMode = sortMode;
    options.sortDescending = sortDescending;
    options.allowMimeContentDetection = allowMimeContentDetection;
    options.skipHiddenFiles = skipHiddenFiles;
    options.randomSeed = baseRandomSortSeed;
    options.collator = collator;
    options.discoverFormatsOnScan = discoverFormatsOnScan;
    return options;
}

QVFileEnumerator::CompatibleFileList
QVFileEnumerator::getCompatibleFiles(const QString &dirPath) const
{
    return scan(dirPath, scanOptions());
}

QvAsync::Ticket QVFileEnumerator::scanAsync(const QString &dirPath, QObject *receiver,
                                            std::function<void(CompatibleFileList)> completion,
                                            std::shared_ptr<void> sourceLifetime) const
{
    const ScanOptions options = scanOptions();
    return QvAsync::run(
            *receiver,
            [dirPath, options, sourceLifetime] {
                Q_UNUSED(sourceLifetime);
                return scan(dirPath, options);
            },
            std::move(completion));
}

namespace {
using File = QVFileEnumerator::CompatibleFile;
using ScanOptions = QVFileEnumerator::ScanOptions;

ScanOptions withInstalledFormats(ScanOptions options)
{
    if (options.discoverFormatsOnScan) {
        auto catalog = ImageFormats::discover();
        options.extensions = std::move(catalog.extensions);
        options.mimeTypes = std::move(catalog.mimeTypes);
    }
    return options;
}

template <class Entry>
std::optional<File> compatibleFile(const Entry &entry, const ScanOptions &options,
                                   const QMimeDatabase &mimeDb)
{
    const QString fileName = entry.fileName();
    if (fileName.startsWith("._"))
        return std::nullopt;

    const QString path = entry.absoluteFilePath();
    const QString suffix = entry.suffix().toLower();
    bool matched = !suffix.isEmpty() && options.extensions.contains("." + suffix);
    QString mimeType;
    if (!matched || options.sortMode == Qv::SortMode::Type) {
        mimeType = mimeDb.mimeTypeForFile(path,
                                          options.allowMimeContentDetection
                                                  ? QMimeDatabase::MatchDefault
                                                  : QMimeDatabase::MatchExtension)
                           .name();
        matched |= options.mimeTypes.contains(mimeType);
    }
    if (!matched)
        return std::nullopt;

    const auto timeKey = [&entry](QFileDevice::FileTime type) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        return entry.fileTime(type, QTimeZone::UTC).toMSecsSinceEpoch();
#else
        return entry.fileTime(type).toMSecsSinceEpoch();
#endif
    };
    File result{ path, 0, { } };
    switch (options.sortMode) {
    case Qv::SortMode::DateModified:
        result.numericSortKey = timeKey(QFileDevice::FileModificationTime);
        break;
    case Qv::SortMode::DateCreated:
        result.numericSortKey = timeKey(QFileDevice::FileBirthTime);
        break;
    case Qv::SortMode::Size:
        result.numericSortKey = entry.size();
        break;
    case Qv::SortMode::Type:
        result.stringSortKey = mimeType;
        break;
    case Qv::SortMode::Random:
        result.numericSortKey = static_cast<qint64>(
                QCryptographicHash::hash((QString::number(options.randomSeed, 16) + path).toUtf8(),
                                         QCryptographicHash::Md5)
                        .toHex()
                        .left(16)
                        .toULongLong(nullptr, 16));
        break;
    default:
        result.stringSortKey = fileName;
        break;
    }
    return result;
}

struct FileOrder
{
    const ScanOptions &options;
    bool operator()(const File &left, const File &right) const
    {
        int result = left.numericSortKey < right.numericSortKey ? -1
                : left.numericSortKey > right.numericSortKey
                ? 1
                : options.collator.compare(left.stringSortKey, right.stringSortKey);
        if (result == 0)
            result = options.collator.compare(left.absoluteFilePath, right.absoluteFilePath);
        // Numeric collation can equate distinct paths such as 1.png and 01.png.
        // Full scans and incremental insertion need the same total order.
        if (result == 0)
            result = left.absoluteFilePath.compare(right.absoluteFilePath, Qt::CaseSensitive);
        return options.sortDescending ? result > 0 : result < 0;
    }
};

QString normalizedPath(const QString &path)
{
    return path.normalized(QString::NormalizationForm_D);
}

bool hiddenInListing(const QFileInfo &entry, const QVFileEnumerator::CompatibleFileList &listing)
{
    if (entry.isHidden())
        return true;
    if (!listing.getIsRecursive())
        return false;

    // FSEvents reports descendants even if the full scan skips their hidden
    // parent. The explicitly opened root itself is exempt.
    const auto root = normalizedPath(QDir(listing.getBaseDir()).absolutePath());
    auto parent = entry.absolutePath();
    while (normalizedPath(parent) != root) {
        const QFileInfo folder(parent);
        if (folder.isHidden() || folder.absolutePath() == parent)
            return true;
        parent = folder.absolutePath();
    }
    return false;
}
} // namespace

QVFileEnumerator::CompatibleFileList QVFileEnumerator::scan(const QString &dirPath,
                                                            const ScanOptions &settings)
{
    const auto options = withInstalledFormats(settings);
    const bool recurse = QFile::exists(QDir(dirPath).filePath("qv-recurse.txt"));
    const QString physicalRoot = QFileInfo(dirPath).canonicalFilePath();
    struct statfs volume;
    const bool local = !physicalRoot.isEmpty()
            && ::statfs(QFile::encodeName(physicalRoot).constData(), &volume) == 0
            && (volume.f_flags & MNT_LOCAL);
    CompatibleFileList fileList(dirPath, recurse, physicalRoot, local);
    const QMimeDatabase mimeDb;
    const bool skipHiddenFiles = options.skipHiddenFiles;

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Avoid the FilesOnly flag since it makes Qt check isSymLink which causes performance problems
    // accessing SMB shares from macOS. We'll check isFile later to include only files.
    const QDirListing::IteratorFlags flags =
            (!skipHiddenFiles ? QDirListing::IteratorFlag::IncludeHidden
                              : QDirListing::IteratorFlags())
            | (recurse ? QDirListing::IteratorFlag::Recursive
                               | QDirListing::IteratorFlag::FollowDirSymlinks
                       : QDirListing::IteratorFlags());
    for (const QDirListing::DirEntry &entry : QDirListing(dirPath, flags)) {
        if (!entry.isFile())
            continue;
#else
    const QDir::Filters filters = QDir::Files | (!skipHiddenFiles ? QDir::Hidden : QDir::Filters());
    const QDirIterator::IteratorFlags flags = recurse
            ? QDirIterator::Subdirectories | QDirIterator::FollowSymlinks
            : QDirIterator::IteratorFlags();
    QDirIterator it(dirPath, filters, flags);
    while (it.hasNext()) {
        it.next();
        const QFileInfo entry = it.fileInfo();
#endif
        if (QvAsync::isCanceled())
            return fileList;
        if (auto file = compatibleFile(entry, options, mimeDb))
            fileList.append(std::move(*file));
    }

    const FileOrder order{ options };
    if (local && fileList.size() >= 1024 && options.sortMode == Qv::SortMode::Name
        && options.collator.locale().language() != QLocale::C) {
        // Keep ICU keys only for the bulk sort. Incremental changes use the same
        // collator directly, including the path tie-break for recursive scans.
        struct KeyedFile
        {
            QCollatorSortKey key;
            File file;
        };
        std::vector<KeyedFile> keyed;
        keyed.reserve(fileList.size());
        for (auto &file : fileList)
            keyed.push_back({ options.collator.sortKey(file.stringSortKey), std::move(file) });
        std::sort(keyed.begin(), keyed.end(), [&](const KeyedFile &a, const KeyedFile &b) {
            const int cmp = a.key.compare(b.key);
            return cmp == 0 ? order(a.file, b.file) : options.sortDescending ? cmp > 0 : cmp < 0;
        });
        auto dest = fileList.begin();
        for (auto &entry : keyed)
            *dest++ = std::move(entry.file);
    } else {
        std::sort(fileList.begin(), fileList.end(), order);
    }
    fileList.rebuildPathIndex();
    return fileList;
}

std::optional<QVFileEnumerator::CompatibleFileList>
QVFileEnumerator::scanChanges(CompatibleFileList current, const ScanOptions &settings,
                              const QSet<QString> &paths)
{
    // Enumerate bulk changes once instead of shifting the list for each entry.
    if (paths.size() > 64)
        return scan(current.getBaseDir(), settings);
    const auto options = withInstalledFormats(settings);
    const QMimeDatabase mimeDb;
    const FileOrder order{ options };
    QList<int> removals;
    QList<File> additions;
    QSet<QString> folded;
    for (const auto &path : paths) {
        if (QvAsync::isCanceled())
            return std::nullopt;
        const QFileInfo entry(path);
        const int index = current.indexOfPath(entry);
        const auto identity = normalizedPath(path);
        const auto key = identity.toCaseFolded();
        // A case-only rename can make both spellings resolve to the new file.
        if (folded.contains(key)
            || (index >= 0 && normalizedPath(current.at(index).absoluteFilePath) != identity))
            return scan(current.getBaseDir(), options);
        folded.insert(key);
        auto file = entry.isFile() && (!options.skipHiddenFiles || !hiddenInListing(entry, current))
                ? compatibleFile(entry, options, mimeDb)
                : std::nullopt;
        if (index >= 0) {
            const auto &old = current.at(index);
            if (file && file->numericSortKey == old.numericSortKey
                && file->stringSortKey == old.stringSortKey)
                continue;
            removals.append(index);
        }
        if (file)
            additions.append(std::move(*file));
    }
    if (removals.isEmpty() && additions.isEmpty())
        return std::nullopt;

    std::sort(removals.begin(), removals.end(), std::greater<int>());
    for (int index : removals)
        current.removeAt(index);
    for (auto &file : additions) {
        const auto position = std::lower_bound(current.cbegin(), current.cend(), file, order);
        current.insert(position, std::move(file));
    }
    current.rebuildPathIndex();
    return current;
}

void QVFileEnumerator::CompatibleFileList::rebuildPathIndex()
{
    pathIndex.clear();
    pathIndex.reserve(size());
    for (int index = 0; index < size(); ++index)
        pathIndex.insert(normalizedPath(at(index).absoluteFilePath).toCaseFolded(), index);
}

int QVFileEnumerator::CompatibleFileList::indexOfPath(const QFileInfo &file) const
{
    const auto path = normalizedPath(file.absoluteFilePath());
    const auto matches = [&](int index) {
        const auto &candidate = at(index).absoluteFilePath;
        const auto normalized = normalizedPath(candidate);
        return normalized == path
                || (normalized.compare(path, Qt::CaseInsensitive) == 0
                    && QFileInfo(candidate) == file);
    };
    if (pathIndex.isEmpty()) {
        for (int index = 0; index < size(); ++index)
            if (matches(index))
                return index;
        return -1;
    }

    const auto candidates = pathIndex.equal_range(path.toCaseFolded());
    int first = -1;
    for (auto it = candidates.first; it != candidates.second; ++it)
        if ((first < 0 || it.value() < first) && matches(it.value()))
            first = it.value();
    return first;
}

qint64 QVFileEnumerator::getRandomSortKey(const QString &filePath) const
{
    const QString seed = QString::number(baseRandomSortSeed, 16) + filePath;
    const QByteArray hash = QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Md5);
    return static_cast<qint64>(hash.toHex().left(16).toULongLong(nullptr, 16));
}

void QVFileEnumerator::setSortMode(const Qv::SortMode mode)
{
    Q_UNUSED(mode);
    constexpr Qv::SortMode fixedSortMode = Qv::SortMode::Name;
    if (sortMode == fixedSortMode)
        return;

    sortMode = fixedSortMode;
    emit sortParametersChanged();
}

void QVFileEnumerator::setSortDescending(const bool descending)
{
    Q_UNUSED(descending);
    constexpr bool fixedSortDescending = false;
    if (sortDescending == fixedSortDescending)
        return;

    sortDescending = fixedSortDescending;
    emit sortParametersChanged();
}

void QVFileEnumerator::applySettings(const ImageCoreSettings &settings)
{
    extensions = settings.extensions;
    mimeTypes = settings.mimeTypes;
    discoverFormatsOnScan = settings.discoverFormatsOnScan;
    allowMimeContentDetection = settings.allowMimeContentDetection;
    skipHiddenFiles = settings.skipHiddenFiles;
}
