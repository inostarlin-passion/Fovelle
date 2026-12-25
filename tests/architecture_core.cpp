#include "fileoperations.h"
#include "filenavigation.h"
#include "qvimagecore.h"
#include "windowsession.h"

#include <QFile>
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
        QCOMPARE(core.goToFile(Mode::Previous), Result::SingleImage);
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
        QCOMPARE(core.goToFile(Mode::Previous), Result::SingleImage);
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
        QCOMPARE(core.goToFile(Mode::Next), Result::SingleImage);
        core.shutdownAsyncWork();
    }
};

QTEST_MAIN(ArchitectureCore)
#include "architecture_core.moc"
