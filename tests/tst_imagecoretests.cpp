#include "qvimagecore.h"

#include <QtTest>
#include <QColorSpace>
#include <QImageReader>
#include <QPixmap>
#include <QTemporaryDir>

// How a decoded image is prepared for the cache and the screen: opaque photos stay in RGB32, the
// format of the window's pixmap, so the pixmap shares the cached pixels instead of copying them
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

private:
    QImage read(const QString &fileName) const;

    QTemporaryDir dir;
};

void ImageCoreTests::initTestCase()
{
    QVERIFY(dir.isValid());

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

QTEST_MAIN(ImageCoreTests)

#include "tst_imagecoretests.moc"
