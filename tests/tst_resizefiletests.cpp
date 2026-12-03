#include <QtTest>

#include "bomresizer.h"
#include "photometadata.h"
#include "photoresize.h"
#include "qvcocoafunctions.h"

#include <QDir>
#include <QImage>
#include <QImageReader>
#include <QTemporaryDir>
#include <QUrl>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

// Resize…'s macOS writer (spec §6.15) on photos the test writes with ImageIO itself: the smaller
// photo keeps what the photo says (date taken, camera, place), comes out upright at exactly the
// size the window showed, and a see-through PNG made a JPEG is white where it was clear. No
// windows.
namespace {

CFMutableDictionaryRef newDictionary()
{
    return CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                     &kCFTypeDictionaryValueCallBacks);
}

// A dictionary of EXIF-style properties: text and numbers
CFMutableDictionaryRef dictionaryOf(const QVariantMap &values)
{
    CFMutableDictionaryRef dictionary = newDictionary();
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        CFStringRef key = it.key().toCFString();
        CFTypeRef value = nullptr;
        if (it.value().userType() == QMetaType::Double || it.value().userType() == QMetaType::Int) {
            const double number = it.value().toDouble();
            value = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &number);
        } else {
            value = it.value().toString().toCFString();
        }
        CFDictionarySetValue(dictionary, key, value);
        CFRelease(value);
        CFRelease(key);
    }
    return dictionary;
}

struct Fixture
{
    QSize stored = QSize(400, 300);
    // EXIF orientation 1–8, as stored
    int orientation = 1;
    QVariantMap exif;
    QVariantMap tiff;
    QVariantMap gps;
    CFStringRef type = CFSTR("public.jpeg");
    // Its right half see-through, not blue
    bool clearRight = false;
};

// Writes a photo whose stored pixels are red on the left half and blue (or nothing) on the right
bool writePhoto(const QString &path, const Fixture &fixture)
{
    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(nullptr, size_t(fixture.stored.width()),
                                                 size_t(fixture.stored.height()), 8, 0, colorSpace,
                                                 fixture.clearRight ? kCGImageAlphaPremultipliedLast
                                                                    : kCGImageAlphaNoneSkipLast);
    CGColorSpaceRelease(colorSpace);
    if (!context)
        return false;
    const qreal half = fixture.stored.width() / 2.0;
    CGContextClearRect(context, CGRectMake(0, 0, fixture.stored.width(), fixture.stored.height()));
    CGContextSetRGBFillColor(context, 0.9, 0.1, 0.1, 1);
    CGContextFillRect(context, CGRectMake(0, 0, half, fixture.stored.height()));
    if (!fixture.clearRight) {
        CGContextSetRGBFillColor(context, 0.1, 0.2, 0.9, 1);
        CGContextFillRect(context, CGRectMake(half, 0, half, fixture.stored.height()));
    }
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);

    CFURLRef url = QUrl::fromLocalFile(path).toCFURL();
    CGImageDestinationRef destination =
            CGImageDestinationCreateWithURL(url, fixture.type, 1, nullptr);
    CFRelease(url);
    if (!destination) {
        CGImageRelease(image);
        return false;
    }
    CFMutableDictionaryRef properties = newDictionary();
    // A whole number: ImageIO leaves out an orientation given as a fraction
    const int orientation = fixture.orientation;
    CFNumberRef orientationNumber =
            CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &orientation);
    CFDictionarySetValue(properties, kCGImagePropertyOrientation, orientationNumber);
    CFRelease(orientationNumber);
    const struct
    {
        CFStringRef key;
        const QVariantMap &values;
    } groups[] = { { kCGImagePropertyExifDictionary, fixture.exif },
                   { kCGImagePropertyTIFFDictionary, fixture.tiff },
                   { kCGImagePropertyGPSDictionary, fixture.gps } };
    for (const auto &group : groups) {
        if (group.values.isEmpty())
            continue;
        CFMutableDictionaryRef dictionary = dictionaryOf(group.values);
        CFDictionarySetValue(properties, group.key, dictionary);
        CFRelease(dictionary);
    }
    CGImageDestinationAddImage(destination, image, properties);
    const bool written = CGImageDestinationFinalize(destination);
    CFRelease(properties);
    CFRelease(destination);
    CGImageRelease(image);
    return written;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// The orientation the file says it has (0 when it says none), and its kind
int orientationOf(const QString &path, QString *type = nullptr)
{
    CFURLRef url = QUrl::fromLocalFile(path).toCFURL();
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, nullptr);
    CFRelease(url);
    if (!source)
        return -1;
    if (type)
        *type = QString::fromCFString(CGImageSourceGetType(source));
    int orientation = 0;
    CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr);
    if (properties) {
        const void *value = CFDictionaryGetValue(properties, kCGImagePropertyOrientation);
        if (value && CFGetTypeID(value) == CFNumberGetTypeID())
            CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberIntType, &orientation);
        CFRelease(properties);
    }
    CFRelease(source);
    return orientation;
}

bool isRed(QRgb pixel)
{
    return qRed(pixel) > 180 && qBlue(pixel) < 90;
}

bool isBlue(QRgb pixel)
{
    return qBlue(pixel) > 180 && qRed(pixel) < 90;
}

const QVariantMap jejuExif = { { "DateTimeOriginal", "2026:11:28 15:42:10" },
                               { "OffsetTimeOriginal", "+09:00" } };
const QVariantMap canon = { { "Make", "Canon" }, { "Model", "Canon EOS R5" } };
const QVariantMap jejuGps = { { "Latitude", 33.4996 },
                              { "LatitudeRef", "N" },
                              { "Longitude", 126.5312 },
                              { "LongitudeRef", "E" } };

} // namespace

class ResizeFileTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void keepsDateCameraAndPlace();
    void comesOutUpright();
    void exactSizes();
    void qualityChangesBytes();
    void clearPngBecomesWhiteJpeg();
    void heicKeptOrMadeJpeg();
    void unreadableSaysWhy();
    void copiesThroughTheResizerKeepIt();
    void macWriterSaysWhenMetadataIsLost();

private:
    QString path(const QString &name) const { return dir.filePath(name); }

    QTemporaryDir dir;
};

void ResizeFileTests::initTestCase()
{
    QVERIFY(dir.isValid());
}

void ResizeFileTests::keepsDateCameraAndPlace()
{
    Fixture fixture;
    fixture.exif = jejuExif;
    fixture.tiff = canon;
    fixture.gps = jejuGps;
    QVERIFY(writePhoto(path("jeju.jpg"), fixture));
    const PhotoMetadata before = QVCocoaFunctions::readPhotoMetadata(path("jeju.jpg"));
    QVERIFY(before.taken.isValid());

    PhotoResize::Output output;
    output.size = QSize(200, 150);
    output.format = "jpeg";
    QString error;
    const QByteArray data = PhotoResize::encodeWithImageIO(path("jeju.jpg"), output, &error);
    QVERIFY2(!data.isEmpty(), qPrintable(error));
    QVERIFY(writeFile(path("jeju small.jpg"), data));

    const PhotoMetadata after = QVCocoaFunctions::readPhotoMetadata(path("jeju small.jpg"));
    QCOMPARE(after.taken, before.taken);
    QCOMPARE(after.takenHasOffset, true);
    QCOMPARE(after.camera, QStringLiteral("Canon EOS R5"));
    QVERIFY(after.hasLocation);
    QCOMPARE(qRound(after.latitude * 10000), 334996);
    QCOMPARE(qRound(after.longitude * 10000), 1265312);
    QCOMPARE(QImage(path("jeju small.jpg")).size(), QSize(200, 150));
    QCOMPARE(orientationOf(path("jeju small.jpg")), 1);
}

void ResizeFileTests::comesOutUpright()
{
    // Stored 400 × 300 with red on the left, to be shown turned a quarter clockwise (6): it
    // shows 300 × 400 with red on top. The smaller photo is that, upright, and says so (1).
    Fixture fixture;
    fixture.orientation = 6;
    fixture.exif = jejuExif;
    QVERIFY(writePhoto(path("turned.jpg"), fixture));
    QCOMPARE(orientationOf(path("turned.jpg")), 6);
    const PhotoResize::Photo photo = PhotoResize::readPhoto(path("turned.jpg"));
    QCOMPARE(photo.size, QSize(300, 400));
    PhotoResize::Settings settings;
    settings.preset = PhotoResize::Preset::Half;
    const PhotoResize::Output output = PhotoResize::outputFor(photo, settings);
    QCOMPARE(output.size, QSize(150, 200));
    QString error;
    const QByteArray data = PhotoResize::encodeWithImageIO(path("turned.jpg"), output, &error);
    QVERIFY2(!data.isEmpty(), qPrintable(error));
    QVERIFY(writeFile(path("turned small.jpg"), data));
    QCOMPARE(orientationOf(path("turned small.jpg")), 1);
    QImageReader reader(path("turned small.jpg"));
    reader.setAutoTransform(false);
    const QImage image = reader.read();
    QCOMPARE(image.size(), QSize(150, 200));
    QVERIFY(isRed(image.pixel(75, 40)));
    QVERIFY(isBlue(image.pixel(75, 160)));
    // and still says when it was taken
    QVERIFY(QVCocoaFunctions::readPhotoMetadata(path("turned small.jpg")).taken.isValid());
}

void ResizeFileTests::exactSizes()
{
    // The size the window said, whichever way ImageIO would round the short edge
    const struct
    {
        QSize photo;
        PhotoResize::Preset preset;
        QSize expected;
    } cases[] = {
        { QSize(2976, 1600), PhotoResize::Preset::Long2048, QSize(2048, 1101) },
        { QSize(3001, 2001), PhotoResize::Preset::Half, QSize(1501, 1001) },
        { QSize(1001, 3001), PhotoResize::Preset::Long1080, QSize(360, 1080) },
        { QSize(1999, 1333), PhotoResize::Preset::Long1080, QSize(1080, 720) },
    };
    int index = 0;
    for (const auto &each : cases) {
        Fixture fixture;
        fixture.stored = each.photo;
        const QString source = path(QStringLiteral("exact-%1.jpg").arg(++index));
        QVERIFY(writePhoto(source, fixture));
        PhotoResize::Settings settings;
        settings.preset = each.preset;
        PhotoResize::Output output;
        output.size = PhotoResize::targetSize(each.photo, settings);
        output.format = "jpeg";
        QCOMPARE(output.size, each.expected);
        QString error;
        const QByteArray data = PhotoResize::encodeWithImageIO(source, output, &error);
        QVERIFY2(!data.isEmpty(), qPrintable(error));
        QImage image;
        QVERIFY(image.loadFromData(data, "JPEG"));
        QCOMPARE(image.size(), each.expected);
    }

    // Asked for more than the photo has (another, smaller one at its name since): never larger,
    // and its own shape
    Fixture small;
    small.stored = QSize(39, 30);
    QVERIFY(writePhoto(path("small.jpg"), small));
    PhotoResize::Output output;
    output.size = QSize(40, 30);
    output.format = "jpeg";
    QString error;
    QImage image;
    QVERIFY(image.loadFromData(PhotoResize::encodeWithImageIO(path("small.jpg"), output, &error),
                               "JPEG"));
    QCOMPARE(image.size(), QSize(39, 30));
    output.size = QSize(30, 40);
    QVERIFY(image.loadFromData(PhotoResize::encodeWithImageIO(path("small.jpg"), output, &error),
                               "JPEG"));
    QVERIFY(image.width() <= 39 && image.height() <= 30);
}

void ResizeFileTests::qualityChangesBytes()
{
    Fixture fixture;
    fixture.stored = QSize(1600, 1200);
    QVERIFY(writePhoto(path("quality.jpg"), fixture));
    // Something with detail, so the quality shows in the bytes
    QImage detail(1600, 1200, QImage::Format_RGB32);
    for (int y = 0; y < detail.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(detail.scanLine(y));
        for (int x = 0; x < detail.width(); ++x)
            line[x] = qRgb((x * 7 + y * 3) % 256, (x * y) % 256, (x ^ y) % 256);
    }
    QVERIFY(detail.save(path("quality.png")));
    PhotoResize::Output output;
    output.size = QSize(800, 600);
    output.format = "jpeg";
    QMap<int, int> bytes;
    for (const int quality : { 95, 85, 70 }) {
        output.quality = quality;
        QString error;
        const QByteArray data = PhotoResize::encodeWithImageIO(path("quality.png"), output, &error);
        QVERIFY2(!data.isEmpty(), qPrintable(error));
        bytes.insert(quality, data.size());
    }
    QVERIFY(bytes.value(95) > bytes.value(85));
    QVERIFY(bytes.value(85) > bytes.value(70));
}

void ResizeFileTests::clearPngBecomesWhiteJpeg()
{
    Fixture fixture;
    fixture.type = CFSTR("public.png");
    fixture.clearRight = true;
    QVERIFY(writePhoto(path("clear.png"), fixture));
    PhotoResize::Output output;
    output.size = QSize(200, 150);
    output.format = "jpeg";
    QString error;
    const QByteArray data = PhotoResize::encodeWithImageIO(path("clear.png"), output, &error);
    QVERIFY2(!data.isEmpty(), qPrintable(error));
    QImage image;
    QVERIFY(image.loadFromData(data, "JPEG"));
    QCOMPARE(image.size(), QSize(200, 150));
    QVERIFY(isRed(image.pixel(40, 75)));
    QVERIFY(qGray(image.pixel(160, 75)) > 240);

    // Kept a PNG, it stays see-through
    output.format = "png";
    const QByteArray png = PhotoResize::encodeWithImageIO(path("clear.png"), output, &error);
    QVERIFY(image.loadFromData(png, "PNG"));
    QCOMPARE(qAlpha(image.pixel(160, 75)), 0);
}

void ResizeFileTests::heicKeptOrMadeJpeg()
{
    Fixture fixture;
    fixture.type = CFSTR("public.heic");
    fixture.stored = QSize(800, 600);
    fixture.exif = jejuExif;
    fixture.gps = jejuGps;
    if (!writePhoto(path("photo.heic"), fixture))
        QSKIP("This Mac can't write HEIC");
    const PhotoMetadata before = QVCocoaFunctions::readPhotoMetadata(path("photo.heic"));

    for (const QByteArray &format : { QByteArray("heic"), QByteArray("jpeg") }) {
        PhotoResize::Output output;
        output.size = QSize(400, 300);
        output.format = format;
        QString error;
        const QByteArray data = PhotoResize::encodeWithImageIO(path("photo.heic"), output, &error);
        QVERIFY2(!data.isEmpty(), qPrintable(error));
        const QString written = path(QStringLiteral("photo small.%1").arg(QString(format)));
        QVERIFY(writeFile(written, data));
        QString type;
        QCOMPARE(orientationOf(written, &type), 1);
        QCOMPARE(type,
                 format == "heic" ? QStringLiteral("public.heic") : QStringLiteral("public.jpeg"));
        const PhotoMetadata after = QVCocoaFunctions::readPhotoMetadata(written);
        QCOMPARE(after.taken, before.taken);
        QVERIFY(after.hasLocation);
    }
}

void ResizeFileTests::unreadableSaysWhy()
{
    QVERIFY(writeFile(path("notes.jpg"), "not a photo"));
    PhotoResize::Output output;
    output.size = QSize(100, 100);
    output.format = "jpeg";
    QString error;
    QVERIFY(PhotoResize::encodeWithImageIO(path("notes.jpg"), output, &error).isEmpty());
    QCOMPARE(error, QStringLiteral("This photo couldn't be read."));
    // A kind ImageIO isn't asked to write
    Fixture fixture;
    QVERIFY(writePhoto(path("kind.jpg"), fixture));
    output.format = "webp";
    QVERIFY(PhotoResize::encodeWithImageIO(path("kind.jpg"), output, &error).isEmpty());
    QCOMPARE(error, QStringLiteral("The smaller photo couldn't be made."));
}

void ResizeFileTests::copiesThroughTheResizerKeepIt()
{
    const QString folder = path("resizer");
    QVERIFY(QDir().mkpath(folder));
    Fixture fixture;
    fixture.stored = QSize(1200, 900);
    fixture.exif = jejuExif;
    fixture.tiff = canon;
    fixture.gps = jejuGps;
    const QString source = QDir(folder).filePath("IMG_4203.jpg");
    QVERIFY(writePhoto(source, fixture));

    // The writer the app uses on macOS: ImageIO, with Qt's for what ImageIO can't read
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeOnMac);
    resizer.setMetadataExpected(true);
    PhotoResize::Settings settings;
    settings.preset = PhotoResize::Preset::Half;
    const PhotoResize::Photo photo = PhotoResize::readPhoto(source, resizer.identityFunction());
    BomResizer::Job job;
    job.items << BomResizer::Item{ source,         photo.identity,
                                   photo.size,     PhotoResize::outputFor(photo, settings),
                                   photo.baseName, PhotoResize::outputSuffix(photo, settings) };
    BomResizer::Result result;
    bool done = false;
    connect(&resizer, &BomResizer::finished, this, [&](const BomResizer::Result &finished) {
        result = finished;
        done = true;
    });
    resizer.start(job);
    QTRY_VERIFY(done);
    QCOMPARE(result.copies, 1);
    // Kept: nothing said about it
    QVERIFY(result.notes.isEmpty());
    const QString copy = QDir(folder).filePath("IMG_4203 (smaller).jpg");
    QCOMPARE(result.copyPaths, QStringList(copy));
    QCOMPARE(QDir(folder).entryList(QDir::Files | QDir::Hidden, QDir::Name),
             QStringList({ "IMG_4203 (smaller).jpg", "IMG_4203.jpg" }));
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(copy);
    QCOMPARE(metadata.taken, QVCocoaFunctions::readPhotoMetadata(source).taken);
    QCOMPARE(metadata.camera, QStringLiteral("Canon EOS R5"));
    QVERIFY(metadata.hasLocation);
    QCOMPARE(QImage(copy).size(), QSize(600, 450));
}

void ResizeFileTests::macWriterSaysWhenMetadataIsLost()
{
    // ImageIO reads the photo: its metadata goes with it, and the window knows beforehand
    Fixture fixture;
    fixture.exif = jejuExif;
    QVERIFY(writePhoto(path("kept.jpg"), fixture));
    QVERIFY(PhotoResize::imageIOCanRead(path("kept.jpg")));
    PhotoResize::Output output;
    output.size = QSize(200, 150);
    output.format = "jpeg";
    QString error;
    bool kept = false;
    QVERIFY(!PhotoResize::encodeOnMac(path("kept.jpg"), output, &error, &kept).isEmpty());
    QVERIFY(kept);

    // Something only Qt reads (here an XPM, which ImageIO doesn't): Qt's writer, without metadata,
    // and said so
    QImage image(400, 300, QImage::Format_RGB32);
    image.fill(QColor("#7FA6C9"));
    QVERIFY(image.save(path("plain.xpm"), "XPM"));
    QVERIFY(!PhotoResize::imageIOCanRead(path("plain.xpm")));
    kept = true;
    const QByteArray data = PhotoResize::encodeOnMac(path("plain.xpm"), output, &error, &kept);
    QVERIFY(!data.isEmpty());
    QVERIFY(!kept);
    QImage made;
    QVERIFY(made.loadFromData(data, "JPEG"));
    QCOMPARE(made.size(), QSize(200, 150));
    QVERIFY(!PhotoResize::imageIOCanRead(path("missing.jpg")));
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    ResizeFileTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_resizefiletests.moc"
