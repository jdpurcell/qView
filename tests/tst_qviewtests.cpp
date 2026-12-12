#include <limits>
#include <QtTest>
#include <QFile>
#include <QFileDialog>
#include <QBuffer>
#include <QDataStream>
#include <QImageReader>
#include <QSignalSpy>
#include <QSettings>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QScopeGuard>
#include <QMessageBox>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>

#include <algorithm>

#include "customcommand.h"
#include "qvapplication.h"
#include "qvimageloader.h"
#include "qvoptionsdialog.h"
#include "simpscript.h"

class ImageLoaderTests : public QObject
{
    Q_OBJECT

private slots:
    void testAnimationStillPlays();
    void testMultiFrameImages();
    void testImageLoaderFrameCache();
    void testImageLoaderFrameRequestsInFlight();
    void testMultiFrameCore();
    void testMultiFrameReplacement();
    void testSampleTiff();
    void testImageLoaderPriorities();
    void testNavigationAdvancesPreloadWindow();
    void testJumpRetiresQueuedPreloads();
    void testImageLoaderWorkConserving();
    void testImageLoaderForegroundBypassesBudget();
    void testImageLoaderCacheAndAttachment();
    void testImageLoaderRetainedDuringDelivery();
    void testImageLoaderForegroundRequestPreservesCache();
    void testImageLoaderSupersededForegroundDiscarded();
    void testImageLoaderDisabledRetention();
    void testImageLoaderCachedErrorRetry();
    void testImageLoaderDestructionDuringLoad();
};

class ActionManagerTests : public QObject
{
    Q_OBJECT

private slots:
    void testMultiFrameView();
    void testPixmapChangeAcrossDpi();
    void testClonedActionsUntracked();
};

class SimpScriptTests : public QObject
{
    Q_OBJECT

private slots:
    void testScript();
    void testRecursiveExpressionDepth();
    void testParserNestingLimits();
    void testErrors_data();
    void testErrors();
    void testHostRegistration();
    void testExtensionsAndTypeTests();
    void testHostCollections();
    void testHostCallbacksAndFromScalar();
    void testCustomCommand();
};

static QString createTestImage(const QTemporaryDir &dir, const QString &name, const QColor color)
{
    const QString path = dir.filePath(name + ".png");
    QImage image(32, 32, QImage::Format_RGB32);
    image.fill(color);
    if (!image.save(path))
        return {};
    return path;
}

// Uncompressed RGB TIFF pages with differing sizes and embedded ICC profiles.
static QString createTestTiff(const QTemporaryDir &dir, const int pageCount = 2)
{
    QFile file(dir.filePath("pages.tif"));
    if (!file.open(QIODevice::WriteOnly))
        return {};
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("II", 2);
    out << quint16(42) << quint32(8);
    const QByteArray profile = QColorSpace(QColorSpace::DisplayP3).iccProfile();
    for (int page = 0; page < pageCount; ++page)
    {
        const quint32 width = page == 0 ? 16 : 32;
        const quint32 height = page == 0 ? 12 : 24;
        const quint32 bitsOffset = file.pos() + 2 + 11 * 12 + 4;
        const quint32 profileOffset = bitsOffset + 6;
        const quint32 pixelsOffset = profileOffset + profile.size();
        out << quint16(11);
        const auto tag = [&out](quint16 id, quint16 type, quint32 count, quint32 value) {
            out << id << type << count << value;
        };
        tag(256, 4, 1, width);
        tag(257, 4, 1, height);
        tag(258, 3, 3, bitsOffset);
        tag(259, 3, 1, 1);
        tag(262, 3, 1, 2);
        tag(273, 4, 1, pixelsOffset);
        tag(277, 3, 1, 3);
        tag(278, 4, 1, height);
        tag(279, 4, 1, width * height * 3);
        tag(284, 3, 1, 1);
        tag(34675, 7, profile.size(), profileOffset);
        out << quint32(page + 1 < pageCount ? pixelsOffset + width * height * 3 : 0);
        out << quint16(8) << quint16(8) << quint16(8);
        out.writeRawData(profile.constData(), profile.size());
        for (quint32 pixel = 0; pixel < width * height; ++pixel)
            out << quint8(page == 0 ? 180 : 60) << quint8(100) << quint8(80);
    }
    return file.fileName();
}

static QString createTestIcon(const QTemporaryDir &dir)
{
    QList<QByteArray> images;
    for (int size : {16, 32})
    {
        QImage image(size, size, QImage::Format_ARGB32);
        image.fill(size == 16 ? Qt::red : Qt::blue);
        QByteArray data;
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG"))
            return {};
        images.append(data);
    }
    QFile file(dir.filePath("images.ico"));
    if (!file.open(QIODevice::WriteOnly))
        return {};
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint16(0) << quint16(1) << quint16(2);
    quint32 offset = 6 + 2 * 16;
    for (int i = 0; i < images.size(); ++i)
    {
        out << quint8(i == 0 ? 16 : 32) << quint8(i == 0 ? 16 : 32)
            << quint8(0) << quint8(0) << quint16(1) << quint16(32)
            << quint32(images[i].size()) << offset;
        offset += images[i].size();
    }
    for (const auto &data : images)
        out.writeRawData(data.constData(), data.size());
    return file.fileName();
}

void ImageLoaderTests::testAnimationStillPlays()
{
    QTemporaryDir dir;
    QFile file(dir.filePath("animation.gif"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    // Two one-pixel frames, a global black/white palette, and a repeating animation.
    const QByteArray gif = QByteArray::fromHex(
        "47494638396101000100800000000000ffffff"
        "21ff0b4e45545343415045322e300301000000"
        "21f90400640000002c0000000001000100000202440100"
        "21f90400640000002c00000000010001000002024c01003b");
    QCOMPARE(file.write(gif), gif.size());
    file.close();
    QVImageCore core;
    QSignalSpy files(&core, &QVImageCore::fileChanged);
    core.loadFile(file.fileName());
    QTRY_COMPARE(files.size(), 1);
    QVERIFY(core.getCurrentFileDetails().isMovieLoaded);
    QVERIFY(!core.getCurrentFileDetails().isMultiFrameImage);
    QCOMPARE(core.getLoadedMovie().state(), QVMovie::Running);
    core.jumpToNextFrame();
    QCOMPARE(core.getLoadedMovie().state(), QVMovie::Paused);
    QCOMPARE(core.getLoadedMovie().currentFrameNumber(), 1);
    core.jumpToPreviousFrame();
    QCOMPARE(core.getLoadedMovie().currentFrameNumber(), 0);
}

void ImageLoaderTests::testMultiFrameImages()
{
    QTemporaryDir dir;
    const QString tiff = createTestTiff(dir);
    const QString icon = createTestIcon(dir);
    QVERIFY(!tiff.isEmpty());
    QVERIFY(!icon.isEmpty());
    QVImageLoader loader;
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.requestImage(tiff);
    QTRY_COMPARE(ready.size(), 1);
    auto result = qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1));
    QVERIFY(!result.errorData.has_value());
    QVERIFY(result.isMultiFrameImage);
    QCOMPARE(result.frameCount, 2);
    QCOMPARE(result.frameNumber, 0);
    QCOMPARE(result.image.size(), QSize(16, 12));

    loader.requestImage(tiff, false, 1);
    QTRY_COMPARE(ready.size(), 1);
    result = qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1));
    QVERIFY(!result.errorData.has_value());
    QCOMPARE(result.frameNumber, 1);
    QCOMPARE(result.image.size(), QSize(32, 24));

    loader.requestImage(icon);
    QTRY_COMPARE(ready.size(), 1);
    result = qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1));
    QVERIFY(!result.errorData.has_value());
    QVERIFY(result.isMultiFrameImage);
    QCOMPARE(result.frameNumber, 1);
    QCOMPARE(result.image.size(), QSize(32, 32));
    loader.requestImage(icon, false, 0);
    QTRY_COMPARE(ready.size(), 1);
    result = qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1));
    QVERIFY(!result.errorData.has_value());
    QCOMPARE(result.image.size(), QSize(16, 16));

    loader.requestImage(dir.filePath("missing.tif"), false, 99);
    QTRY_COMPARE(ready.size(), 1);
    result = qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1));
    QVERIFY(result.errorData.has_value());
    QCOMPARE(result.frameNumber, 0);
}

void ImageLoaderTests::testImageLoaderFrameCache()
{
    QTemporaryDir dir;
    for (const QString &path : {createTestTiff(dir), createTestIcon(dir)})
    {
        const bool isIcon = path.endsWith(".ico");
        const int defaultFrame = isIcon ? 1 : 0;
        const int otherFrame = isIcon ? 0 : 1;
        QVImageLoader loader;
        QSignalSpy ready(&loader, &QVImageLoader::imageReady);
        QSignalSpy started(&loader, &QVImageLoader::loadStarted);
        const QList<QVImageLoader::DesiredImage> desired {{path, 0}};
        loader.requestImage(path);
        loader.setDesiredImages(desired);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, defaultFrame);
        QCOMPARE(started.size(), 1);

        loader.requestImage(path, false, otherFrame);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, otherFrame);
        QCOMPARE(started.size(), 2);

        // Preload maintenance retains the selected page, and a matching request hits the cache.
        loader.setDesiredImages(desired);
        loader.requestImage(path, false, otherFrame);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, otherFrame);
        QCOMPARE(started.size(), 2);

        loader.requestImage(path);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, defaultFrame);
        QCOMPARE(started.size(), 3);

        // Default selection and an explicit frame remain distinct even when they decode the same image.
        loader.requestImage(path, false, defaultFrame);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, defaultFrame);
        QCOMPARE(started.size(), 4);
    }
}

void ImageLoaderTests::testImageLoaderFrameRequestsInFlight()
{
    QTemporaryDir dir;
    const QString path = createTestTiff(dir);
    QVImageLoader loader;
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    QSignalSpy started(&loader, &QVImageLoader::loadStarted);

    // A foreground request for a different page must not accept the default preload's result.
    loader.setDesiredImages({{path, 1}});
    const quint64 requestId = loader.requestImage(path, false, 1);
    loader.setDesiredImages({{path, 0}});
    QCOMPARE(started.size(), 1);
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.at(0).at(0).toULongLong(), requestId);
    auto result = qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1));
    QVERIFY(!result.errorData.has_value());
    QCOMPARE(result.frameNumber, 1);
    QCOMPARE(result.image.size(), QSize(32, 24));
    QCOMPARE(started.size(), 2);

    // A queued cached delivery must also be superseded when its frame selection changes.
    loader.requestImage(path, false, 1);
    const quint64 defaultRequest = loader.requestImage(path);
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.at(0).at(0).toULongLong(), defaultRequest);
    QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, 0);
    QCOMPARE(started.size(), 3);

    // If requests switch back to the in-flight selection, that job can be used directly.
    loader.requestImage(path, false, 1);
    loader.requestImage(path);
    const quint64 latestRequest = loader.requestImage(path, false, 1);
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.at(0).at(0).toULongLong(), latestRequest);
    QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, 1);
    QCOMPARE(started.size(), 4);

    // A fresh explicit request decodes the requested page in one job.
    loader.clear();
    loader.requestImage(path, false, 1);
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(qvariant_cast<QVImageLoader::Result>(ready.takeFirst().at(1)).frameNumber, 1);
    QCOMPARE(started.size(), 5);
}

void ImageLoaderTests::testMultiFrameCore()
{
    QTemporaryDir dir;
    const QString path = createTestTiff(dir);
    QVImageCore core;
    QSignalSpy files(&core, &QVImageCore::fileChanged);
    core.loadFile(path);
    QTRY_COMPARE(files.size(), 1);
    QVERIFY(core.getCurrentFileDetails().isMultiFrameImage);
    QVERIFY(!core.getCurrentFileDetails().isMovieLoaded);
    QCOMPARE(core.getLoadedMovie().state(), QVMovie::NotRunning);
    core.jumpToPreviousFrame();
    QTRY_COMPARE(files.size(), 2);
    QCOMPARE(core.getCurrentFileDetails().frameNumber, 1);
    QCOMPARE(core.getCurrentFileDetails().baseImageSize, QSize(32, 24));
    QCOMPARE(core.getCurrentFileDetails().loadedPixmapSize, QSize(32, 24));
    { // Release the reader's file handle before testing deletion on Windows.
        QImageReader reader(path);
        reader.setAutoTransform(true);
        QVERIFY(reader.jumpToImage(1));
        QImage expected = reader.read();
        QVERIFY(expected.colorSpace().isValid());
        if (core.getCurrentFileDetails().targetColorSpace.isValid())
            expected.convertToColorSpace(core.getCurrentFileDetails().targetColorSpace);
        QCOMPARE(core.getLoadedPixmap().toImage().pixelColor(0, 0), expected.pixelColor(0, 0));
    }
    core.jumpToNextFrame();
    QTRY_COMPARE(files.size(), 3);
    QCOMPARE(core.getCurrentFileDetails().frameNumber, 0);
    QCOMPARE(core.getCurrentFileDetails().baseImageSize, QSize(16, 12));

    // Late frame results must not replace a newly requested file or reopen a closed image.
    core.jumpToNextFrame();
    core.loadFile(createTestImage(dir, "single", Qt::green));
    QTRY_COMPARE(files.size(), 4);
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    QCOMPARE(files.size(), 4);
    QVERIFY(!core.getCurrentFileDetails().isMultiFrameImage);
    core.loadFile(path);
    QTRY_COMPARE(files.size(), 5);
    core.jumpToNextFrame();
    core.closeImage();
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    QCOMPARE(files.size(), 6);
    QVERIFY(!core.getCurrentFileDetails().isPixmapLoaded);

    core.loadFile(path);
    QTRY_COMPARE(files.size(), 7);
    QVERIFY(QFile::remove(path));
    core.jumpToNextFrame();
    QTRY_COMPARE(files.size(), 8);
    QVERIFY(core.getCurrentFileDetails().errorData.has_value());
    QVERIFY(!core.getCurrentFileDetails().isPixmapLoaded);
    QVERIFY(core.getLoadedPixmap().isNull());
    // Page failures have the same limitations as file failures: reopen to recover.
    QVERIFY(!core.getCurrentFileDetails().isMultiFrameImage);
    QCOMPARE(core.getCurrentFileDetails().baseImageSize, QSize());
    core.jumpToNextFrame();
    QCOMPARE(files.size(), 8);

    QCOMPARE(createTestTiff(dir), path);
    core.loadFile(path);
    QTRY_COMPARE(files.size(), 9);
    QVERIFY(!core.getCurrentFileDetails().errorData.has_value());
    QVERIFY(core.getCurrentFileDetails().isPixmapLoaded);
    QCOMPARE(core.getCurrentFileDetails().frameNumber, 0);
    QCOMPARE(core.getCurrentFileDetails().baseImageSize, QSize(16, 12));
}

void ImageLoaderTests::testMultiFrameReplacement()
{
    QTemporaryDir dir;
    const QString path = createTestTiff(dir);
    QVImageCore core;
    QSignalSpy files(&core, &QVImageCore::fileChanged);
    core.loadFile(path);
    QTRY_COMPARE(files.size(), 1);

    QCOMPARE(createTestTiff(dir, 3), path);
    core.jumpToNextFrame();
    QTRY_COMPARE(files.size(), 2);
    QCOMPARE(core.getCurrentFileDetails().frameCount, 3);
    core.jumpToNextFrame();
    QTRY_COMPARE(files.size(), 3);
    QCOMPARE(core.getCurrentFileDetails().frameNumber, 2);

    QCOMPARE(createTestTiff(dir, 1), path);
    core.jumpToNextFrame();
    QTRY_COMPARE(files.size(), 4);
    QVERIFY(!core.getCurrentFileDetails().isMultiFrameImage);
    QVERIFY(!core.getCurrentFileDetails().isMovieLoaded);
    QCOMPARE(core.getCurrentFileDetails().frameCount, 1);
    QCOMPARE(core.getCurrentFileDetails().baseImageSize, QSize(16, 12));
}

void ImageLoaderTests::testSampleTiff()
{
    const QString path = qEnvironmentVariable("QVIEW_TEST_TIFF");
    if (path.isEmpty())
        QSKIP("Set QVIEW_TEST_TIFF to validate an external multipage TIFF.");
    QVImageCore core;
    QSignalSpy files(&core, &QVImageCore::fileChanged);
    core.loadFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(files.size(), 1, 30000);
    QVERIFY(core.getCurrentFileDetails().isMultiFrameImage);
    QCOMPARE(core.getCurrentFileDetails().frameNumber, 0);
    const int count = core.getCurrentFileDetails().frameCount;
    QVERIFY(count > 1);
    for (int i = 0; i < count; ++i)
    {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        if (i > 0)
            QVERIFY(reader.jumpToImage(i));
        QImage expected = reader.read();
        QVERIFY(!expected.isNull());
        if (!expected.colorSpace().isValid())
            expected.setColorSpace(QColorSpace::SRgb);
        if (core.getCurrentFileDetails().targetColorSpace.isValid())
            expected.convertToColorSpace(core.getCurrentFileDetails().targetColorSpace);
        QCOMPARE(core.getLoadedPixmap().toImage(), QPixmap::fromImage(expected).toImage());
        core.jumpToNextFrame();
        QTRY_COMPARE_WITH_TIMEOUT(files.size(), i + 2, 30000);
    }
    QCOMPARE(core.getCurrentFileDetails().frameNumber, 0);
    QVERIFY(!core.getCurrentFileDetails().isMovieLoaded);
}

void ImageLoaderTests::testNavigationAdvancesPreloadWindow()
{
    auto &settings = qvApp->getSettingsManager();
    const int previousMode = settings.getInteger("preloadingmode");
    QSettings().setValue("options/preloadingmode", static_cast<int>(Qv::PreloadMode::Extended));
    settings.loadSettings();
    const auto restore = qScopeGuard([&settings, previousMode] {
        QThreadPool::globalInstance()->waitForDone();
        QSettings().setValue("options/preloadingmode", previousMode);
        settings.loadSettings();
    });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QStringList paths;
    for (int i = 0; i < 10; ++i)
        paths.append(createTestImage(dir, QString::number(i), Qt::red));
    QVImageCore core;
    core.setSortMode(Qv::SortMode::Name);
    core.setSortDescending(false);
    auto *loader = core.findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy started(loader, &QVImageLoader::loadStarted);
    QSignalSpy changed(&core, &QVImageCore::fileChanged);
    core.loadFile(paths[4]);
    QTRY_COMPARE(changed.size(), 1);
    QTRY_COMPARE(started.size(), 7);
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();

    started.clear();
    core.goToFile(Qv::GoToFileMode::Next);
    // The far edge must start before the cached foreground result is delivered.
    QCOMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), paths[4]);
    QCOMPARE(started.size(), 1);
    QCOMPARE(started.at(0).at(0).toString(), paths[8]);
    QCOMPARE(started.at(0).at(1).toInt(), 3);
    QTRY_COMPARE(changed.size(), 2);
    QCOMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), paths[5]);

    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    started.clear();
    core.goToFile(Qv::GoToFileMode::Previous);
    QCOMPARE(started.size(), 1);
    QCOMPARE(started.at(0).at(0).toString(), paths[1]);
    QTRY_COMPARE(changed.size(), 3);

    // Reaching the last file, then wrapping, must use the requested index.
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    core.goToFile(Qv::GoToFileMode::Last);
    QTRY_COMPARE(changed.size(), 4);
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    started.clear();
    core.goToFile(Qv::GoToFileMode::Next);
    QCOMPARE(started.size(), 1);
    QCOMPARE(started.at(0).at(0).toString(), paths[3]);
    QTRY_COMPARE(changed.size(), 5);
    QCOMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), paths[0]);

    // Removing the displayed file shifts the requested index in the refreshed listing.
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    QVERIFY(QFile::remove(paths[0]));
    core.markFolderInfoDirty();
    started.clear();
    core.goToFile(Qv::GoToFileMode::Next);
    QCOMPARE(started.size(), 1);
    QCOMPARE(started.at(0).at(0).toString(), paths[4]);
    QTRY_COMPARE(changed.size(), 6);
    QCOMPARE(core.getCurrentFileDetails().fileInfo.absoluteFilePath(), paths[1]);

    // Early reconciliation must not introduce speculative loads in disabled mode.
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    QSettings().setValue("options/preloadingmode", static_cast<int>(Qv::PreloadMode::Disabled));
    settings.loadSettings();
    started.clear();
    core.goToFile(Qv::GoToFileMode::Next);
    QCOMPARE(started.size(), 1);
    QCOMPARE(started.at(0).at(0).toString(), paths[2]);
    QTRY_COMPARE(changed.size(), 7);
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    QCOMPARE(started.size(), 1);
}

void ImageLoaderTests::testJumpRetiresQueuedPreloads()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QStringList paths;
    for (int i = 0; i < 10; ++i)
        paths.append(createTestImage(dir, QString::number(i), Qt::red));

    auto *pool = QThreadPool::globalInstance();
    const int previousLimit = pool->maxThreadCount();
    pool->setMaxThreadCount(2);
    const auto restore = qScopeGuard([pool, previousLimit] {
        pool->waitForDone();
        pool->setMaxThreadCount(previousLimit);
    });
    QVImageCore core;
    core.setSortMode(Qv::SortMode::Name);
    core.setSortDescending(false);
    auto *loader = core.findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy started(loader, &QVImageLoader::loadStarted);
    QSignalSpy changed(&core, &QVImageCore::fileChanged);
    core.loadFile(paths[4]);
    pool->waitForDone();
    QCoreApplication::sendPostedEvents(qApp, QEvent::MetaCall);
    QCOMPARE(changed.size(), 1);
    QCOMPARE(started.size(), 2); // One neighbor started, the other is still queued.

    started.clear();
    pool->setMaxThreadCount(4); // Make a slot available before the jump.
    core.goToFile(Qv::GoToFileMode::JumpForward);
    QCOMPARE(started.size(), 1);
    QCOMPARE(started.at(0).at(0).toString(), paths[9]);
    pool->waitForDone();
    QCoreApplication::sendPostedEvents(qApp, QEvent::MetaCall);
    QCOMPARE(changed.size(), 2);
    QCOMPARE(started.size(), 1);
    QTRY_COMPARE(started.size(), 3);
    QCOMPARE(started.at(1).at(0).toString(), paths[0]);
    QCOMPARE(started.at(2).at(0).toString(), paths[8]);
}

void ImageLoaderTests::testImageLoaderPriorities()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString target = createTestImage(dir, "target", Qt::red);
    const QString adjacentBefore = createTestImage(dir, "adjacent-before", Qt::green);
    const QString adjacentAfter = createTestImage(dir, "adjacent-after", Qt::blue);
    const QString extendedBefore = createTestImage(dir, "extended-before", Qt::cyan);
    const QString extendedAfter = createTestImage(dir, "extended-after", Qt::magenta);
    QVERIFY(!target.isEmpty());
    QVERIFY(!adjacentBefore.isEmpty());
    QVERIFY(!adjacentAfter.isEmpty());
    QVERIFY(!extendedBefore.isEmpty());
    QVERIFY(!extendedAfter.isEmpty());

    auto *pool = QThreadPool::globalInstance();
    const int previousLimit = pool->maxThreadCount();
    pool->setMaxThreadCount(6);
    const auto restore = qScopeGuard([pool, previousLimit] {
        pool->waitForDone();
        pool->setMaxThreadCount(previousLimit);
    });
    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    QVERIFY(startedSpy.isValid());
    QVERIFY(readySpy.isValid());

    const quint64 requestId = loader.requestImage(target);
    loader.setDesiredImages({
        {target, 0},
        {adjacentBefore, 1},
        {adjacentAfter, 1},
        {extendedBefore, 2},
        {extendedAfter, 2}
    });

    QCOMPARE(startedSpy.size(), 5);
    QCOMPARE(startedSpy.at(0).at(0).toString(), target);
    QCOMPARE(startedSpy.at(0).at(1).toInt(), 0);

    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(readySpy.at(0).at(0).toULongLong(), requestId);
    const auto result = qvariant_cast<QVImageLoader::Result>(readySpy.at(0).at(1));
    QCOMPARE(result.absoluteFilePath, target);
    QVERIFY(!result.image.isNull());

    QTRY_COMPARE_WITH_TIMEOUT(startedSpy.size(), 5, 5000);
    const QList<int> expectedPriorities {0, 1, 1, 2, 2};
    for (int i = 0; i < expectedPriorities.size(); ++i)
        QCOMPARE(startedSpy.at(i).at(1).toInt(), expectedPriorities.at(i));
}

void ImageLoaderTests::testImageLoaderWorkConserving()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString near = createTestImage(dir, "near", Qt::red);
    const QString farther = createTestImage(dir, "farther", Qt::green);
    const QString obsolete = createTestImage(dir, "obsolete", Qt::blue);
    auto *pool = QThreadPool::globalInstance();
    pool->waitForDone();
    const int previousLimit = pool->maxThreadCount();
    pool->setMaxThreadCount(3);
    const auto restore = qScopeGuard([pool, previousLimit] {
        pool->waitForDone();
        pool->setMaxThreadCount(previousLimit);
    });
    QVImageLoader loader;
    QSignalSpy started(&loader, &QVImageLoader::loadStarted);
    loader.setDesiredImages({{near, 1}, {farther, 2}, {obsolete, 3}});
    QCOMPARE(started.size(), 2);
    QCOMPARE(started.at(0).at(0).toString(), near);
    QCOMPARE(started.at(1).at(0).toString(), farther);
    loader.setDesiredImages({{near, 1}, {farther, 2}});
    pool->waitForDone();
    QCoreApplication::processEvents();
    QCOMPARE(started.size(), 2);
}

void ImageLoaderTests::testImageLoaderForegroundBypassesBudget()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString obsolete = createTestImage(dir, "obsolete", Qt::red);
    const QString queued = createTestImage(dir, "queued", Qt::green);
    const QString foreground = createTestImage(dir, "foreground", Qt::blue);
    auto *pool = QThreadPool::globalInstance();
    pool->waitForDone();
    const int previousLimit = pool->maxThreadCount();
    pool->setMaxThreadCount(2);
    const auto restore = qScopeGuard([pool, previousLimit] {
        pool->waitForDone();
        pool->setMaxThreadCount(previousLimit);
    });
    QVImageLoader loader;
    QSignalSpy started(&loader, &QVImageLoader::loadStarted);
    QSignalSpy ready(&loader, &QVImageLoader::imageReady);
    loader.setDesiredImages({{obsolete, 1}});
    QCOMPARE(started.size(), 1);
    loader.setDesiredImages({{queued, 1}});
    QCOMPARE(started.size(), 1); // Obsolete decode still occupies the budget.
    const quint64 id = loader.requestImage(foreground);
    QCOMPARE(started.size(), 2); // Foreground is not blocked by the budget.
    QCOMPARE(started.at(1).at(0).toString(), foreground);
    QCOMPARE(started.at(1).at(1).toInt(), 0);
    QTRY_COMPARE(ready.size(), 1);
    QCOMPARE(ready.at(0).at(0).toULongLong(), id);
    QTRY_COMPARE(started.size(), 3); // Completion refills the freed slot.
    QCOMPARE(started.at(2).at(0).toString(), queued);
    pool->waitForDone();
    QCoreApplication::processEvents();
}

void ImageLoaderTests::testImageLoaderCacheAndAttachment()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = createTestImage(dir, "image", Qt::yellow);
    QVERIFY(!path.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    const QList<QVImageLoader::DesiredImage> desiredImages {{path, 0}};

    loader.requestImage(path);
    loader.setDesiredImages(desiredImages);
    const quint64 attachedRequestId = loader.requestImage(path);
    QCOMPARE(startedSpy.size(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(readySpy.at(0).at(0).toULongLong(), attachedRequestId);

    loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    QCOMPARE(startedSpy.size(), 1);

    loader.setDesiredImages({});
    loader.requestImage(path);
    loader.setDesiredImages(desiredImages);
    QCOMPARE(startedSpy.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 3, 5000);
}

void ImageLoaderTests::testImageLoaderRetainedDuringDelivery()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = createTestImage(dir, "image", Qt::yellow);
    QVERIFY(!path.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    connect(&loader, &QVImageLoader::imageReady, this,
        [&loader, path](quint64, const QVImageLoader::Result &) {
            loader.setDesiredImages({{path, 0}});
        });

    loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);

    loader.requestImage(path);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    QCOMPARE(startedSpy.size(), 1);
}

void ImageLoaderTests::testImageLoaderForegroundRequestPreservesCache()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString cachedPath = createTestImage(dir, "cached", Qt::green);
    const QString foregroundPath = createTestImage(dir, "foreground", Qt::blue);
    QVERIFY(!cachedPath.isEmpty());
    QVERIFY(!foregroundPath.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);

    loader.requestImage(cachedPath);
    loader.setDesiredImages({{cachedPath, 0}});
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);

    loader.requestImage(foregroundPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    QCOMPARE(startedSpy.size(), 2);

    loader.requestImage(cachedPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 3, 5000);
    QCOMPARE(startedSpy.size(), 2);
}

void ImageLoaderTests::testImageLoaderSupersededForegroundDiscarded()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = createTestImage(dir, "first", Qt::red);
    const QString secondPath = createTestImage(dir, "second", Qt::blue);
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!secondPath.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);

    loader.requestImage(firstPath);
    const quint64 secondRequestId = loader.requestImage(secondPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(readySpy.at(0).at(0).toULongLong(), secondRequestId);

    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();
    loader.requestImage(firstPath);
    QCOMPARE(startedSpy.size(), 3);
}

void ImageLoaderTests::testImageLoaderDisabledRetention()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = createTestImage(dir, "image", Qt::black);
    QVERIFY(!path.isEmpty());

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);

    loader.requestImage(path);
    loader.setDesiredImages({});
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    QCOMPARE(startedSpy.size(), 1);

    loader.requestImage(path);
    loader.setDesiredImages({});
    QCOMPARE(startedSpy.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
}

void ImageLoaderTests::testImageLoaderCachedErrorRetry()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = dir.filePath("invalid.png");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not an image"), 12);
    file.close();

    QVImageLoader loader;
    QSignalSpy startedSpy(&loader, &QVImageLoader::loadStarted);
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    const QList<QVImageLoader::DesiredImage> desiredImages {{path, 0}};

    loader.requestImage(path);
    loader.setDesiredImages(desiredImages);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 1, 5000);
    const auto firstResult = qvariant_cast<QVImageLoader::Result>(readySpy.at(0).at(1));
    QVERIFY(firstResult.errorData.has_value());

    loader.requestImage(path);
    QCOMPARE(startedSpy.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.size(), 2, 5000);
    const auto secondResult = qvariant_cast<QVImageLoader::Result>(readySpy.at(1).at(1));
    QVERIFY(secondResult.errorData.has_value());
}

void ImageLoaderTests::testImageLoaderDestructionDuringLoad()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString target = createTestImage(dir, "target", Qt::red);
    const QString queuedPreload = createTestImage(dir, "queued-preload", Qt::blue);
    QVERIFY(!target.isEmpty());
    QVERIFY(!queuedPreload.isEmpty());

    auto *pool = QThreadPool::globalInstance();
    const int previousLimit = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    const auto restore = qScopeGuard([pool, previousLimit] {
        pool->waitForDone();
        pool->setMaxThreadCount(previousLimit);
    });
    QStringList startedPaths;
    auto *loader = new QVImageLoader;
    connect(loader, &QVImageLoader::loadStarted, this,
        [&startedPaths](const QString &path, int) { startedPaths.append(path); });

    loader->requestImage(target);
    loader->setDesiredImages({
        {target, 0},
        {queuedPreload, 1}
    });
    QCOMPARE(startedPaths, QStringList {target});

    delete loader;
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::processEvents();

    QCOMPARE(startedPaths, QStringList {target});
}

void ActionManagerTests::testMultiFrameView()
{
    QTemporaryDir dir;
    MainWindow window;
    window.show();
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QSignalSpy files(view, &QVGraphicsView::fileChanged);
    const QString path = createTestTiff(dir);
    view->loadFile(path);
    QTRY_COMPARE(files.size(), 1);
    const auto initialZoomMode = view->getCalculatedZoomMode();
    for (const auto &key : {"nextframe", "previousframe"})
    {
        const auto actions = qvApp->getActionManager().getAllClonesOfAction(key, &window);
        QVERIFY(!actions.isEmpty());
        for (auto *action : actions)
            QVERIFY(action->isEnabled());
    }
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("pause", &window))
        QVERIFY(!action->isEnabled());

    view->setStickyZoom(false);
    view->zoomAbsolute(2.0);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    view->jumpToNextFrame();
    QTRY_COMPARE(files.size(), 2);
    QVERIFY(view->getCalculatedZoomMode() == initialZoomMode);
    view->setStickyZoom(true);
    view->zoomAbsolute(3.0);
    view->jumpToPreviousFrame();
    QTRY_COMPARE(files.size(), 3);
    QCOMPARE(view->getZoomLevel(), 3.0);
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    view->jumpToNextFrame();
    QTRY_COMPARE(files.size(), 4);
    const qreal fittedZoom = view->getZoomLevel();
    view->recalculateZoom();
    QCOMPARE(view->getZoomLevel(), fittedZoom);

    QVERIFY(QFile::remove(path));
    view->jumpToNextFrame();
    QTRY_COMPARE(files.size(), 5);
    QVERIFY(view->getCurrentFileDetails().errorData.has_value());
    QVERIFY(!view->getCurrentFileDetails().isPixmapLoaded);
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("nextframe", &window))
        QVERIFY(!action->isEnabled());
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("zoomin", &window))
        QVERIFY(!action->isEnabled());

    QCOMPARE(createTestTiff(dir), path);
    view->loadFile(path);
    QTRY_COMPARE(files.size(), 6);
    QVERIFY(!view->getCurrentFileDetails().errorData.has_value());
    QVERIFY(view->getCurrentFileDetails().isPixmapLoaded);
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("zoomin", &window))
        QVERIFY(action->isEnabled());
    window.close();
}

void ActionManagerTests::testPixmapChangeAcrossDpi()
{
    class TestView : public QVGraphicsView
    {
    public:
        using QVGraphicsView::QVGraphicsView;
        int pixelRatio = 1;

        int metric(PaintDeviceMetric metric) const override
        {
            if (metric == PdmDevicePixelRatioScaled)
                return pixelRatio * devicePixelRatioFScale();
            if (metric == PdmDevicePixelRatio)
                return pixelRatio;
            return QVGraphicsView::metric(metric);
        }
    };

    auto &settings = qvApp->getSettingsManager();
    const bool previousSizing = settings.getBoolean("onetoonepixelsizing");
    QSettings().setValue("options/onetoonepixelsizing", true);
    settings.loadSettings();
    const auto restore = qScopeGuard([&settings, previousSizing] {
        QSettings().setValue("options/onetoonepixelsizing", previousSizing);
        settings.loadSettings();
    });

    QTemporaryDir dir;
    MainWindow window;
    TestView view(&window);
    view.resize(200, 160);
    window.show();
    const auto closeWindow = qScopeGuard([&window] { window.close(); });
    QSignalSpy files(&view, &QVGraphicsView::fileChanged);
    view.loadFile(createTestImage(dir, "dpi", Qt::red));
    QTRY_COMPARE(files.size(), 1);
    view.setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    const qreal originalZoom = view.getZoomLevel();

    // Deliver the display-profile refresh before the next paint sees the new DPI.
    view.pixelRatio = 2;
    auto *core = view.findChild<QVImageCore *>();
    QVERIFY(core);
    core->pixmapChanged();
    const qreal refreshedZoom = view.getZoomLevel();
    QVERIFY(refreshedZoom > originalZoom);
    QCOMPARE(view.transform().m11(), 1.0 / view.pixelRatio); // Scaled pixmap is already displayed.
    view.recalculateZoom();
    QCOMPARE(view.getZoomLevel(), refreshedZoom);
}

void ActionManagerTests::testClonedActionsUntracked()
{
    // Get initial counts of certain actions
    int fullscreenCount = qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length();
    int openCount = qvApp->getActionManager().getAllInstancesOfAction("open").length();
    qDebug() << fullscreenCount;

    // Have window clone actions
    MainWindow window;
    window.show();
    // Make sure they were cloned
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length() != fullscreenCount);
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("open").length() != openCount);
    // Untrack them
    window.close();

    // Make sure the count has not changed from the initial
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length(), fullscreenCount);
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("open").length(), openCount);
}

void SimpScriptTests::testScript()
{
    QStringList messages;
    const auto error = SimpScript::run(QStringLiteral(R"script(
var total = 0
if false
    var decimalProperty = 1.@x
    var hexProperty = 0x1.@x
end
show(when run() = 5 then "loop" else "failed")
function run()
    for i = 0 while i < 8 step 2
        var local
        if i = 0
            local = "fresh"
            continue
        end
        local = i
        global.total += local
        if i = 4
            break
        end
    end
    return global.total - 1
end
function selector()
    function format(value)
        return "nested " + value
    end
    return format
end
var callback = selector()
if (callback = selector()) and not (1 / 0) != null
    show(message: callback(when false then "wrong" else "reference"))
end
if 0x20000000000001 = 9007199254740992
# Comments do not break a continuation.
... and 0x10000000000000000 = 18446744073709551616
... and (1e999 ?? 7) = 7 and 5e-324 > 0 and 1e-999 = 0
... and -5.5 % 2 = -1.5 and (true or (1 / 0) > 1)
    show("binary64")
end
function descend(n)
    if n > 1
        descend(n - 1)
    end
end
descend(256)
return
show("unreachable")
)script").replace('\n', "\r\n"), {
        {"show", {"message"}, [&messages](const QList<SimpScript::Value> &args, QString &) -> SimpScript::Value {
            messages.append(args.front().toScalar().toString());
            return {};
        }}
    });
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(messages, (QStringList{"loop", "nested reference", "binary64"}));
}

void SimpScriptTests::testRecursiveExpressionDepth()
{
    const auto script = QStringLiteral(R"script(
function recurse(n)
    if n = 0
        return 0
    else
        return 1 + recurse(n - 1)
    end
end

var result = recurse(%1)
if result = 255
    visit()
end
)script");
    int visits = 0;
    const QList<SimpScript::HostFunction> hosts = {
        {"visit", {}, [&visits](const QList<SimpScript::Value> &, QString &) -> SimpScript::Value {
            ++visits;
            return {};
        }}
    };

    auto error = SimpScript::run(script.arg(255), hosts);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(visits, 1);

    error = SimpScript::run(script.arg(256), hosts);
    QVERIFY2(error.contains("call depth limit exceeded (256)"), qPrintable(error));
    QCOMPARE(visits, 1);
}

void SimpScriptTests::testParserNestingLimits()
{
    const auto nestedBlocks = [](int depth) {
        return QStringLiteral("if true\n").repeated(depth) + QStringLiteral("var x = 1\n")
            + QStringLiteral("end\n").repeated(depth);
    };
    const auto nestedGrouping = [](int depth) {
        return QStringLiteral("var x = ") + QString(depth, '(') + QStringLiteral("1") + QString(depth, ')');
    };

    const auto blocksAtLimit = SimpScript::run(nestedBlocks(64), {});
    QVERIFY2(blocksAtLimit.isEmpty(), qPrintable(blocksAtLimit));
    const auto blocksOverLimit = SimpScript::run(nestedBlocks(65), {});
    QVERIFY2(blocksOverLimit.contains("Block nesting limit exceeded"), qPrintable(blocksOverLimit));

    const auto groupingAtLimit = SimpScript::run(nestedGrouping(128), {});
    QVERIFY2(groupingAtLimit.isEmpty(), qPrintable(groupingAtLimit));
    const auto groupingOverLimit = SimpScript::run(nestedGrouping(129), {});
    QVERIFY2(groupingOverLimit.contains("Expression nesting limit exceeded"), qPrintable(groupingOverLimit));
}

void SimpScriptTests::testErrors_data()
{
    QTest::addColumn<QString>("source");
    QTest::addColumn<QString>("diagnostic");
    QTest::addColumn<int>("visits");

    QTest::newRow("before any side effects")
        << QStringLiteral("visit()\nif false\nvar a = missing\nend")
        << QStringLiteral("'missing' is not declared") << 0;
    QTest::newRow("static void in lazy branch")
        << QStringLiteral("var a = when true then 1 else visit()")
        << QStringLiteral("does not return a value") << 0;
    QTest::newRow("dynamic arity before argument evaluation")
        << QStringLiteral("var action = visit\naction(sideEffect())\nfunction sideEffect()\nvisit()\nreturn 1\nend")
        << QStringLiteral("expects 0 argument(s)") << 0;
    QTest::newRow("left to right before type error")
        << QStringLiteral("var x = null + get()\nfunction get()\nvisit()\nreturn 1\nend")
        << QStringLiteral("The + operator requires two non-null numbers or two non-null strings.") << 1;
    QTest::newRow("concatenation with untyped null")
        << QStringLiteral("var direction\nvar text = \"Requested navigation: \" + direction")
        << QStringLiteral("The + operator requires two non-null numbers or two non-null strings.") << 0;
    QTest::newRow("dynamic void before call")
        << QStringLiteral("var action = visit\nvar a = action()")
        << QStringLiteral("does not return a value") << 0;
    QTest::newRow("uninitialized global")
        << QStringLiteral("get()\nvar x = 1\nfunction get()\nreturn global.x\nend")
        << QStringLiteral("has not been initialized") << 0;
    QTest::newRow("forward qualified global in unreachable script code")
        << QStringLiteral("visit()\nif false\nvar y = global.x\nend\nvar x = 1")
        << QStringLiteral("Global variable 'x' is not declared yet") << 0;
    QTest::newRow("qualified global in its initializer")
        << QStringLiteral("visit()\nvar x = global.x")
        << QStringLiteral("Global variable 'x' is not declared yet") << 0;
    QTest::newRow("forward qualified global assignment at script level")
        << QStringLiteral("visit()\nglobal.x = 2\nvar x = 1")
        << QStringLiteral("Global variable 'x' is not declared yet") << 0;
    QTest::newRow("assignment to uninitialized global skips right-hand side")
        << QStringLiteral("set()\nvar x = 1\nfunction set()\nglobal.x = visitValue()\nend")
        << QStringLiteral("Global variable 'x' has not been initialized") << 0;
    QTest::newRow("typed null")
        << QStringLiteral("var a = 2\na = null\nvar b = a\nb = \"text\"")
        << QStringLiteral("Incompatible types") << 0;
    QTest::newRow("no captures")
        << QStringLiteral("function outer(value)\nfunction inner()\nreturn value\nend\nend")
        << QStringLiteral("'value' is not declared") << 0;
    QTest::newRow("mixed returns")
        << QStringLiteral("function f()\nreturn\nreturn null\nend")
        << QStringLiteral("cannot mix bare and value returns") << 0;
    QTest::newRow("comparison chain")
        << QStringLiteral("var x = 1 = 1 = true")
        << QStringLiteral("Comparisons cannot be chained") << 0;
    QTest::newRow("missing continuation")
        << QStringLiteral("visit(\n)")
        << QStringLiteral("Expected an expression") << 0;
    QTest::newRow("malformed hex")
        << QStringLiteral("var x = 0x1G")
        << QStringLiteral("Malformed numeric literal") << 0;
    QTest::newRow("malformed hex fraction")
        << QStringLiteral("var x = 0x1.8")
        << QStringLiteral("Malformed numeric literal") << 0;
    QTest::newRow("property access on a number fails at runtime")
        << QStringLiteral("visit()\nvar x = 1.@x")
        << QStringLiteral("Expected a non-null collection reference") << 1;
    QTest::newRow("call depth")
        << QStringLiteral("function f()\nf()\nend\nf()")
        << QStringLiteral("call depth limit exceeded (256)") << 0;
    QTest::newRow("unknown qualified member in unreachable code")
        << QStringLiteral("return\nwindow.missing()")
        << QStringLiteral("Unknown host binding 'window.missing'") << 0;
    QTest::newRow("unknown namespace")
        << QStringLiteral("Window.ping()")
        << QStringLiteral("'Window' is not declared") << 0;
    QTest::newRow("namespace root is reserved")
        << QStringLiteral("function f(window)\nend")
        << QStringLiteral("'window' is a registered host namespace") << 0;
    QTest::newRow("namespace root has no value")
        << QStringLiteral("var w = window")
        << QStringLiteral("Host namespace 'window' has no value") << 0;
    QTest::newRow("qualified void call cannot return a value")
        << QStringLiteral("var result = window.ping()")
        << QStringLiteral("does not return a value") << 0;
    QTest::newRow("loop budget")
        << QStringLiteral("while true\nend")
        << QStringLiteral("execution limit exceeded") << 0;
}

void SimpScriptTests::testErrors()
{
    QFETCH(QString, source);
    QFETCH(QString, diagnostic);
    QFETCH(int, visits);
    int actualVisits = 0;
    const auto error = SimpScript::run(source, {
        {"visit", {}, [&actualVisits](const QList<SimpScript::Value> &, QString &) -> SimpScript::Value {
            ++actualVisits;
            return {};
        }},
        {"visitValue", {}, [&actualVisits](const QList<SimpScript::Value> &, QString &) {
            ++actualVisits;
            return SimpScript::Value::number(2);
        }, true},
        {"window.ping", {}, [](const QList<SimpScript::Value> &, QString &) -> SimpScript::Value { return {}; }}
    });
    QVERIFY2(error.startsWith("Line ") && error.contains(diagnostic), qPrintable(error));
    QCOMPARE(actualVisits, visits);
}

void SimpScriptTests::testHostRegistration()
{
    using namespace SimpScript;
    const auto callback = [](const QList<Value> &, QString &) -> Value { return {}; };
    const auto missing = run("return", {{"host.inspect", {}, {}}});
    QVERIFY2(missing.contains("Host function 'host.inspect' has no callback"), qPrintable(missing));
    const auto invalid = run("return", {{"host.inspect", {"if"}, callback}});
    QVERIFY2(invalid.contains("Invalid parameter name 'if'"), qPrintable(invalid));
    const auto duplicate = run("return", {{"host.inspect", {"value", "value"}, callback}});
    QVERIFY2(duplicate.contains("Duplicate parameter name 'value'"), qPrintable(duplicate));
}

void SimpScriptTests::testExtensionsAndTypeTests()
{
    using namespace SimpScript;
    QStringList events;
    const QList<HostFunction> hosts{
        {"numbers.format", {"value", "digits"}, [&events](const QList<Value> &, QString &) {
            events.append("number format");
            return Value::string("number");
        }, true, {}, {Type::Number}},
        {"strings.format", {"value"}, [&events](const QList<Value> &, QString &) {
            events.append("string format");
            return Value::string("string");
        }, true, {}, {Type::String}},
        {"receiver", {}, [&events](const QList<Value> &, QString &) {
            events.append("receiver");
            return Value::string("text");
        }, true},
        {"digits", {}, [&events](const QList<Value> &, QString &) {
            events.append("digits");
            return Value::number(2);
        }, true},
        {"check", {"condition"}, [](const QList<Value> &values, QString &error) -> Value {
            const auto *condition = values.front().getIf<bool>();
            if (!condition || !*condition)
                error = "Assertion failed.";
            return {};
        }}
    };

    auto error = run(QStringLiteral(R"script(
var string = "hello"
check(string is string and not null is string and (1 / 0) is number)
check(check is function and true is boolean)
check(12.square() = 144 and 0xF.square() = 225)
check("".fallback(fallbackValue: "unused") = "")
check((1 / 0).fallback(7) = 7)
check(fallback(true, false))
check(1.format(digits: digits()) = "number")
check(receiver().format() = "string")
if false
    var x = "hello".log()
end
"hello".log()
function square(value) extends number
    return value * value
end
function fallback(value, fallbackValue) extends string, number
    return value ?? fallbackValue
end
function log(value) extends string
    check(value is string)
end
if true
    check("ab".local() = "ab")
    function local(value) extends string
        return value
    end
end
if true
    check(4.local() = 2)
    function local(value) extends number
        return value / 2
    end
end
)script"), hosts);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(events, (QStringList{"digits", "number format", "receiver", "string format"}));

    events.clear();
    error = run("receiver().format(digits: digits())", hosts);
    QVERIFY2(error.contains("expects 0 argument(s)"), qPrintable(error));
    QCOMPARE(events, (QStringList{"receiver"}));

    events.clear();
    error = run("true.format(digits())", hosts);
    QVERIFY2(error.contains("does not support this receiver type"), qPrintable(error));
    QVERIFY(events.isEmpty());
    error = run("1.format(value: digits())", hosts);
    QVERIFY2(error.contains("Expected argument label 'digits'"), qPrintable(error));
    QVERIFY(events.isEmpty());

    error = run("if false\ntrue.unknown()\nend", hosts);
    QVERIFY2(error.contains("Unknown extension 'unknown'"), qPrintable(error));
    error = run("if false\nvar x = 1 is null\nend", hosts);
    QVERIFY2(error.contains("Expected an associated type name"), qPrintable(error));
    error = run("var x = 1 is number = true", hosts);
    QVERIFY2(error.contains("Comparisons cannot be chained"), qPrintable(error));
    error = run("if false\nvar x = 1 is number + 1\nend", hosts);
    QVERIFY2(error.contains("Group the type test"), qPrintable(error));
    error = run("function format(value) extends number\nend", hosts);
    QVERIFY2(error.contains("Conflicting receiver type"), qPrintable(error));
    error = run("function noop() extends number\nend", hosts);
    QVERIFY2(error.contains("requires a receiver parameter"), qPrintable(error));
}

void SimpScriptTests::testHostCollections()
{
    using namespace SimpScript;
    QStringList events;
    Value savedFunction;
    double stored = 6;
    int nextCalls = 0;
    int cursorReleases = 0;
    const auto description = std::make_shared<const CollectionDescription>(CollectionDescription{
        {
            [&](const Collection *, const Value &, QString &) {
                events.append("get");
                return Value::number(stored);
            },
            [&](const Collection *, const Value &, const Value &value, QString &) {
                events.append("set");
                stored = *value.getIf<double>();
            },
            {}
        },
        {{QStringLiteral("@count"), {
            [](const Collection *, const Value &, QString &) { return Value::number(2); }, {}, {}
        }}},
        [&](const Collection &, QString &) -> Enumerator {
            auto release = std::shared_ptr<int>(&cursorReleases, [](int *count) { ++*count; });
            return [&, release, position = 0](QString &) mutable -> std::optional<Value> {
                ++nextCalls;
                switch (position++)
                {
                case 0: return Value::number(1);
                case 1: return Value::string(QStringLiteral("last"));
                default: return {};
                }
            };
        }
    });
    const auto collection = std::make_shared<const Collection>(Collection{description, {}});
    const auto otherDescription = std::make_shared<const CollectionDescription>(*description);
    const auto wrongCollection = std::make_shared<const Collection>(Collection{otherDescription, {}});
    const QList<HostProperty> properties{
        {"app.@items", {
            [&](const Collection *, const Value &, QString &) -> Value {
                events.append("receiver");
                return Value::collection(collection);
            }, {}, description
        }},
        {"app.items.@total", {
            [](const Collection *, const Value &, QString &) { return Value::number(2); }, {}, {}
        }},
        {"app.@wrong", {
            [&](const Collection *, const Value &, QString &) -> Value {
                return Value::collection(wrongCollection);
            }, {}, description
        }},
        {"app.@missing", {
            [](const Collection *, const Value &, QString &) -> Value {
                return Value::collection({});
            }, {}, description
        }}
    };
    const QList<HostFunction> functions{
        {"app.items.key", {}, [&](const QList<SimpScript::Value> &, QString &) -> SimpScript::Value {
            events.append("key");
            return Value::number(0);
        }, true},
        {"factor", {}, [&](const QList<SimpScript::Value> &, QString &) -> SimpScript::Value {
            events.append("rhs");
            stored = 100;
            return Value::number(3);
        }, true},
        {"relay", {"value"}, [](const QList<Value> &values, QString &) {
            return values.front();
        }, true},
        {"require", {"value"}, [](const QList<SimpScript::Value> &values, QString &error) -> SimpScript::Value {
            if (!values.front().getIf<bool>() || !*values.front().getIf<bool>())
                error = "Assertion failed.";
            return {};
        }},
        {"app.items.get", {}, [&](const QList<Value> &, QString &) -> Value {
            return Value::collection(collection);
        }, true, description},
        {"nonFinite", {}, [](const QList<Value> &, QString &) {
            return Value::number(std::numeric_limits<double>::infinity());
        }, true},
        {"isNumberNull", {"value"}, [](const QList<Value> &values, QString &) {
            return Value::boolean(values.front().isNull() && values.front().type() == Type::Number);
        }, true},
        {"saveFunction", {"value"}, [&](const QList<Value> &values, QString &) -> Value {
            savedFunction = values.front();
            return {};
        }},
        {"savedFunction", {}, [&](const QList<Value> &, QString &) {
            return savedFunction;
        }, true}
    };
    const auto runScript = [&](const QString &source) { return SimpScript::run(source, functions, properties); };

    auto error = runScript(R"script(
(app.@items)[app.items.key()] *= factor()
require(app.items.@total = (app.items.get()).@count)
var alias = relay(app.@items)
require(alias = app.@items)
require(app.@missing = null)
var same = relay(require)
same(true)
var n = 30
n /= 3
n %= 4
require(n = 2)
require(isNumberNull(relay(nonFinite())))
require(isNumberNull(1 / 0))
)script");
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(stored, 18.0);
    QCOMPARE(events.mid(0, 4), (QStringList{"receiver", "key", "get", "rhs"}));
    QCOMPARE(events.at(4), QString("set"));
    QCOMPARE(events.size(), 7);

    events.clear();
    error = runScript("app.items.key()\nif false\n(app.items.get()).@count = 2\nend");
    QVERIFY2(error.contains("requires a setter"), qPrintable(error));
    QVERIFY(events.isEmpty());
    error = runScript("var items = app.@items\nif false\nitems.@unknown = 2\nend");
    QVERIFY2(error.isEmpty(), qPrintable(error));
    error = runScript("var items = app.@items\nitems.@unknown = factor()");
    QVERIFY2(error.contains("Unknown collection property"), qPrintable(error));
    QVERIFY(!events.contains("rhs"));
    error = runScript("var item = app.@wrong[app.items.key()]");
    QVERIFY2(error.contains("different description"), qPrintable(error));
    QVERIFY(!events.contains("key"));
    error = runScript("var n = relay(app.@missing) ?? 4");
    QVERIFY2(error.contains("Incompatible types"), qPrintable(error));
    error = runScript("(app.@items[0]) = 4");
    QVERIFY2(error.contains("assignment target"), qPrintable(error));

    error = runScript(R"script(
var count = 0
foreach item in app.@items
    foreach inner in app.@items
        require(inner = 1)
        break
    end
    count += 1
    if count = 1
        require(item = 1)
        continue
    end
    require(item = "last")
end
require(count = 2)
)script");
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(nextCalls, 5);
    QCOMPARE(cursorReleases, 3);

    error = runScript("function first()\nforeach item in app.@items\nreturn item\nend\nreturn null\nend\nrequire(first() = 1)");
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(nextCalls, 6);
    QCOMPARE(cursorReleases, 4);

    error = runScript("saveFunction(require)");
    QVERIFY2(error.isEmpty(), qPrintable(error));
    events.clear();
    error = runScript("savedFunction()(factor())");
    QVERIFY2(error.contains("function reference from this execution"), qPrintable(error));
    QVERIFY(events.isEmpty());
}

void SimpScriptTests::testCustomCommand()
{
    QTemporaryDir dir;
    const auto first = createTestImage(dir, "1", Qt::red);
    QVERIFY(!first.isEmpty());

    QPointer<MainWindow> window(new MainWindow);
    const auto closeViewer = qScopeGuard([&window] {
        if (window)
            window->close();
    });
    window->show();
    window->openFile(first);
    QTRY_VERIFY(window->canRunCustomCommand());

    QPointer<MainWindow> otherWindow(new MainWindow);
    const auto closeOtherViewer = qScopeGuard([&otherWindow] {
        if (otherWindow)
            otherWindow->close();
    });
    window->setSortMode(Qv::SortMode::Size);
    QVOptionsDialog settings;
    auto *categories = settings.findChild<QListWidget *>("categoryList");
    QVERIFY(categories);
    const auto commands = categories->findItems("Commands", Qt::MatchExactly);
    QCOMPARE(commands.size(), 1);
    categories->setCurrentItem(commands.front());

    const auto buttons = settings.findChildren<QPushButton *>();
    const auto add = std::find_if(buttons.cbegin(), buttons.cend(), [](const auto *button) {
        return button->text() == "Add";
    });
    QVERIFY(add != buttons.cend());

    const auto messagePrefix = QStringLiteral("<b>%FilePath%</b>\u00a0ok");
    const auto firstLine = QStringLiteral("var text = \"%1\"").arg(messagePrefix);
    const auto lastLines = QStringLiteral(R"script(
var mode = window.@sortMode
window.@sortMode = (mode + 1) % 6
window.@sortDescending = false
window.@stickyZoom = true
app.@settings["sortdescending"] = true
app.@settings["calculatedzoommode"] = 2
app.@settings["calculatedzoommode"] = 1
app.@settings["slideshowtimer"] = 3.5
app.@settings["customtitlebartext"] = "0"
var settings = app.@settings
if settings["sortdescending"] and settings["calculatedzoommode"] = 1
... and window.@sortMode = 4 and not window.@sortDescending
... and window.@stickyZoom
... and settings["slideshowtimer"] = 3.5 and settings["customtitlebartext"] = "0"
    var details = settings["calculatedzoommode"].toString() + " " + 1.2345678901234567.toString()
    ... + " " + true.toString() + " " + utils.convert.toString(false)
    ... + " " + utils.convert.toString(null) + " " + (1 / 0).toString()
    if text.toString() = text and details = "1 1.2345678901234567 true false null null"
        window.showMessage(message: text + " " + details)
    end
end
)script").trimmed();
    QSize commandEditorSize;
    QTimer::singleShot(0, &settings, [&] {
        auto *editor = settings.findChild<QDialog *>();
        QVERIFY(editor);
        auto closeEditor = qScopeGuard([editor] { editor->reject(); });
        editor->resize(editor->width() + 50, editor->height() + 50);
        commandEditorSize = editor->size();
        const auto fields = editor->findChildren<QLineEdit *>();
        QCOMPARE(fields.size(), 3);
        auto *arguments = editor->findChild<QPlainTextEdit *>();
        QVERIFY(arguments);
        fields[0]->setText("Script");
        QCOMPARE(arguments->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        fields[1]->setText(CustomCommand::scriptTextProgram);
        QCOMPARE(arguments->lineWrapMode(), QPlainTextEdit::NoWrap);
        QVERIFY(arguments->toPlainText().isEmpty());

        arguments->insertPlainText(firstLine);
        QTest::keyClick(arguments, Qt::Key_Return);
        arguments->insertPlainText(lastLines);
        auto *editorButtons = editor->findChild<QDialogButtonBox *>();
        QVERIFY(editorButtons);
        auto *ok = editorButtons->button(QDialogButtonBox::Ok);
        QVERIFY(ok->isEnabled());
        closeEditor.dismiss();
        ok->click();
    });
    (*add)->click();

    auto *settingsButtons = settings.findChild<QDialogButtonBox *>("buttonBox");
    QVERIFY(settingsButtons);
    auto *apply = settingsButtons->button(QDialogButtonBox::Apply);
    QVERIFY(apply->isEnabled());
    apply->click();
    const auto saved = qvApp->getSettingsManager().getSetting(CustomCommand::settingKey).toList();
    QCOMPARE(saved.size(), 1);
    const auto command = CustomCommand::fromVariant(saved.front());
    QCOMPARE(command.arguments, firstLine + '\n' + lastLines);

    const auto actions = window->findChildren<QAction *>();
    const auto scriptAction = std::find_if(actions.cbegin(), actions.cend(), [](const auto *action) {
        return action->data().toStringList() == QStringList{"customcommand", "0"};
    });
    QVERIFY(scriptAction != actions.cend());
    QVERIFY((*scriptAction)->isEnabled());

    const QSettings persisted;
    QSignalSpy settingsUpdated(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated);
    auto *overlay = window->findChild<QWidget *>("statusMessageOverlay");
    QVERIFY(overlay);
    QVERIFY(overlay->isHidden());

    (*scriptAction)->trigger();
    QVERIFY(overlay->isVisible());
    auto *view = window->findChild<QVGraphicsView *>();
    QVERIFY(view);
    auto *viewport = view->viewport();
    const auto overlayGeometry = overlay->geometry();
    QCOMPARE(overlayGeometry, viewport->geometry());
    viewport->scroll(12, 18);
    QCOMPARE(overlay->geometry(), overlayGeometry);
    QVERIFY(!window->findChild<QMessageBox *>());
    QCOMPARE(settingsUpdated.size(), 1);
    QVERIFY(persisted.value("options/sortdescending").toBool());
    QCOMPARE(window->getSortMode(), Qv::SortMode::Type);
    QVERIFY(!window->getSortDescending());
    QVERIFY(window->getStickyZoom());
    QCOMPARE(otherWindow->getSortMode(), Qv::SortMode::Name);
    QVERIFY(otherWindow->getSortDescending());
    QVERIFY(!otherWindow->getStickyZoom());
    QCOMPARE(persisted.value("options/calculatedzoommode").toInt(), 1);
    QCOMPARE(persisted.value("options/slideshowtimer").toDouble(), 3.5);
    QCOMPARE(persisted.value("options/customtitlebartext").toString(), QString("0"));

    QTRY_VERIFY(overlay->isHidden());
    window->runCustomCommand({
        "Script", CustomCommand::scriptTextProgram,
        "app.@settings[\"customtitlebartext\"] = \"discard this\"\n"
        "window.showMessage(\"About to set the sort mode\")\n"
        "window.@stickyZoom = false\nwindow.@sortMode = 99",
        {}, false
    });
    QVERIFY(overlay->isVisible());
    auto *errorBox = window->findChild<QMessageBox *>();
    QVERIFY(errorBox);
    QVERIFY(errorBox->text().contains("has no enum value 99"));
    errorBox->accept();
    QCOMPARE(persisted.value("options/customtitlebartext").toString(), QString("0"));
    QCOMPARE(settingsUpdated.size(), 1);
    QVERIFY(window->getStickyZoom());
    QCOMPARE(persisted.value("options/calculatedzoommode").toInt(), 1);

    const QString scriptName = "test script.SIMP";
    QFile script(dir.filePath(scriptName));
    const auto writeScript = [&script](const QByteArray &source) {
        if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        const bool written = script.write(source) == source.size();
        script.close();
        return written;
    };
    QVERIFY(writeScript(QByteArray("\xEF\xBB\xBF") + "app.@settings[\"customtitlebartext\"] = \"from file\""));
    const bool nativeDialogsDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restoreNativeDialogs = qScopeGuard([nativeDialogsDisabled] {
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDialogsDisabled);
    });
    bool selectedScriptFile = false;
    QTimer::singleShot(0, &settings, [&] {
        auto *editor = settings.findChild<QDialog *>();
        QVERIFY(editor);
        const auto closeEditor = qScopeGuard([editor] { editor->reject(); });
        QCOMPARE(editor->size(), commandEditorSize);
        const auto fields = editor->findChildren<QLineEdit *>();
        QCOMPARE(fields.size(), 3);
        auto *arguments = editor->findChild<QPlainTextEdit *>();
        QVERIFY(arguments);
        const auto buttons = editor->findChildren<QPushButton *>();
        const auto browse = std::find_if(buttons.cbegin(), buttons.cend(), [](const auto *button) {
            return button->text() == "Browse...";
        });
        QVERIFY(browse != buttons.cend());

        QTimer::singleShot(0, editor, [&] {
            auto *picker = editor->findChild<QFileDialog *>();
            QVERIFY(picker);
            picker->setDirectory(dir.path());
            picker->selectFile(scriptName);
            static_cast<QDialog *>(picker)->accept();
        });
        (*browse)->click();
        QCOMPARE(fields[1]->text(), QString(CustomCommand::scriptFileProgram));
        QCOMPARE(arguments->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QCOMPARE(arguments->toPlainText(), QDir::toNativeSeparators(script.fileName()));
        selectedScriptFile = true;
    });
    (*add)->click();
    QVERIFY(selectedScriptFile);

    const CustomCommand fileCommand{"Script", CustomCommand::scriptFileProgram, scriptName, {}, false};
    window->runCustomCommand(fileCommand);
    QCOMPARE(persisted.value("options/customtitlebartext").toString(), QString("from file"));

    QVERIFY(writeScript(QStringLiteral("app.@settings[\"customtitlebartext\"] = \"caf\u00e9\"").toUtf8()));
    window->runCustomCommand(fileCommand);
    QCOMPARE(persisted.value("options/customtitlebartext").toString(), QStringLiteral("caf\u00e9"));

    QVERIFY(writeScript(QByteArray("\xc3", 1)));
    window->runCustomCommand(fileCommand);
    QPointer<QMessageBox> encodingError = window->findChild<QMessageBox *>();
    QVERIFY(encodingError);
    QVERIFY(encodingError->text().contains("not valid UTF-8"));
    encodingError->accept();
    QTRY_VERIFY(encodingError.isNull());

    window->runCustomCommand({
        "Script", CustomCommand::scriptTextProgram, "var mode = app.getSetting(\"sortmode\")", {}, false
    });
    auto *migrationError = window->findChild<QMessageBox *>();
    QVERIFY(migrationError);
    const auto closeMigrationError = qScopeGuard([migrationError] { migrationError->accept(); });
    QVERIFY(migrationError->text().contains("was removed"));
    QVERIFY(migrationError->text().contains("app.@settings"));
    QVERIFY(migrationError->text().contains("href=\"https://github.com/jdpurcell/qView/blob/master/docs/CustomCommands.md\""));
}

void SimpScriptTests::testHostCallbacksAndFromScalar()
{
    // 1. Value::fromScalar handles qint64, qsizetype, unsigned ints, and float
    const auto i64 = SimpScript::Value::fromScalar(QVariant::fromValue(qint64(5000000000LL)));
    QCOMPARE(i64.type(), SimpScript::Type::Number);
    QCOMPARE(*i64.getIf<double>(), 5000000000.0);

    const auto sz = SimpScript::Value::fromScalar(QVariant::fromValue(qsizetype(123456)));
    QCOMPARE(sz.type(), SimpScript::Type::Number);
    QCOMPARE(*sz.getIf<double>(), 123456.0);

    const auto u64 = SimpScript::Value::fromScalar(QVariant::fromValue(quint64(9007199254740992ULL)));
    QCOMPARE(u64.type(), SimpScript::Type::Number);
    QCOMPARE(*u64.getIf<double>(), 9007199254740992.0);

    const auto flt = SimpScript::Value::fromScalar(QVariant::fromValue(float(2.5f)));
    QCOMPARE(flt.type(), SimpScript::Type::Number);
    QCOMPARE(*flt.getIf<double>(), 2.5);

    // 2. Multi-level nested host <-> script invocation and host-to-host invocation
    QList<double> output;
    const QList<SimpScript::HostFunction> nestedHosts = {
        {"emit", {"value"}, [&output](const QList<SimpScript::Value> &args, QString &) {
            output.append(*args.front().getIf<double>());
            return SimpScript::Value{};
        }, false},
        {"doubleHost", {"x"}, [](const QList<SimpScript::Value> &args, QString &) {
            return SimpScript::Value::number(*args.front().getIf<double>() * 2.0);
        }, true},
        {"callThrough", {"fn", "x"}, {}, true, {}, {},
            [](const QList<SimpScript::Value> &args, const SimpScript::HostCallContext &ctx, QString &error) {
                const auto result = ctx.invoke(args[0], {args[1]}, error);
                if (!error.isEmpty())
                    return SimpScript::Value{};
                return SimpScript::Value::number(*result.getIf<double>() + 1.0);
            }},
    };
    const auto nestedError = SimpScript::run(
        "function level2(n)\n"
        "    return n * 10 + 2\n"
        "end\n"
        "function level1(n)\n"
        "    return n + 100 + callThrough(level2, n)\n"
        "end\n"
        "var outer = 5\n"
        "emit(outer + callThrough(level1, 3))\n"
        "emit(callThrough(doubleHost, 20))\n",
        nestedHosts);
    QVERIFY2(nestedError.isEmpty(), qPrintable(nestedError));
    QCOMPARE(output, (QList<double>{142.0, 41.0}));

    // 3. Host catches a failed reentrant script invocation and invokes a fallback while outer foreach survives
    output.clear();
    auto makeListDesc = []() {
        auto desc = std::make_shared<SimpScript::CollectionDescription>();
        desc->enumerate = [](const SimpScript::Collection &col, QString &) -> SimpScript::Enumerator {
            auto items = std::static_pointer_cast<QList<double>>(col.state);
            auto index = std::make_shared<qsizetype>(0);
            return [items, index](QString &) -> std::optional<SimpScript::Value> {
                if (*index >= items->size())
                    return std::nullopt;
                return SimpScript::Value::number(items->at((*index)++));
            };
        };
        return desc;
    };
    const auto listDesc = makeListDesc();
    auto outerCol = std::make_shared<const SimpScript::Collection>(SimpScript::Collection{
        listDesc, std::make_shared<QList<double>>(QList<double>{10.0, 20.0})
    });
    auto innerCol = std::make_shared<const SimpScript::Collection>(SimpScript::Collection{
        listDesc, std::make_shared<QList<double>>(QList<double>{1.0, 2.0})
    });
    bool caughtInner = false;
    const QList<SimpScript::HostProperty> recoverProps = {
        {"app.@outer", {[outerCol](const SimpScript::Collection *, const SimpScript::Value &, QString &) {
            return SimpScript::Value::collection(outerCol);
        }, {}, listDesc}},
        {"app.@inner", {[innerCol](const SimpScript::Collection *, const SimpScript::Value &, QString &) {
            return SimpScript::Value::collection(innerCol);
        }, {}, listDesc}},
    };
    const QList<SimpScript::HostFunction> recoverHosts = {
        {"emit", {"value"}, [&output](const QList<SimpScript::Value> &args, QString &) {
            output.append(*args.front().getIf<double>());
            return SimpScript::Value{};
        }, false},
        {"tryThenFallback", {"failing", "fallback", "x"}, {}, true, {}, {},
            [&caughtInner](const QList<SimpScript::Value> &args, const SimpScript::HostCallContext &ctx, QString &error) {
                QString innerError;
                ctx.invoke(args[0], {}, innerError);
                if (!innerError.isEmpty())
                    caughtInner = true;
                return ctx.invoke(args[1], {args[2]}, error);
            }},
    };
    const auto recoverError = SimpScript::run(
        "function boom()\n"
        "    foreach y in app.@inner\n"
        "        var bad = -null\n"
        "    end\n"
        "    return 0\n"
        "end\n"
        "function recover(v)\n"
        "    return v * 2\n"
        "end\n"
        "var sum = 0\n"
        "foreach x in app.@outer\n"
        "    sum += x + tryThenFallback(boom, recover, x)\n"
        "end\n"
        "emit(sum)\n",
        recoverHosts, recoverProps);
    QVERIFY2(recoverError.isEmpty(), qPrintable(recoverError));
    QVERIFY(caughtInner);
    QCOMPARE(output, (QList<double>{90.0}));

    // 4. Host re-entry depth limit stops both host->script->host and host->host recursion
    const QList<SimpScript::HostFunction> reentryHosts = {
        {"reenter", {"fn"}, {}, true, {}, {},
            [](const QList<SimpScript::Value> &args, const SimpScript::HostCallContext &ctx, QString &error) {
                return ctx.invoke(args[0], {args[0]}, error);
            }},
    };
    const auto bounceError = SimpScript::run(
        "function bounce(f)\n"
        "    return reenter(f)\n"
        "end\n"
        "bounce(bounce)\n",
        reentryHosts);
    QVERIFY(bounceError.contains("Host callback re-entry depth limit exceeded"));

    const auto hostToHostError = SimpScript::run("reenter(reenter)\n", reentryHosts);
    QVERIFY(hostToHostError.contains("Host callback re-entry depth limit exceeded"));

    // 5. Retained HostCallContext fails gracefully after run() finishes, and foreign/bad targets fail
    SimpScript::HostCallContext escapedContext;
    SimpScript::Value escapedRef;
    const QList<SimpScript::HostFunction> captureHosts = {
        {"capture", {"fn"}, {}, false, {}, {},
            [&escapedContext, &escapedRef](const QList<SimpScript::Value> &args, const SimpScript::HostCallContext &ctx, QString &) {
                escapedContext = ctx;
                escapedRef = args[0];
                return SimpScript::Value{};
            }},
    };
    QVERIFY(SimpScript::run("function noop()\nend\ncapture(noop)\n", captureHosts).isEmpty());
    QString expiredError;
    escapedContext.invoke(escapedRef, {}, expiredError);
    QVERIFY(expiredError.contains("ended"));

    const QList<SimpScript::HostFunction> foreignHosts = {
        {"invoke", {"fn"}, {}, false, {}, {},
            [](const QList<SimpScript::Value> &args, const SimpScript::HostCallContext &ctx, QString &error) {
                ctx.invoke(args[0], {}, error);
                return SimpScript::Value{};
            }},
        {"foreign", {}, [&escapedRef](const QList<SimpScript::Value> &, QString &) {
            return escapedRef;
        }, true},
    };
    QVERIFY(SimpScript::run("invoke(foreign())\n", foreignHosts).contains("function reference from this execution"));
    QVERIFY(SimpScript::run("invoke(123)\n", foreignHosts).contains("function reference from this execution"));

    // 6. Calling HostCallContext::invoke() from another thread is rejected cleanly
    QString wrongThreadError;
    const QList<SimpScript::HostFunction> threadHosts = {
        {"invokeFromWorker", {"fn"}, {}, false, {}, {},
            [&wrongThreadError](const QList<SimpScript::Value> &args, const SimpScript::HostCallContext &ctx, QString &) {
                QThread *worker = QThread::create([ctx, fn = args[0], &wrongThreadError]() {
                    ctx.invoke(fn, {}, wrongThreadError);
                });
                worker->start();
                worker->wait();
                delete worker;
                return SimpScript::Value{};
            }},
    };
    QVERIFY(SimpScript::run("function noop()\nend\ninvokeFromWorker(noop)\n", threadHosts).isEmpty());
    QVERIFY(wrongThreadError.contains("thread executing SimpScript::run()"));

    // 7. Forwarded callback errors preserve both the outer host call site and inner script failure location
    const QList<SimpScript::HostFunction> forwardHosts = {
        {"forward", {"fn"}, {}, false, {}, {},
            [](const QList<SimpScript::Value> &args, const SimpScript::HostCallContext &ctx, QString &error) {
                ctx.invoke(args[0], {}, error);
                return SimpScript::Value{};
            }},
    };
    const auto forwardedError = SimpScript::run(
        "function boom()\n"
        "    var bad = -null\n"
        "end\n"
        "forward(boom)\n",
        forwardHosts);
    QVERIFY2(forwardedError.startsWith("Line 4, column 8:"), qPrintable(forwardedError));
    QVERIFY2(forwardedError.contains("Line 2, column 15:"), qPrintable(forwardedError));
    QVERIFY(forwardedError.contains("Expected a non-null number."));
}

class ShortcutTests : public QObject
{
    Q_OBJECT

private:
    ShortcutManager::SShortcut shortcut(const QString &name) const
    {
        for (const auto &entry : qvApp->getShortcutManager().getShortcutsList())
        {
            if (entry.name == name)
                return entry;
        }
        qFatal("Unknown shortcut: %s", qPrintable(name));
    }

private slots:
    void init()
    {
        QSettings settings;
        settings.remove("shortcuts");
        settings.remove("options/customcommands");
        qvApp->getShortcutManager().updateShortcuts();
    }

    void savedBindingsTakePriority()
    {
        const QStringList defaults = shortcut("zoomin").defaultShortcuts;
        QVERIFY(defaults.size() >= 2);
        const QString reserved = defaults.first();
        // Quit occurs after Zoom In in the action list.
        QSettings().setValue("shortcuts/quit", QStringList{reserved});
        qvApp->getShortcutManager().updateShortcuts();

        QStringList remaining = defaults;
        remaining.removeAll(reserved);
        QCOMPARE(shortcut("zoomin").shortcuts, remaining);
        QCOMPARE(shortcut("quit").shortcuts, QStringList{reserved});
        QCOMPARE(qvApp->getActionManager().getAction("zoomin")->shortcuts(),
                 ShortcutManager::stringListToKeySequenceList(remaining));
        QVERIFY(!QSettings().contains("shortcuts/zoomin"));

        // Filtering does not rewrite settings or permanently discard defaults.
        QSettings().remove("shortcuts/quit");
        qvApp->getShortcutManager().updateShortcuts();
        QCOMPARE(shortcut("zoomin").shortcuts, defaults);
    }

    void explicitBindingsArePreserved()
    {
        const QString binding = shortcut("zoomin").defaultShortcuts.first();
        QSettings settings;
        settings.setValue("shortcuts/zoomin", QStringList{});
        settings.setValue("shortcuts/open", QStringList{binding});
        settings.setValue("shortcuts/quit", QStringList{binding});
        qvApp->getShortcutManager().updateShortcuts();

        QVERIFY(shortcut("zoomin").shortcuts.isEmpty());
        QCOMPARE(shortcut("open").shortcuts, QStringList{binding});
        QCOMPARE(shortcut("quit").shortcuts, QStringList{binding});
    }

    void customCommandsTakePriority()
    {
        const QString binding = shortcut("zoomout").defaultShortcuts.first();
        const CustomCommand command{"Test", "echo", "", {binding}, false};
        QSettings().setValue("options/customcommands", QVariantList{command.toVariant()});
        qvApp->getShortcutManager().updateShortcuts();

        QStringList remaining = shortcut("zoomout").defaultShortcuts;
        remaining.removeAll(binding);
        QCOMPARE(shortcut("zoomout").shortcuts, remaining);
        QVERIFY(!QSettings().contains("shortcuts/zoomout"));
    }
};

int main(int argc, char *argv[])
{
    QTemporaryDir settingsDir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settingsDir.path());
    QCoreApplication::setOrganizationName("qViewTests");
    QCoreApplication::setApplicationName("qViewTests");
    QSettings().setValue("options/colorspaceconversion", static_cast<int>(Qv::ColorSpaceConversion::SRgb));
    QSettings().setValue("options/updatenotifications", false);
    QVApplication app(argc, argv);
    qRegisterMetaType<QVImageLoader::Result>();

    ImageLoaderTests imageLoaderTests;
    ActionManagerTests actionManagerTests;
    SimpScriptTests simpScriptTests;
    ShortcutTests shortcutTests;
    int result = QTest::qExec(&imageLoaderTests, argc, argv);
    result |= QTest::qExec(&actionManagerTests, argc, argv);
    result |= QTest::qExec(&simpScriptTests, argc, argv);
    result |= QTest::qExec(&shortcutTests, argc, argv);
    return result;
}

#include "tst_qviewtests.moc"
