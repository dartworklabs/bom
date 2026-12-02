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
    void pngWithAlphaKeepsAlpha();
    void pixmapSharesOpaquePixels();

private:
    QImage decode(const QString &fileName, const QColorSpace &targetColorSpace = QColorSpace());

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
}

QImage ImageCoreTests::decode(const QString &fileName, const QColorSpace &targetColorSpace)
{
    QImageReader reader(dir.filePath(fileName));
    QImage image = reader.read();
    QVImageCore::prepareReadImage(image, targetColorSpace);
    return image;
}

void ImageCoreTests::opaqueJpegStaysRgb32_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QColorSpace>("targetColorSpace");
    QTest::newRow("color") << "color.jpg" << QColorSpace();
    QTest::newRow("color to Display P3") << "color.jpg" << QColorSpace(QColorSpace::DisplayP3);
    QTest::newRow("grayscale") << "gray.jpg" << QColorSpace();
}

void ImageCoreTests::opaqueJpegStaysRgb32()
{
    QFETCH(QString, fileName);
    QFETCH(QColorSpace, targetColorSpace);
    const QImage image = decode(fileName, targetColorSpace);
    QVERIFY(!image.isNull());
    QCOMPARE(image.format(), QImage::Format_RGB32);
}

void ImageCoreTests::pngWithAlphaKeepsAlpha()
{
    const QImage image = decode("alpha.png");
    QVERIFY(!image.isNull());
    QCOMPARE(image.format(), QImage::Format_ARGB32_Premultiplied);
    QCOMPARE(qAlpha(image.pixel(48, 0)), 96);
}

void ImageCoreTests::pixmapSharesOpaquePixels()
{
    // Sharing needs pixmaps that keep their pixels in an RGB32 image, as they do on macOS and on
    // the offscreen and 24-bit X11 screens
    QImage probe(8, 8, QImage::Format_RGB32);
    probe.fill(Qt::white);
    if (QPixmap::fromImage(probe).toImage().format() != QImage::Format_RGB32)
        QSKIP("This platform's pixmaps aren't RGB32 images");

    // The window's pixmap is made from the image that goes into the cache
    const QImage cachedImage = decode("color.jpg");
    const QPixmap pixmap = QPixmap::fromImage(QImage(cachedImage));
    QVERIFY2(pixmap.toImage().constBits() == cachedImage.constBits(),
             "The pixmap holds its own copy of the decoded pixels");
}

QTEST_MAIN(ImageCoreTests)

#include "tst_imagecoretests.moc"
