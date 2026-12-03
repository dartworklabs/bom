#include <QtTest>

#include "photometadata.h"
#include "qvcocoafunctions.h"

#include <QImage>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QUrl>

#include <time.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

// The info panel's macOS parts on photos the test writes with ImageIO itself: the metadata ImageIO
// reads back (QVCocoaFunctions::readPhotoMetadata) and dates as NSDateFormatter writes them. No
// windows, no Cocoa UI.
namespace {

// A dictionary of EXIF-style properties: text and numbers
CFMutableDictionaryRef dictionaryOf(const QVariantMap &values)
{
    CFMutableDictionaryRef dictionary =
            CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                      &kCFTypeDictionaryValueCallBacks);
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        CFStringRef key = it.key().toCFString();
        CFTypeRef value = nullptr;
        if (it.value().userType() == QMetaType::Double) {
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

// Writes a small photo with these EXIF, TIFF and GPS properties
bool writePhoto(const QString &path, const QVariantMap &exif, const QVariantMap &tiff,
                const QVariantMap &gps)
{
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef context =
            CGBitmapContextCreate(nullptr, 32, 24, 8, 0, colorSpace, kCGImageAlphaNoneSkipLast);
    CGColorSpaceRelease(colorSpace);
    if (!context)
        return false;
    CGContextSetRGBFillColor(context, 0.4, 0.6, 0.8, 1);
    CGContextFillRect(context, CGRectMake(0, 0, 32, 24));
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);

    CFURLRef url = QUrl::fromLocalFile(path).toCFURL();
    CGImageDestinationRef destination =
            CGImageDestinationCreateWithURL(url, CFSTR("public.jpeg"), 1, nullptr);
    CFRelease(url);
    if (!destination) {
        CGImageRelease(image);
        return false;
    }
    CFMutableDictionaryRef properties =
            CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                      &kCFTypeDictionaryValueCallBacks);
    const struct
    {
        CFStringRef key;
        const QVariantMap &values;
    } groups[] = { { kCGImagePropertyExifDictionary, exif },
                   { kCGImagePropertyTIFFDictionary, tiff },
                   { kCGImagePropertyGPSDictionary, gps } };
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

// A narrow no-break space (CLDR's before AM/PM) reads as a space
QString plainSpaces(QString text)
{
    text.replace(QChar(0x202F), QLatin1Char(' '));
    text.replace(QChar(0x00A0), QLatin1Char(' '));
    return text;
}

} // namespace

class PhotoMetadataTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void dateTakenWithoutOffset();
    void dateTakenWithOffset();
    void dateTakenAcrossDaylightSaving();
    void camera();
    void locationSouthWest();
    void locationNorthEast();
    void locationWithoutFix();
    void locationAtZeroZero();
    void pngWithoutExif();
    void missingFile();
    void datesInTheAppsLanguage();

private:
    QString photoPath(const QString &name) const { return dir.filePath(name); }

    QTemporaryDir dir;
};

void PhotoMetadataTests::initTestCase()
{
    QVERIFY(dir.isValid());
}

void PhotoMetadataTests::dateTakenWithoutOffset()
{
    // The clock time as recorded, kept as it is (floating, in UTC fields), never read as this
    // computer's local time
    const QString path = photoPath("local.jpg");
    QVERIFY(writePhoto(path, { { "DateTimeOriginal", "2026:12:02 19:39:00" } }, {}, {}));
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(path);
    QVERIFY(metadata.taken.isValid());
    QCOMPARE(metadata.taken.date(), QDate(2026, 12, 2));
    QCOMPARE(metadata.taken.time(), QTime(19, 39));
    QCOMPARE(metadata.taken.offsetFromUtc(), 0);
    QVERIFY(!metadata.takenHasOffset);
    QVERIFY(metadata.camera.isEmpty());
    QVERIFY(!metadata.hasLocation);
}

void PhotoMetadataTests::dateTakenAcrossDaylightSaving()
{
    // main() runs this in Los Angeles' time, whose clocks skip 2:00-3:00 on 2026-03-08 and repeat
    // 1:00-2:00 on 2026-11-01: a camera elsewhere wrote these times, and they stay as written
    QCOMPARE(QDateTime(QDate(2026, 3, 8), QTime(2, 30)).time(), QTime(3, 30));
    const struct
    {
        const char *name;
        const char *written;
        QDate date;
        QTime time;
        const char *shown;
    } cases[] = { { "gap.jpg", "2026:03:08 02:30:00", QDate(2026, 3, 8), QTime(2, 30),
                    "March 8, 2026 at 2:30 AM" },
                  { "overlap.jpg", "2026:11:01 01:30:00", QDate(2026, 11, 1), QTime(1, 30),
                    "November 1, 2026 at 1:30 AM" } };
    for (const auto &written : cases) {
        const QString path = photoPath(QString::fromLatin1(written.name));
        QVERIFY(writePhoto(path, { { "DateTimeOriginal", written.written } }, {}, {}));
        const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(path);
        QCOMPARE(metadata.taken.date(), written.date);
        QCOMPARE(metadata.taken.time(), written.time);
        QCOMPARE(
                plainSpaces(QVCocoaFunctions::formatDateTime(metadata.taken, QStringLiteral("en"))),
                QString::fromLatin1(written.shown));
    }
}

void PhotoMetadataTests::dateTakenWithOffset()
{
    // With OffsetTimeOriginal: the same clock time at that offset
    const QString path = photoPath("offset.jpg");
    QVERIFY(writePhoto(
            path,
            { { "DateTimeOriginal", "2026:12:02 19:39:00" }, { "OffsetTimeOriginal", "+09:00" } },
            {}, {}));
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(path);
    QCOMPARE(metadata.taken.date(), QDate(2026, 12, 2));
    QCOMPARE(metadata.taken.time(), QTime(19, 39));
    QCOMPARE(metadata.taken.offsetFromUtc(), 9 * 3600);
    QCOMPARE(metadata.taken.toUTC().time(), QTime(10, 39));
    QVERIFY(metadata.takenHasOffset);

    const QString west = photoPath("offset-west.jpg");
    QVERIFY(writePhoto(
            west,
            { { "DateTimeOriginal", "2026:07:04 08:15:30" }, { "OffsetTimeOriginal", "-05:00" } },
            {}, {}));
    const PhotoMetadata westMetadata = QVCocoaFunctions::readPhotoMetadata(west);
    QCOMPARE(westMetadata.taken.time(), QTime(8, 15, 30));
    QCOMPARE(westMetadata.taken.offsetFromUtc(), -5 * 3600);
}

void PhotoMetadataTests::camera()
{
    const QString canon = photoPath("canon.jpg");
    QVERIFY(writePhoto(canon, {}, { { "Make", "Canon" }, { "Model", "Canon EOS R5" } }, {}));
    QCOMPARE(QVCocoaFunctions::readPhotoMetadata(canon).camera, QStringLiteral("Canon EOS R5"));

    const QString apple = photoPath("apple.jpg");
    QVERIFY(writePhoto(apple, {}, { { "Make", "Apple" }, { "Model", "iPhone 15 Pro" } }, {}));
    QCOMPARE(QVCocoaFunctions::readPhotoMetadata(apple).camera,
             QStringLiteral("Apple iPhone 15 Pro"));
}

void PhotoMetadataTests::locationSouthWest()
{
    // EXIF keeps the hemisphere apart: south and west come back negative
    const QString path = photoPath("santiago.jpg");
    QVERIFY(writePhoto(path, {}, {},
                       { { "Latitude", 33.4489 },
                         { "LatitudeRef", "S" },
                         { "Longitude", 70.6693 },
                         { "LongitudeRef", "W" } }));
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(path);
    QVERIFY(metadata.hasLocation);
    QVERIFY2(qAbs(metadata.latitude - -33.4489) < 1e-4,
             qPrintable(QString::number(metadata.latitude)));
    QVERIFY2(qAbs(metadata.longitude - -70.6693) < 1e-4,
             qPrintable(QString::number(metadata.longitude)));
}

void PhotoMetadataTests::locationNorthEast()
{
    const QString path = photoPath("seoul.jpg");
    QVERIFY(writePhoto(path, {}, {},
                       { { "Latitude", 37.5665 },
                         { "LatitudeRef", "N" },
                         { "Longitude", 126.978 },
                         { "LongitudeRef", "E" } }));
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(path);
    QVERIFY(metadata.hasLocation);
    QVERIFY(qAbs(metadata.latitude - 37.5665) < 1e-4);
    QVERIFY(qAbs(metadata.longitude - 126.978) < 1e-4);
}

void PhotoMetadataTests::locationWithoutFix()
{
    // A receiver that said it had no fix ("V"): no place
    const QString path = photoPath("void.jpg");
    QVERIFY(writePhoto(path, {}, {},
                       { { "Latitude", 37.5665 },
                         { "LatitudeRef", "N" },
                         { "Longitude", 126.978 },
                         { "LongitudeRef", "E" },
                         { "Status", "V" } }));
    QVERIFY(!QVCocoaFunctions::readPhotoMetadata(path).hasLocation);

    // No latitude and longitude at all: no place either
    const QString altitude = photoPath("altitude.jpg");
    QVERIFY(writePhoto(altitude, {}, {}, { { "Altitude", 12.0 } }));
    QVERIFY(!QVCocoaFunctions::readPhotoMetadata(altitude).hasLocation);
}

void PhotoMetadataTests::locationAtZeroZero()
{
    // A fix at exactly 0°, 0° is a place like any other: the tags are there
    const QString zero = photoPath("zero.jpg");
    QVERIFY(writePhoto(zero, {}, {},
                       { { "Latitude", 0.0 },
                         { "LatitudeRef", "N" },
                         { "Longitude", 0.0 },
                         { "LongitudeRef", "E" },
                         { "Status", "A" } }));
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(zero);
    QVERIFY(metadata.hasLocation);
    QCOMPARE(metadata.latitude, 0.0);
    QCOMPARE(metadata.longitude, 0.0);
}

void PhotoMetadataTests::pngWithoutExif()
{
    const QString path = photoPath("plain.png");
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(Qt::darkCyan);
    QVERIFY(image.save(path, "PNG"));
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(path);
    QVERIFY(!metadata.taken.isValid());
    QVERIFY(metadata.camera.isEmpty());
    QVERIFY(!metadata.hasLocation);
}

void PhotoMetadataTests::missingFile()
{
    const PhotoMetadata metadata = QVCocoaFunctions::readPhotoMetadata(photoPath("nothing.jpg"));
    QVERIFY(!metadata.taken.isValid());
    QVERIFY(metadata.camera.isEmpty());
    QVERIFY(!metadata.hasLocation);
    QVERIFY(QVCocoaFunctions::readPhotoMetadata(QString()).camera.isEmpty());
}

void PhotoMetadataTests::datesInTheAppsLanguage()
{
    // Long date and short time in the language asked for, whatever this Mac's region and zone, at
    // the clock time the date holds
    const QDateTime seoul(QDate(2026, 12, 2), QTime(19, 39), QTimeZone(9 * 3600));
    const QDateTime newYork(QDate(2026, 12, 2), QTime(19, 39), QTimeZone(-5 * 3600));
    const QDateTime local(QDate(2026, 12, 2), QTime(19, 39));
    for (const QDateTime &dateTime : { seoul, newYork, local }) {
        QCOMPARE(plainSpaces(QVCocoaFunctions::formatDateTime(dateTime, QStringLiteral("en"))),
                 QStringLiteral("December 2, 2026 at 7:39 PM"));
        QCOMPARE(plainSpaces(QVCocoaFunctions::formatDateTime(dateTime, QStringLiteral("ko"))),
                 QStringLiteral("2026년 12월 2일 오후 7:39"));
    }
    QVERIFY(QVCocoaFunctions::formatDateTime(QDateTime(), QStringLiteral("en")).isEmpty());
}

int main(int argc, char *argv[])
{
    // In a time zone with daylight saving (dateTakenAcrossDaylightSaving)
    qputenv("TZ", "America/Los_Angeles");
    tzset();
    QCoreApplication app(argc, argv);
    PhotoMetadataTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_photometadatatests.moc"
