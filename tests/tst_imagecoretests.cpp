#include "qvapplication.h"
#include "qvimagecore.h"

#include <QtTest>
#include <QColorSpace>
#include <QImageReader>
#include <QPixmap>
#include <QRandomGenerator>
#include <QSettings>
#include <QTemporaryDir>
#include <QWidget>

#include <memory>

namespace {

// The cache's size (KiB) the preload tests set: a preload may take half of it, 2048 KiB
constexpr int smallCacheSize = 4096;

} // namespace

// How a decoded image is prepared for the cache and the screen: opaque photos stay in RGB32, the
// format of the window's pixmap, so the pixmap shares the cached pixels instead of copying them.
// And which images are preloaded: those whose decoded pixels take at most half the cache.
class ImageCoreTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void opaqueJpegStaysRgb32_data();
    void opaqueJpegStaysRgb32();
    void pngWithAlphaKeepsAlpha_data();
    void pngWithAlphaKeepsAlpha();
    void pixmapSharesOpaquePixels();
    void preloadReadsOnlyTheHeaderOfLargeImages();
    void preloadLimitIsWhatTheCacheCharges();
    void preloadsByDecodedSize();
    void preloadSkipsLargeImagesAtTheDefaultSize();
    void loadShowsAnImageTooLargeToPreload();
    void loadWaitingOnPreloadShowsAnImageTooLargeToPreload();

private:
    QImage read(const QString &fileName) const;
    // Files whose pixels are in the shared cache, by name
    static QStringList cachedFileNames();
    // Not loading, and no preload under way
    static bool isSettled(const QVImageCore &core);

    QTemporaryDir dir;
};

void ImageCoreTests::initTestCase()
{
    QVERIFY(dir.isValid());

    // Images to preload, in a folder of their own, shown with the cache at smallCacheSize. The
    // first is shown; the others are next to it either way.
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("preload")));
    QImage shown(64, 64, QImage::Format_RGB32);
    shown.fill(QColor(30, 60, 90));
    QVERIFY(shown.save(dir.filePath("preload/1-shown.png")));
    // A small file of a large image: one colour, 1000 × 1000, decodes to 3906 KiB
    QImage oneColour(1000, 1000, QImage::Format_RGB32);
    oneColour.fill(QColor(200, 120, 40));
    QVERIFY(oneColour.save(dir.filePath("preload/2-one-colour.png")));
    // A large file of a small image: 700 × 700 of 16-bit noise, which decodes to 1914 KiB
    QImage noise(700, 700, QImage::Format_RGBX64);
    QRandomGenerator random(15);
    for (int y = 0; y < noise.height(); ++y) {
        auto *line = reinterpret_cast<QRgba64 *>(noise.scanLine(y));
        for (int x = 0; x < noise.width(); ++x) {
            const quint64 bits = random.generate64();
            line[x] = QRgba64::fromRgba64(quint16(bits), quint16(bits >> 16), quint16(bits >> 32),
                                          0xffff);
        }
    }
    QVERIFY(noise.save(dir.filePath("preload/3-noise.png")));
    // Judged by their files instead, the one-colour image would be preloaded and the noise not
    const qint64 limit = smallCacheSize / 2;
    QVERIFY(QFileInfo(dir.filePath("preload/2-one-colour.png")).size() / 1024 <= limit);
    QVERIFY(1000 * 1000 * 4 / 1024 > limit);
    QVERIFY(QFileInfo(dir.filePath("preload/3-noise.png")).size() / 1024 > limit);
    QVERIFY(700 * 700 * 4 / 1024 <= limit);

    // A folder with an image too large for the default cache: one colour, 1 bit a pixel, 8000 ×
    // 8000 in a few KB, which decode to 250000 KiB
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("default")));
    QVERIFY(shown.save(dir.filePath("default/1-shown.png")));
    QImage huge(8000, 8000, QImage::Format_Mono);
    huge.setColorTable({ qRgb(0, 0, 0), qRgb(240, 240, 240) });
    huge.fill(1);
    QVERIFY(huge.save(dir.filePath("default/2-huge.png")));
    QVERIFY(QFileInfo(dir.filePath("default/2-huge.png")).size() < 100 * 1024);

    // The same header with only the start of the pixels: decoding it fails
    QFile hugeFile(dir.filePath("default/2-huge.png"));
    QVERIFY(hugeFile.open(QIODevice::ReadOnly));
    const QByteArray hugeData = hugeFile.readAll();
    const auto pixelsAt = hugeData.indexOf("IDAT");
    QVERIFY(pixelsAt > 0);
    QFile headerOnly(dir.filePath("header-only.png"));
    QVERIFY(headerOnly.open(QIODevice::WriteOnly));
    QVERIFY(headerOnly.write(hugeData.left(pixelsAt + 4 + 16)) > 0);
    headerOnly.close();

    // At the limit of a 4096 KiB preload and one row over it
    QImage edge(1024, 1024, QImage::Format_RGB32);
    edge.fill(Qt::darkCyan);
    QVERIFY(edge.save(dir.filePath("edge-at.png")));
    QImage overEdge(1024, 1025, QImage::Format_RGB32);
    overEdge.fill(Qt::darkCyan);
    QVERIFY(overEdge.save(dir.filePath("edge-over.png")));

    QImage color(64, 64, QImage::Format_RGB32);
    QImage alpha(64, 64, QImage::Format_ARGB32);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            color.setPixel(x, y, qRgb(x * 4, y * 4, 128));
            alpha.setPixel(x, y, qRgba(x * 4, y * 4, 128, x < 32 ? 255 : 96));
        }
    }
    QVERIFY(color.save(dir.filePath("color.jpg"), "JPG", 90));
    QVERIFY(color.convertToFormat(QImage::Format_Grayscale8).save(dir.filePath("gray.jpg"), "JPG"));
    QVERIFY(alpha.save(dir.filePath("alpha.png"), "PNG"));

    // A palette image whose transparency comes from the palette (a tRNS chunk), not from an alpha
    // channel: the right half is the transparent entry
    QImage palette(64, 64, QImage::Format_Indexed8);
    palette.setColorTable({ qRgb(200, 40, 40), qRgba(0, 0, 0, 0) });
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x)
            palette.setPixel(x, y, x < 32 ? 0 : 1);
    }
    QVERIFY(palette.save(dir.filePath("palette.png"), "PNG"));
    QFile paletteFile(dir.filePath("palette.png"));
    QVERIFY(paletteFile.open(QIODevice::ReadOnly));
    const QByteArray paletteData = paletteFile.readAll();
    QVERIFY(paletteData.contains("PLTE") && paletteData.contains("tRNS"));
    QCOMPARE(read("palette.png").format(), QImage::Format_Indexed8);
}

QImage ImageCoreTests::read(const QString &fileName) const
{
    QImageReader reader(dir.filePath(fileName));
    return reader.read();
}

QStringList ImageCoreTests::cachedFileNames()
{
    QStringList names;
    const auto keys = QVImageCore::imageCache.keys();
    for (const QString &key : keys)
        names.append(QFileInfo(key.section(QLatin1Char('\n'), 0, 0)).fileName());
    names.sort();
    return names;
}

bool ImageCoreTests::isSettled(const QVImageCore &core)
{
    return !core.isLoading() && core.preloadFilesInProgress.isEmpty();
}

void ImageCoreTests::opaqueJpegStaysRgb32_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QColorSpace>("targetColorSpace");
    QTest::newRow("color") << "color.jpg" << QColorSpace();
    QTest::newRow("color to Display P3") << "color.jpg" << QColorSpace(QColorSpace::DisplayP3);
    QTest::newRow("grayscale") << "gray.jpg" << QColorSpace();
    QTest::newRow("grayscale to Display P3") << "gray.jpg" << QColorSpace(QColorSpace::DisplayP3);
}

void ImageCoreTests::opaqueJpegStaysRgb32()
{
    QFETCH(QString, fileName);
    QFETCH(QColorSpace, targetColorSpace);

    QImage image = read(fileName);
    const QColorSpace sourceColorSpace = QVImageCore::prepareReadImage(image, targetColorSpace);
    QVERIFY(!image.isNull());
    QCOMPARE(image.format(), QImage::Format_RGB32);

    // The untagged file counts as sRGB and ends up in the target, if there is one
    const QColorSpace sRgb(QColorSpace::SRgb);
    QCOMPARE(sourceColorSpace, sRgb);
    QCOMPARE(image.colorSpace(), targetColorSpace.isValid() ? targetColorSpace : sRgb);

    // The pixels are Qt's own conversion of the decoded file tagged sRGB
    QImage expected = read(fileName).convertToFormat(QImage::Format_RGB32);
    expected.setColorSpace(sRgb);
    if (targetColorSpace.isValid())
        expected.convertToColorSpace(targetColorSpace);
    const QPoint points[] = { { 0, 0 }, { 60, 4 }, { 4, 60 }, { 32, 32 }, { 63, 63 } };
    for (const QPoint &point : points) {
        const QRgb actual = image.pixel(point);
        const QRgb wanted = expected.pixel(point);
        const int difference = qMax(
                qAbs(qRed(actual) - qRed(wanted)),
                qMax(qAbs(qGreen(actual) - qGreen(wanted)), qAbs(qBlue(actual) - qBlue(wanted))));
        QVERIFY2(difference <= 1,
                 qPrintable(QStringLiteral("At (%1, %2): %3, expected %4")
                                    .arg(point.x())
                                    .arg(point.y())
                                    .arg(actual, 8, 16, QLatin1Char('0'))
                                    .arg(wanted, 8, 16, QLatin1Char('0'))));
    }
}

void ImageCoreTests::pngWithAlphaKeepsAlpha_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QPoint>("point");
    QTest::addColumn<int>("alpha");
    QTest::newRow("alpha channel, opaque") << "alpha.png" << QPoint(0, 0) << 255;
    QTest::newRow("alpha channel, translucent") << "alpha.png" << QPoint(48, 0) << 96;
    QTest::newRow("palette, opaque") << "palette.png" << QPoint(0, 0) << 255;
    QTest::newRow("palette, transparent") << "palette.png" << QPoint(48, 0) << 0;
}

void ImageCoreTests::pngWithAlphaKeepsAlpha()
{
    QFETCH(QString, fileName);
    QFETCH(QPoint, point);
    QFETCH(int, alpha);

    QImage image = read(fileName);
    QVImageCore::prepareReadImage(image, QColorSpace());
    QVERIFY(!image.isNull());
    QCOMPARE(image.format(), QImage::Format_ARGB32_Premultiplied);
    QCOMPARE(qAlpha(image.pixel(point)), alpha);
}

void ImageCoreTests::pixmapSharesOpaquePixels()
{
    // Sharing needs pixmaps that keep their pixels in a QImage, as raster pixmaps do (macOS, the
    // offscreen and X11 screens); check that Qt shares an RGB32 image here at all first
    QImage control(8, 8, QImage::Format_RGB32);
    control.fill(Qt::white);
    if (QPixmap::fromImage(control).toImage().constBits() != control.constBits())
        QSKIP("This platform's pixmaps don't share RGB32 images");

    // The window's pixmap is made from the image that goes into the cache
    QImage cachedImage = read("color.jpg");
    QVImageCore::prepareReadImage(cachedImage, QColorSpace());
    const QPixmap pixmap = QVImageCore::pixmapForImage(cachedImage, 0);
    QVERIFY2(pixmap.toImage().constBits() == cachedImage.constBits(),
             "The pixmap holds its own copy of the decoded pixels");

    // Turned, it is a new image of its own
    const QPixmap turned = QVImageCore::pixmapForImage(cachedImage.copy(0, 0, 64, 32), 90);
    QCOMPARE(turned.size(), QSize(32, 64));
}

void ImageCoreTests::preloadReadsOnlyTheHeaderOfLargeImages()
{
    // The limit with the default cache, adjacent preloading's
    QWidget host;
    QVImageCore core(&host);
    const qint64 limit = QVImageCore::imageCache.maxCost() / 2;
    QVERIFY(8000LL * 8000 * 4 / 1024 > limit);

    // Returned without decoding: the pixels in this file would fail to decode
    const QString path = dir.filePath("header-only.png");
    const QVImageCore::FileVersion version = QVImageCore::getFileVersion(path);
    const QVImageCore::ReadData preload =
            QVImageCore::readFileOfVersion(path, QColorSpace(), 0, 0, &version, limit);
    QVERIFY(preload.skippedForSize);
    QVERIFY(preload.image.isNull());
    QVERIFY2(!preload.errorData.hasError, qPrintable(preload.errorData.errorString));
    QCOMPARE(preload.imageSize, QSize(8000, 8000));
    // No pixels, so no version that a load could take as the file's
    QVERIFY(preload.fileVersion.size < 0);

    const QVImageCore::ReadData load = QVImageCore::readFile(path, QColorSpace(), 0, 0);
    QVERIFY(!load.skippedForSize);
    QVERIFY(load.errorData.hasError);
}

void ImageCoreTests::preloadLimitIsWhatTheCacheCharges()
{
    QWidget host;
    QVImageCore core(&host);
    QVImageCore::imageCache.clear();

    // 1024 × 1024 at 4 bytes a pixel costs 4096 KiB, exactly the limit: decoded, and charged that
    const QString atPath = dir.filePath("edge-at.png");
    const QVImageCore::FileVersion atVersion = QVImageCore::getFileVersion(atPath);
    QVImageCore::ReadData at =
            QVImageCore::readFileOfVersion(atPath, QColorSpace(), 0, 0, &atVersion, 4096);
    QVERIFY(!at.skippedForSize);
    QCOMPARE(at.image.size(), QSize(1024, 1024));
    core.addToCache(std::move(at));
    QCOMPARE(cachedFileNames(), QStringList({ "edge-at.png" }));
    QCOMPARE(qint64(QVImageCore::imageCache.totalCost()), qint64(4096));
    QVImageCore::imageCache.clear();

    // One row more is over it
    const QString overPath = dir.filePath("edge-over.png");
    const QVImageCore::FileVersion overVersion = QVImageCore::getFileVersion(overPath);
    const QVImageCore::ReadData over =
            QVImageCore::readFileOfVersion(overPath, QColorSpace(), 0, 0, &overVersion, 4096);
    QVERIFY(over.skippedForSize);
    QVERIFY(over.image.isNull());
    QCOMPARE(over.imageSize, QSize(1024, 1025));
}

void ImageCoreTests::preloadsByDecodedSize()
{
    QWidget host;
    QVImageCore core(&host);
    QVImageCore::imageCache.clear();
    QVImageCore::imageCache.setMaxCost(smallCacheSize);

    core.loadFile(dir.filePath("preload/1-shown.png"));
    QTRY_VERIFY(isSettled(core));
    QCOMPARE(core.getCurrentFileDetails().fileInfo.fileName(), QString("1-shown.png"));

    // The noise's file is over the limit but its pixels aren't: preloaded. The one-colour image's
    // file is far under it but its pixels aren't: not preloaded.
    QCOMPARE(cachedFileNames(), QStringList({ "1-shown.png", "3-noise.png" }));
    // Charged what was compared: 4 bytes a pixel, in KiB
    QCOMPARE(qint64(QVImageCore::imageCache.totalCost()),
             qint64(64 * 64 * 4 / 1024 + 700 * 700 * 4 / 1024));
}

void ImageCoreTests::preloadSkipsLargeImagesAtTheDefaultSize()
{
    // The default cache: the 8000 × 8000 image decodes to more than half of it, from a few KB
    QWidget host;
    QVImageCore core(&host);
    QVImageCore::imageCache.clear();

    core.loadFile(dir.filePath("default/1-shown.png"));
    QTRY_VERIFY(isSettled(core));
    QCOMPARE(core.getCurrentFileDetails().fileInfo.fileName(), QString("1-shown.png"));
    QCOMPARE(cachedFileNames(), QStringList({ "1-shown.png" }));
}

void ImageCoreTests::loadShowsAnImageTooLargeToPreload()
{
    QWidget host;
    QVImageCore core(&host);
    QVImageCore::imageCache.clear();
    QVImageCore::imageCache.setMaxCost(smallCacheSize);

    core.loadFile(dir.filePath("preload/1-shown.png"));
    QTRY_VERIFY(isSettled(core));
    QVERIFY(!cachedFileNames().contains("2-one-colour.png"));

    // Going there reads it
    core.loadFile(dir.filePath("preload/2-one-colour.png"));
    QTRY_VERIFY(isSettled(core));
    QCOMPARE(core.getCurrentFileDetails().fileInfo.fileName(), QString("2-one-colour.png"));
    QVERIFY(!core.getCurrentFileDetails().errorData.hasError);
    QVERIFY(core.getCurrentFileDetails().isPixmapLoaded);
    QCOMPARE(core.getLoadedPixmap().size(), QSize(1000, 1000));
    QCOMPARE(core.getLoadedPixmap().toImage().pixelColor(500, 500), QColor(200, 120, 40));
}

void ImageCoreTests::loadWaitingOnPreloadShowsAnImageTooLargeToPreload()
{
    QWidget host;
    QVImageCore core(&host);
    QVImageCore::imageCache.clear();
    QVImageCore::imageCache.setMaxCost(smallCacheSize);

    // Go to the one-colour image as soon as the first one shows, while its preload, started then,
    // is under way: the load waits on it, and the preload comes back without pixels
    const QString oneColourPath = dir.filePath("preload/2-one-colour.png");
    bool joinedPreload = false;
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = connect(
            &core, &QVImageCore::fileChanged, &core,
            [&core, &joinedPreload, connection, oneColourPath]() {
                QObject::disconnect(*connection);
                core.loadFile(oneColourPath);
                joinedPreload = !core.waitingOnPreloadKey.isEmpty();
            },
            Qt::QueuedConnection);

    core.loadFile(dir.filePath("preload/1-shown.png"));
    QTRY_VERIFY(isSettled(core)
                && core.getCurrentFileDetails().fileInfo.fileName() == "2-one-colour.png");
    QVERIFY(joinedPreload);
    QVERIFY(!core.getCurrentFileDetails().errorData.hasError);
    QVERIFY(core.getCurrentFileDetails().isPixmapLoaded);
    QCOMPARE(core.getLoadedPixmap().size(), QSize(1000, 1000));
    QCOMPARE(core.getLoadedPixmap().toImage().pixelColor(500, 500), QColor(200, 120, 40));
}

int main(int argc, char *argv[])
{
    // The preload tests start the app, whose settings go to a temporary INI file, never to the
    // app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    QVApplication app(argc, argv);
    ImageCoreTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_imagecoretests.moc"
