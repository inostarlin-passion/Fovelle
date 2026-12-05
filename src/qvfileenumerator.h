#ifndef QVFILEENUMERATOR_H
#define QVFILEENUMERATOR_H

#include "imagecoresettings.h"
#include "asyncwork.h"
#include <QSet>
#include <QHash>
#include <optional>
#include <QCollator>
#include <QList>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#  include <QDirListing>
#endif
#include <QFileInfo>
#include <QObject>

class QVFileEnumerator : public QObject
{
    Q_OBJECT
public:
    struct CompatibleFile
    {
        QString absoluteFilePath;
        qint64 numericSortKey;
        QString stringSortKey;
    };

    class CompatibleFileList : public QList<CompatibleFile>
    {
    public:
        CompatibleFileList() = default;

        explicit CompatibleFileList(const QString &baseDir, const bool isRecursive,
                                    const QString &physicalBaseDir = { }, bool local = false)
            : baseDir(baseDir),
              physicalBaseDir(physicalBaseDir),
              isRecursive(isRecursive),
              local(local)
        {
        }

        QString getBaseDir() const { return baseDir; }
        QString getPhysicalBaseDir() const { return physicalBaseDir; }

        bool getIsRecursive() const { return isRecursive; }
        bool isLocal() const { return local; }
        int indexOfPath(const QFileInfo &file) const;

    private:
        friend class QVFileEnumerator;
        void rebuildPathIndex();
        QMultiHash<QString, int> pathIndex;

        QString baseDir;
        QString physicalBaseDir;
        bool isRecursive{ false };
        bool local = false;
    };

    explicit QVFileEnumerator(QObject *parent = nullptr);
    QVFileEnumerator(const ImageCoreSettings &settings, QObject *parent);

    struct ScanOptions
    {
        QSet<QString> extensions;
        QSet<QString> mimeTypes;
        Qv::SortMode sortMode = Qv::SortMode::Name;
        bool sortDescending = false;
        bool allowMimeContentDetection = false;
        bool skipHiddenFiles = false;
        quint32 randomSeed = 0;
        QCollator collator;
        bool discoverFormatsOnScan = false;
    };
    ScanOptions scanOptions() const;
    static CompatibleFileList scan(const QString &dirPath, const ScanOptions &options);
    static std::optional<CompatibleFileList>
    scanChanges(CompatibleFileList current, const ScanOptions &options, const QSet<QString> &paths);
    CompatibleFileList getCompatibleFiles(const QString &dirPath) const;
    QvAsync::Ticket scanAsync(const QString &dirPath, QObject *receiver,
                              std::function<void(CompatibleFileList)> completion,
                              std::shared_ptr<void> sourceLifetime = { }) const;
    bool getIsLoopFoldersEnabled() const { return isLoopFoldersEnabled; }
    Qv::SortMode getSortMode() const { return sortMode; }
    void setSortMode(const Qv::SortMode mode);
    bool getSortDescending() const { return sortDescending; }
    void setSortDescending(const bool descending);
    void applySettings(const ImageCoreSettings &settings);

signals:
    void sortParametersChanged();

protected:
    qint64 getRandomSortKey(const QString &filePath) const;

private:
    const quint32 baseRandomSortSeed{ static_cast<quint32>(
            std::chrono::system_clock::now().time_since_epoch().count()) };

    QCollator collator;

    QSet<QString> extensions;
    QSet<QString> mimeTypes;
    bool discoverFormatsOnScan = false;
    bool isLoopFoldersEnabled{ false };
    Qv::SortMode sortMode{ Qv::SortMode::Name };
    bool sortDescending{ false };
    bool allowMimeContentDetection{ false };
    bool skipHiddenFiles{ false };
};

#endif // QVFILEENUMERATOR_H
