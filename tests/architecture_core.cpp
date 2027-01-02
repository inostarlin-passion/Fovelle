#include "fileoperations.h"
#include "filenavigation.h"
#include "qvimagecore.h"
#include "windowsession.h"

#include <QFile>
#include <fcntl.h>
#include <sys/stat.h>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

class ArchitectureCore : public QObject
{
    Q_OBJECT

private slots:
    void staleDeletion()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("sample.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("old"), 3);
        file.close();
        const auto target = FileOperations::captureDeleteTarget(path);
        QVERIFY(target);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(file.write("replacement"), 11);
        file.close();
        QVERIFY(!FileOperations::remove(*target, true).success);
        QVERIFY(file.exists());
        QVERIFY(FileOperations::remove(*FileOperations::captureDeleteTarget(path), true).success);
        QVERIFY(!file.exists());
    }

    void directoryIsNotADeleteTarget()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(!FileOperations::captureDeleteTarget(dir.path()));
    }

    void sameLengthEditInvalidatesDeletion()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("image.png"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("abc"), 3);
        file.close();
        const auto target = FileOperations::captureDeleteTarget(file.fileName());
        QVERIFY(target);
        struct stat info;
        const auto path = QFile::encodeName(file.fileName());
        QCOMPARE(::stat(path.constData(), &info), 0);
        const timespec times[]{ info.st_atimespec, info.st_mtimespec };
        QTest::qWait(10);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("xyz"), 3);
        file.close();
        QCOMPARE(::utimensat(AT_FDCWD, path.constData(), times, 0), 0);
        QVERIFY(!FileOperations::matches(*target));
        QVERIFY(file.exists());
        const auto link = dir.filePath("link.png");
        QVERIFY(file.link(link));
        const auto entry = FileOperations::captureDeleteTarget(link);
        QVERIFY(entry && FileOperations::remove(*entry, true).success);
        QVERIFY(file.exists());
    }

    void clipboardColorSettings()
    {
        ImageCoreSettings settings;
        settings.colorSpaceConversion = Qv::ColorSpaceConversion::SRgb;
        QVImageCore core(settings);
        QImage image(20, 15, QImage::Format_RGB32);
        image.setColorSpace(QColorSpace::DisplayP3);
        image.fill(Qt::green);
        core.loadClipboardImage(image);
        QSignalSpy requests(&core, &QVImageCore::imageRequestStarted);
        settings.colorSpaceConversion = Qv::ColorSpaceConversion::DisplayP3;
        core.applySettings(settings);
        QCOMPARE(requests.size(), 0);
        const auto &details = core.getCurrentFileDetails();
        QVERIFY(details.isPixmapLoaded && details.fileInfo.filePath().isEmpty());
        QCOMPARE(details.actualColorSpace, image.colorSpace());
        QCOMPARE(core.clipboardImage().pixelColor(0, 0), image.pixelColor(0, 0));
        QVERIFY(!core.thumbnailNavigationBusy());
    }

    void numericTiesMatchFullScan()
    {
        QTemporaryDir dir;
        QVFileEnumerator::ScanOptions options;
        options.extensions = { ".png" };
        options.collator = QCollator(QLocale::English);
        options.collator.setNumericMode(true);
        const auto a = dir.filePath("1.png");
        const auto b = dir.filePath("01.png");
        // The native backend can break numeric ties in case-sensitive mode.
        // Exercise production settings and also require a genuine tie.
        for (auto mode : { Qt::CaseSensitive, Qt::CaseInsensitive }) {
            options.collator.setCaseSensitivity(mode);
            if (mode == Qt::CaseInsensitive)
                QCOMPARE(options.collator.compare(a, b), 0);
            for (bool descending : { false, true }) {
                options.sortDescending = descending;
                for (const auto &first : { a, b }) {
                    const auto second = first == a ? b : a;
                    QVERIFY(QFile(first).open(QIODevice::WriteOnly));
                    const auto initial = QVFileEnumerator::scan(dir.path(), options);
                    QVERIFY(QFile(second).open(QIODevice::WriteOnly));
                    const auto delta = QVFileEnumerator::scanChanges(initial, options, { second });
                    QVERIFY(delta && delta->size() == 2);
                    const auto full = QVFileEnumerator::scan(dir.path(), options);
                    QCOMPARE(full.size(), 2);
                    QCOMPARE(delta->first().absoluteFilePath, full.first().absoluteFilePath);
                    QCOMPARE(full.first().absoluteFilePath, descending ? a : b);
                    QVERIFY(QFile::remove(a) && QFile::remove(b));
                }
            }
        }
    }

    void hiddenAncestorMatchesFullScan()
    {
        QTemporaryDir dir;
        QVERIFY(QFile(dir.filePath("qv-recurse.txt")).open(QIODevice::WriteOnly));
        QVERIFY(QDir(dir.path()).mkpath(".hidden/photos"));
        const auto path = dir.filePath(".hidden/photos/b.png");
        QVFileEnumerator::ScanOptions options;
        options.extensions = { ".png" };
        options.skipHiddenFiles = true;
        const auto initial = QVFileEnumerator::scan(dir.path(), options);
        QVERIFY(initial.getIsRecursive());
        QVERIFY(QFile(path).open(QIODevice::WriteOnly));
        const auto delta = QVFileEnumerator::scanChanges(initial, options, { path });
        QVERIFY(QVFileEnumerator::scan(dir.path(), options).isEmpty());
        QVERIFY(!delta || delta->isEmpty());
        options.skipHiddenFiles = false;
        const auto visible = QVFileEnumerator::scanChanges(initial, options, { path });
        QVERIFY(visible && visible->size() == 1);
    }

    void reloadRefreshesDirtyListing()
    {
        QTemporaryDir dir;
        QImage image(10, 10, QImage::Format_RGB32);
        image.fill(Qt::blue);
        const auto path = dir.filePath("a.png");
        QVERIFY(image.save(path));
        QVImageCore core;
        const auto &details = core.getCurrentFileDetails();
        core.loadFile(path);
        QTRY_COMPARE(details.loadedIndexInFolder, 0);
        QVERIFY(image.save(dir.filePath("b.png")));
        core.markFolderInfoDirty();
        core.loadFile(path, true);
        QTRY_VERIFY(!core.thumbnailNavigationBusy());
        QTRY_VERIFY_WITH_TIMEOUT(core.thumbnailListingReady(), 1000);
        QCOMPARE(details.folderFileInfoList.size(), 2);
    }

    void sessionCompatibility()
    {
        const QJsonObject legacy{ { "geometry", QStringLiteral("YWJj") },
                                  { "windowOnTop", true },
                                  { "titlebarHidden", true },
                                  { "path", QStringLiteral("/图片/image.png") },
                                  { "baseDir", QStringLiteral("/图片") },
                                  { "graphicsView", QJsonObject{ { "zoom", 1.5 } } } };
        const auto state = WindowSession::decode(legacy);
        QCOMPARE(state.geometry, QByteArray("abc"));
        QCOMPARE(WindowSession::encode(state), legacy);
        const auto empty = WindowSession::decode({ });
        QVERIFY(empty.path.isEmpty());
        QVERIFY(!empty.windowOnTop && !empty.titlebarHidden);
    }

    void navigationHints()
    {
        using Mode = Qv::GoToFileMode;
        QVERIFY(FileNavigation::destination(Mode::Previous, 0, 0, 3, false).reachedEnd);
        QVERIFY(FileNavigation::destination(Mode::Previous, -1, 0, 3, false).reachedEnd);
        QCOMPARE(FileNavigation::destination(Mode::Previous, 0, 0, 3, true).index, 2);
        QCOMPARE(FileNavigation::destination(Mode::Previous, -1, 0, 3, true).index, 2);
        QCOMPARE(FileNavigation::destination(Mode::Next, 2, 0, 3, true).index, 0);
        QCOMPARE(FileNavigation::destination(Mode::Random, 1, 0, 2, false).index, 0);
        QCOMPARE(FileNavigation::destination(Mode::Random, -1, 0, 1, false).index, 0);
        bool reachedFirst = false;
        for (int attempt = 0; attempt < 32 && !reachedFirst; ++attempt)
            reachedFirst = FileNavigation::destination(Mode::Random, -1, 0, 2, false).index == 0;
        QVERIFY(reachedFirst);
    }

    void navigationCycles()
    {
        using Mode = Qv::GoToFileMode;
        for (int count = 0; count <= 512; ++count) {
            for (auto mode : { Mode::Next, Mode::Previous }) {
                const int d = mode == Mode::Next ? 1 : -1;
                const auto outside = FileNavigation::destination(mode, -1, 0, count, true);
                QCOMPARE(outside.index, count && d > 0 ? 0 : count - 1);
                int index = 0;
                for (int step = 0; step < count; ++step) {
                    const auto target = FileNavigation::destination(mode, index, 0, count, true);
                    QVERIFY(!target.reachedEnd);
                    QCOMPARE(target.direction, d);
                    QCOMPARE(target.index, (index + d + count) % count);
                    QCOMPARE(target.index == 0, step + 1 == count);
                    index = target.index;
                }
            }
        }
    }

    void defaultCatalogOpensDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(14, 9, QImage::Format_RGB32);
        image.fill(Qt::blue);
        const auto file = dir.filePath("test.png");
        QVERIFY(image.save(file));
        QVImageCore core;
        core.loadFile(dir.path());
        QTRY_COMPARE_WITH_TIMEOUT(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), file,
                                  5000);
    }

    void directoryDeltaMatchesFullScan()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto touch = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly);
        };
        QVFileEnumerator::ScanOptions options;
        options.collator.setNumericMode(true);
        options.extensions = { ".jpg" };
        const auto old = dir.filePath("旧件 3.jpg");
        const auto moved = dir.filePath("新件 10.jpg");
        const auto initial = dir.filePath("新件 2.jpg");
        const auto hidden = dir.filePath(".hidden.jpg");
        options.skipHiddenFiles = true;
        QVERIFY(touch(old));
        QVERIFY(touch(initial));
        auto listing = QVFileEnumerator::scan(dir.path(), options);
        QCOMPARE(listing.size(), 2);

        QVERIFY(QFile::rename(old, moved));
        QVERIFY(touch(hidden));
        const auto updated =
                QVFileEnumerator::scanChanges(listing, options, { old, moved, hidden });
        QVERIFY(updated);
        const auto rescanned = QVFileEnumerator::scan(dir.path(), options);
        QCOMPARE(updated->size(), rescanned.size());
        for (int i = 0; i < rescanned.size(); ++i)
            QCOMPARE(updated->at(i).absoluteFilePath, rescanned.at(i).absoluteFilePath);
        QCOMPARE(updated->indexOfPath(QFileInfo(moved)), 1);
        QCOMPARE(updated->indexOfPath(QFileInfo(old)), -1);
        QVERIFY(!QVFileEnumerator::scanChanges(*updated, options, { initial, hidden }));
    }

    void navigateStaleListing()
    {
        using Mode = Qv::GoToFileMode;
        using Result = QVImageCore::GoToFileResult;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(10, 10, QImage::Format_RGB32);
        image.fill(Qt::blue);
        const auto a = dir.filePath("a.png");
        const auto b = dir.filePath("b.png");
        const auto c = dir.filePath("c.png");
        const auto hidden = dir.filePath(".hidden.png");
        QVERIFY(image.save(a) && image.save(b) && image.save(c) && image.save(hidden));
        QVImageCore core;
        const auto &details = core.getCurrentFileDetails();
        core.loadFile(b);
        QTRY_COMPARE(details.loadedIndexInFolder, 1);
        QCOMPARE(details.folderFileInfoList.size(), 3);
        QVERIFY(QFile::remove(c));
        QCOMPARE(core.goToFile(Mode::Next), Result::LoadRequested);
        QTRY_COMPARE(details.fileInfo.absoluteFilePath(), a);
        QVERIFY(QFile::remove(b));
        QCOMPARE(core.goToFile(Mode::Next), Result::LoadRequested);
        QTRY_VERIFY(!core.thumbnailNavigationBusy());
        QCOMPARE(details.fileInfo.absoluteFilePath(), a);
        core.markFolderInfoDirty();
        core.refreshThumbnailListing();
        QTRY_COMPARE(details.folderFileInfoList.size(), 1);
        core.loadFile(hidden);
        QTRY_COMPARE(details.fileInfo.absoluteFilePath(), hidden);
        QCOMPARE(details.loadedIndexInFolder, -1);
        QCOMPARE(core.goToFile(Mode::Previous), Result::LoadRequested);
        QTRY_COMPARE(details.fileInfo.absoluteFilePath(), a);
        QCOMPARE(core.goToFile(Mode::Previous), Result::Unchanged);
    }

    void injectedSettings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(14, 9, QImage::Format_RGB32);
        image.fill(Qt::red);
        const QString path = dir.filePath("test.png");
        QVERIFY(image.save(path));
        ImageCoreSettings settings;
        settings.colorSpaceConversion = Qv::ColorSpaceConversion::SRgb;
        settings.extensions = { QStringLiteral(".png") };
        settings.allowMimeContentDetection = false;
        QVImageCore core(settings);
        QSignalSpy changed(&core, &QVImageCore::fileChanged);
        core.loadFile(path);
        QTRY_VERIFY_WITH_TIMEOUT(core.getCurrentFileDetails().isPixmapLoaded, 5000);
        QVERIFY(!changed.isEmpty());
        QCOMPARE(core.getCurrentFileDetails().baseImageSize, image.size());
        QCOMPARE(core.getCurrentFileDetails().targetColorSpace, QColorSpace(QColorSpace::SRgb));
        QTRY_COMPARE(core.getCurrentFileDetails().loadedIndexInFolder, 0);
        using Result = QVImageCore::GoToFileResult;
        using Mode = Qv::GoToFileMode;
        QCOMPARE(core.goToFile(Mode::Previous), Result::Unchanged);
        QCOMPARE(core.goToFile(Mode::Next, 0, FileNavigation::Origin::Slideshow),
                 Result::Unchanged);
        QCOMPARE(core.goToFile(Mode::Next, 0, FileNavigation::Origin::AfterDelete),
                 Result::Unavailable);
        QCOMPARE(core.goToFile(Mode::First), Result::Unchanged);
        core.markFolderInfoDirty();
        QCOMPARE(core.goToFile(Mode::Next), Result::Unchanged);
        QTRY_VERIFY(core.thumbnailListingReady());
        settings.colorSpaceConversion = Qv::ColorSpaceConversion::DisplayP3;
        core.applySettings(settings);
        QCOMPARE(core.goToFile(Mode::Next), Result::Unavailable);
        QTRY_COMPARE_WITH_TIMEOUT(core.getCurrentFileDetails().targetColorSpace,
                                  QColorSpace(QColorSpace::DisplayP3), 5000);
        QTRY_VERIFY(core.thumbnailListingReady());
        QCOMPARE(core.goToFile(Mode::Next), Result::Unchanged);
        core.shutdownAsyncWork();
    }
};

QTEST_MAIN(ArchitectureCore)
#include "architecture_core.moc"
