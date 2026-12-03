#include <QtTest>

#include "photorotation.h"
#include "qvcocoafunctions.h"
#include "qvimagecore.h"

#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTransform>
#include <QUrl>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

using SaveResult = PhotoRotation::SaveResult;
using Status = SaveResult::Status;

// Turning a photo in its file with ImageIO (spec §6.13), on photos the test writes itself in a
// folder of its own: only the orientation changes, the pixels and the file's times stay, and Bom's
// own reader shows it turned. No windows, no Cocoa UI; never a real photo.
namespace {

// A photo of four coloured quarters (red, green / blue, white), 64 × 48, so any turn or mirror
// shows. Written by ImageIO as type, with an orientation (none when 0).
QByteArray makePhoto(CFStringRef type, int orientation, int imageCount = 1)
{
    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context =
            CGBitmapContextCreate(nullptr, 64, 48, 8, 0, colorSpace, kCGImageAlphaNoneSkipLast);
    CGColorSpaceRelease(colorSpace);
    if (!context)
        return {};
    // Bottom-up: the top half is at y 24–48
    const struct
    {
        CGRect rect;
        CGFloat red, green, blue;
    } quarters[] = { { CGRectMake(0, 24, 32, 24), 1, 0, 0 },
                     { CGRectMake(32, 24, 32, 24), 0, 1, 0 },
                     { CGRectMake(0, 0, 32, 24), 0, 0, 1 },
                     { CGRectMake(32, 0, 32, 24), 1, 1, 1 } };
    for (const auto &quarter : quarters) {
        CGContextSetRGBFillColor(context, quarter.red, quarter.green, quarter.blue, 1);
        CGContextFillRect(context, quarter.rect);
    }
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);

    CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorDefault, 0);
    CGImageDestinationRef destination =
            CGImageDestinationCreateWithData(data, type, size_t(imageCount), nullptr);
    if (!destination) {
        CGImageRelease(image);
        CFRelease(data);
        return {};
    }
    CFMutableDictionaryRef properties =
            CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                      &kCFTypeDictionaryValueCallBacks);
    if (orientation != 0) {
        CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &orientation);
        CFDictionarySetValue(properties, kCGImagePropertyOrientation, number);
        CFRelease(number);
    }
    for (int i = 0; i < imageCount; ++i)
        CGImageDestinationAddImage(destination, image, properties);
    const bool written = CGImageDestinationFinalize(destination);
    CFRelease(properties);
    CFRelease(destination);
    CGImageRelease(image);
    const QByteArray bytes = written
            ? QByteArray(reinterpret_cast<const char *>(CFDataGetBytePtr(data)),
                         int(CFDataGetLength(data)))
            : QByteArray();
    CFRelease(data);
    return bytes;
}

// What ImageIO reads of the bytes: the first image's orientation (1 without one), the number of
// images, and its pixels as stored (before any orientation)
struct ImageIORead
{
    bool ok = false;
    int orientation = 0;
    int count = 0;
    QByteArray pixels;
};

ImageIORead readWithImageIO(const QByteArray &bytes)
{
    ImageIORead read;
    CFDataRef data = bytes.toRawCFData();
    CGImageSourceRef source = CGImageSourceCreateWithData(data, nullptr);
    CFRelease(data);
    if (!source)
        return read;
    read.count = int(CGImageSourceGetCount(source));
    read.orientation = 1;
    if (CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr)) {
        if (auto number = static_cast<CFNumberRef>(
                    CFDictionaryGetValue(properties, kCGImagePropertyOrientation)))
            CFNumberGetValue(number, kCFNumberIntType, &read.orientation);
        CFRelease(properties);
    }
    if (CGImageRef image = CGImageSourceCreateImageAtIndex(source, 0, nullptr)) {
        if (CFDataRef pixels = CGDataProviderCopyData(CGImageGetDataProvider(image))) {
            read.pixels = QByteArray(reinterpret_cast<const char *>(CFDataGetBytePtr(pixels)),
                                     int(CFDataGetLength(pixels)));
            CFRelease(pixels);
        }
        CGImageRelease(image);
    }
    CFRelease(source);
    read.ok = !read.pixels.isEmpty();
    return read;
}

// The photo as Bom's reader shows it
QImage shownByBom(const QByteArray &bytes)
{
    QByteArray copy = bytes;
    QBuffer buffer(&copy);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    return reader.read().convertToFormat(QImage::Format_RGB32);
}

// A JPEG's compressed pixels: from the start of its scan to the end of the file
QByteArray jpegScan(const QByteArray &bytes)
{
    int at = 2;
    while (at + 4 <= bytes.size()) {
        if (uchar(bytes.at(at)) != 0xFF)
            return {};
        const uchar marker = uchar(bytes.at(at + 1));
        if (marker == 0xDA)
            return bytes.mid(at);
        at += 2 + (uchar(bytes.at(at + 2)) << 8 | uchar(bytes.at(at + 3)));
    }
    return {};
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

struct FileTimes
{
    struct timespec accessed, modified, created;
    ino_t inode;
};

FileTimes timesOf(const QString &path)
{
    struct stat st;
    FileTimes times = {};
    if (::stat(QFile::encodeName(path).constData(), &st) == 0) {
        times.accessed = st.st_atimespec;
        times.modified = st.st_mtimespec;
        times.created = st.st_birthtimespec;
        times.inode = st.st_ino;
    }
    return times;
}

bool operator==(const struct timespec &a, const struct timespec &b)
{
    return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

// Sets a file's access and modification times a while back (to the nanosecond), as a photo's
void ageFile(const QString &path)
{
    const struct timespec times[2] = { { 1600000000, 123456789 }, { 1500000000, 987654321 } };
    ::utimensat(AT_FDCWD, QFile::encodeName(path).constData(), times, 0);
}

} // namespace

class RotationFileTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void savesOnlyTheOrientation_data();
    void savesOnlyTheOrientation();
    void undoPutsTheOrientationBack_data();
    void undoPutsTheOrientationBack();
    void alreadySoWritesNothing();
    void kindsItCantSave_data();
    void kindsItCantSave();
    void readOnlyFileStaysAsItWas();
    void lockedFileStaysAsItWas();
    void changedOrGoneFileStaysAsItWas();
    void reorientedDataIsCheckedInMemory();

private:
    QString photo(const QString &name, const QByteArray &bytes);

    QTemporaryDir dir;
    int count = 0;
};

void RotationFileTests::initTestCase()
{
    QVERIFY(dir.isValid());
    // The fixtures below are made here, in this folder only
    QVERIFY(!makePhoto(CFSTR("public.jpeg"), 1).isEmpty());
}

QString RotationFileTests::photo(const QString &name, const QByteArray &bytes)
{
    const QString path = dir.filePath(QStringLiteral("%1-%2").arg(++count).arg(name));
    if (bytes.isEmpty() || !writeFile(path, bytes))
        return {};
    ageFile(path);
    return path;
}

void RotationFileTests::savesOnlyTheOrientation_data()
{
    QTest::addColumn<QString>("type");
    QTest::addColumn<int>("start");
    QTest::addColumn<int>("turns");

    // JPEG, HEIC and TIFF: upright, already turned, mirrored and with no orientation at all (0),
    // turned right, left and halfway
    for (const char *type : { "public.jpeg", "public.heic", "public.tiff" }) {
        for (const int start : { 0, 1, 6, 8, 2, 5 }) {
            for (const int turns : { 1, -1, 2 }) {
                QTest::addRow("%s-%d-%+d", type, start, turns)
                        << QString::fromLatin1(type) << start << turns;
            }
        }
    }
}

void RotationFileTests::savesOnlyTheOrientation()
{
    QFETCH(QString, type);
    QFETCH(int, start);
    QFETCH(int, turns);

    CFStringRef cfType = type.toCFString();
    const QByteArray original = makePhoto(cfType, start);
    CFRelease(cfType);
    if (original.isEmpty() && type == QLatin1String("public.heic"))
        QSKIP("This Mac can't write HEIC");
    const QString path = photo(QStringLiteral("photo"), original);
    QVERIFY(!path.isEmpty());
    const ImageIORead before = readWithImageIO(original);
    QVERIFY(before.ok);
    const int startOrientation = start == 0 ? 1 : start;
    QCOMPARE(before.orientation, startOrientation);
    const FileTimes timesBefore = timesOf(path);
    const QImage shownBefore = shownByBom(original);
    QVERIFY(!shownBefore.isNull());

    const QVImageCore::FileVersion version = QVImageCore::getFileVersion(path);
    const SaveResult result = QVCocoaFunctions::saveOrientation(path, version, turns, 0);
    QVERIFY2(result.isSaved(), qPrintable(result.detail));
    const int expected = PhotoRotation::turned(startOrientation, turns);
    QCOMPARE(result.previousOrientation, startOrientation);
    QCOMPARE(result.orientation, expected);
    QCOMPARE(result.turns(), (turns % 4 + 4) % 4);
    QCOMPARE(result.version, QVImageCore::getFileVersion(path));

    // ImageIO reads the new orientation, and the very same pixels
    const QByteArray saved = readFile(path);
    const ImageIORead after = readWithImageIO(saved);
    QVERIFY(after.ok);
    QCOMPARE(after.orientation, expected);
    QCOMPARE(after.count, 1);
    QVERIFY(after.pixels == before.pixels);
    // A JPEG's compressed pixels are the same bytes: nothing was compressed again
    if (type == QLatin1String("public.jpeg")) {
        QVERIFY(!jpegScan(original).isEmpty());
        QVERIFY(jpegScan(saved) == jpegScan(original));
        // With an Orientation tag already there, only it changed
        if (start != 0)
            QCOMPARE(saved.size(), original.size());
    }

    // Bom shows it turned as the person turned it, and nothing else of it changed
    QTransform turn;
    turn.rotate(turns * 90);
    QCOMPARE(shownByBom(saved), shownBefore.transformed(turn));

    // The same file, with its times as they were: sorting by date doesn't move it
    const FileTimes timesAfter = timesOf(path);
    QCOMPARE(timesAfter.inode, timesBefore.inode);
    QVERIFY(timesAfter.modified == timesBefore.modified);
    QVERIFY(timesAfter.accessed == timesBefore.accessed);
    QVERIFY(timesAfter.created == timesBefore.created);
}

void RotationFileTests::undoPutsTheOrientationBack_data()
{
    QTest::addColumn<QString>("type");
    QTest::addColumn<int>("start");
    for (const char *type : { "public.jpeg", "public.heic", "public.tiff" }) {
        for (const int start : { 1, 6, 2 })
            QTest::addRow("%s-%d", type, start) << QString::fromLatin1(type) << start;
    }
}

void RotationFileTests::undoPutsTheOrientationBack()
{
    QFETCH(QString, type);
    QFETCH(int, start);

    CFStringRef cfType = type.toCFString();
    const QByteArray original = makePhoto(cfType, start);
    CFRelease(cfType);
    if (original.isEmpty() && type == QLatin1String("public.heic"))
        QSKIP("This Mac can't write HEIC");
    const QString path = photo(QStringLiteral("undo"), original);
    QVERIFY(!path.isEmpty());
    const FileTimes timesBefore = timesOf(path);
    const QByteArray pixelsBefore = readWithImageIO(original).pixels;

    // Turned three times as one write, then put back to the orientation it had
    const SaveResult turned =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 3, 0);
    QVERIFY2(turned.isSaved(), qPrintable(turned.detail));
    QCOMPARE(turned.orientation, PhotoRotation::turned(start, 3));
    const SaveResult undone =
            QVCocoaFunctions::saveOrientation(path, turned.version, 0, turned.previousOrientation);
    QVERIFY2(undone.isSaved(), qPrintable(undone.detail));
    QCOMPARE(undone.previousOrientation, turned.orientation);
    QCOMPARE(undone.orientation, start);
    QCOMPARE(undone.turns(), 1);

    const QByteArray restored = readFile(path);
    const ImageIORead after = readWithImageIO(restored);
    QCOMPARE(after.orientation, start);
    QVERIFY(after.pixels == pixelsBefore);
    QCOMPARE(shownByBom(restored), shownByBom(original));
    // A JPEG comes back byte for byte: only its Orientation tag changed, twice
    if (type == QLatin1String("public.jpeg"))
        QVERIFY(restored == original);
    const FileTimes timesAfter = timesOf(path);
    QVERIFY(timesAfter.modified == timesBefore.modified);
    QCOMPARE(timesAfter.inode, timesBefore.inode);
}

void RotationFileTests::alreadySoWritesNothing()
{
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 6);
    const QString path = photo(QStringLiteral("same.jpg"), original);
    QVERIFY(!path.isEmpty());
    const QVImageCore::FileVersion version = QVImageCore::getFileVersion(path);

    // Four quarter turns, or the orientation it has: saved, nothing written
    const struct
    {
        int turns, orientation;
    } asks[] = { { 4, 0 }, { 0, 6 } };
    for (const auto &ask : asks) {
        const SaveResult result =
                QVCocoaFunctions::saveOrientation(path, version, ask.turns, ask.orientation);
        QVERIFY(result.isSaved());
        QCOMPARE(result.previousOrientation, 6);
        QCOMPARE(result.orientation, 6);
        QCOMPARE(result.turns(), 0);
        QCOMPARE(result.version, version);
    }
    QVERIFY(readFile(path) == original);
}

void RotationFileTests::kindsItCantSave_data()
{
    QTest::addColumn<QString>("type");
    QTest::addColumn<int>("imageCount");
    // PNG keeps an orientation that Qt's PNG reader ignores; GIF ImageIO can't change; a TIFF of
    // two pages has no one image to turn
    QTest::newRow("png") << QStringLiteral("public.png") << 1;
    QTest::newRow("gif") << QStringLiteral("com.compuserve.gif") << 1;
    QTest::newRow("two-page tiff") << QStringLiteral("public.tiff") << 2;
}

void RotationFileTests::kindsItCantSave()
{
    QFETCH(QString, type);
    QFETCH(int, imageCount);

    CFStringRef cfType = type.toCFString();
    const QByteArray original = makePhoto(cfType, 1, imageCount);
    CFRelease(cfType);
    QVERIFY(!original.isEmpty());
    const QString path = photo(QStringLiteral("unsupported"), original);
    const FileTimes timesBefore = timesOf(path);

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(result.status, Status::Unsupported);
    QCOMPARE(result.turns(), 0);
    QVERIFY(readFile(path) == original);
    QVERIFY(timesOf(path).modified == timesBefore.modified);

    // A text file named like a photo isn't one either
    const QString text = photo(QStringLiteral("text.jpg"), "not a photo");
    QCOMPARE(
            QVCocoaFunctions::saveOrientation(text, QVImageCore::getFileVersion(text), 1, 0).status,
            Status::Unsupported);
    QCOMPARE(readFile(text), QByteArray("not a photo"));
}

void RotationFileTests::readOnlyFileStaysAsItWas()
{
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("readonly.jpg"), original);
    QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::ReadGroup | QFile::ReadOther));
    const auto restore = qScopeGuard(
            [&path]() { QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner); });
    const FileTimes timesBefore = timesOf(path);

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(result.status, Status::ReadOnly);
    QVERIFY(readFile(path) == original);
    QVERIFY(timesOf(path).modified == timesBefore.modified);
}

void RotationFileTests::lockedFileStaysAsItWas()
{
    // Locked in Finder (the user immutable flag): even its owner can't write it
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("locked.jpg"), original);
    const QByteArray nativePath = QFile::encodeName(path);
    QCOMPARE(::chflags(nativePath.constData(), UF_IMMUTABLE), 0);
    const auto unlock = qScopeGuard([&nativePath]() { ::chflags(nativePath.constData(), 0); });

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(result.status, Status::ReadOnly);
    QVERIFY(readFile(path) == original);
}

void RotationFileTests::changedOrGoneFileStaysAsItWas()
{
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("changed.jpg"), original);
    const QVImageCore::FileVersion shown = QVImageCore::getFileVersion(path);

    // Written by something else since it was shown: not this saver's to turn
    const QByteArray other = makePhoto(CFSTR("public.jpeg"), 3);
    QVERIFY(writeFile(path, other));
    QVERIFY(QVImageCore::getFileVersion(path) != shown);
    QCOMPARE(QVCocoaFunctions::saveOrientation(path, shown, 1, 0).status, Status::Changed);
    QVERIFY(readFile(path) == other);

    // Gone
    QVERIFY(QFile::remove(path));
    QCOMPARE(QVCocoaFunctions::saveOrientation(path, shown, 1, 0).status, Status::Changed);
    QVERIFY(!QFile::exists(path));
}

void RotationFileTests::reorientedDataIsCheckedInMemory()
{
    // The bytes alone, before any file: the orientation asked for, read back by ImageIO
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 2);
    int previous = 0;
    int now = 0;
    QString error;
    bool unsupported = true;
    const QByteArray turned = QVCocoaFunctions::reorientImageData(original, -1, 0, &previous, &now,
                                                                  &error, &unsupported);
    QVERIFY2(!turned.isEmpty(), qPrintable(error));
    QVERIFY(!unsupported);
    // Mirrored, then a quarter turn left: mirrored and three quarters right
    QCOMPARE(previous, 2);
    QCOMPARE(now, 5);
    QCOMPARE(readWithImageIO(turned).orientation, 5);
    QVERIFY(PhotoRotation::readerShows(turned, original, now, previous));

    // Not a photo ImageIO knows
    QVERIFY(QVCocoaFunctions::reorientImageData("nothing", 1, 0, &previous, &now, &error,
                                                &unsupported)
                    .isEmpty());
    QVERIFY(unsupported);
}

int main(int argc, char *argv[])
{
    // Nothing here reads settings; should anything, it goes to a temporary INI file
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QCoreApplication app(argc, argv);
    RotationFileTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_rotationfiletests.moc"
