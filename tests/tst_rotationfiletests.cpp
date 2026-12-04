#include <QtTest>

#include "photorotation.h"
#include "qvcocoafunctions.h"
#include "qvimagecore.h"

#include <QBuffer>
#include <QDir>
#include <QFuture>
#include <QtConcurrent/QtConcurrentRun>
#include <QImage>
#include <QImageReader>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTransform>
#include <QUrl>

#include <cstdio>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

using SaveResult = PhotoRotation::SaveResult;
using Status = SaveResult::Status;

// Turning a photo in its file with ImageIO (spec §6.13), on photos the test writes itself in a
// folder of its own: only the orientation changes, the pixels stay, Bom's own reader shows it
// turned, and the turned file takes the file's place in one step only if the file is still the one
// read, keeping its creation date, permissions and Finder tags (its modification date is new).
// Stopped or ended before that step, the file is as it was. No windows, no Cocoa UI; never a real
// photo.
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

// Puts another file with the very same bytes and modification time at path, as a sync client that
// downloads the same photo again would
bool replaceWithSameBytes(const QString &path)
{
    const QByteArray nativePath = QFile::encodeName(path);
    struct stat st;
    if (::stat(nativePath.constData(), &st) != 0)
        return false;
    const QString other = path + QStringLiteral(".arriving");
    const QByteArray nativeOther = QFile::encodeName(other);
    const struct timespec times[2] = { st.st_atimespec, st.st_mtimespec };
    return writeFile(other, readFile(path))
            && ::utimensat(AT_FDCWD, nativeOther.constData(), times, 0) == 0
            && ::rename(nativeOther.constData(), nativePath.constData()) == 0;
}

// Writes bytes of the file's size into the file itself (same inode), then puts its access and
// modification times back
bool rewriteInPlace(const QString &path, const QByteArray &bytes)
{
    const QByteArray nativePath = QFile::encodeName(path);
    struct stat st;
    if (::stat(nativePath.constData(), &st) != 0 || st.st_size != bytes.size())
        return false;
    const int fd = ::open(nativePath.constData(), O_WRONLY);
    if (fd < 0)
        return false;
    const bool written = ::pwrite(fd, bytes.constData(), size_t(bytes.size()), 0) == bytes.size();
    ::close(fd);
    const struct timespec times[2] = { st.st_atimespec, st.st_mtimespec };
    return written && ::utimensat(AT_FDCWD, nativePath.constData(), times, 0) == 0;
}

// A Finder tag ("Green"), as Finder stores it
const char tagsName[] = "com.apple.metadata:_kMDItemUserTags";
const QByteArray greenTag = QByteArray::fromHex(
        "62706c6973743030a10155477265656e0a080a00000000000001010000000000000002000000000000000000"
        "00000000000010");

QByteArray xattrOf(const QString &path, const char *name)
{
    char value[512];
    const ssize_t size =
            ::getxattr(QFile::encodeName(path).constData(), name, value, sizeof(value), 0, 0);
    return size < 0 ? QByteArray() : QByteArray(value, int(size));
}

// The turned copies left in a folder, by name (".<photo>.bom-rotate-XXXXXX")
QStringList copiesIn(const QString &folder)
{
    QStringList copies;
    const auto names = QDir(folder).entryList(QDir::Files | QDir::Hidden | QDir::System);
    for (const QString &name : names) {
        if (name.contains(QLatin1String(".bom-rotate-")))
            copies.append(name);
    }
    return copies;
}

} // namespace

class RotationFileTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();

    void savesOnlyTheOrientation_data();
    void savesOnlyTheOrientation();
    void undoPutsTheOrientationBack_data();
    void undoPutsTheOrientationBack();
    void alreadySoWritesNothing();
    void kindsItCantSave_data();
    void kindsItCantSave();
    void readOnlyFileStaysAsItWas();
    void readOnlyFolderLeavesTheFile();
    void lockedFileStaysAsItWas();
    void changedOrGoneFileStaysAsItWas();
    void changedBeforeTheReplaceStaysAsChanged();
    void rewrittenInPlaceBeforeTheReplaceStaysAsRewritten();
    void failureBeforeTheReplaceLeavesTheFile();
    void endingBeforeTheReplaceLeavesTheFile();
    void linkTurnsThePhotoItLeadsTo();
    void retargetedLinkStaysAsItWas();
    void fileTurnedIntoALinkStaysAsItWas();
    void undoOnlyWritesTheFileItSaved_data();
    void undoOnlyWritesTheFileItSaved();
    void somethingElseRightAfterTheSwapGetsNoUndo_data();
    void somethingElseRightAfterTheSwapGetsNoUndo();
    void pipeInItsPlaceDoesntHoldTheSave();
    void refusedReplaceRemovesTheCopyLater();
    void unsearchableFolderKeepsTheCopyToRemove();
    void onlyItsOwnCopiesAreRemoved();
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

void RotationFileTests::cleanup()
{
    QVCocoaFunctions::setBeforeReplaceForTests({});
    QVCocoaFunctions::setAfterReplaceForTests({});
    // No test leaves a turned copy behind, but the one that ends the process before the replace
    QCOMPARE(copiesIn(dir.path()), QStringList());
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
    // Its own permissions and a Finder tag, which the turned file keeps
    QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup));
    QCOMPARE(::setxattr(QFile::encodeName(path).constData(), tagsName, greenTag.constData(),
                        size_t(greenTag.size()), 0, 0),
             0);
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

    // A new file in its place, modified now (so sync clients see the change, owner 2026-12-04),
    // created when it was, with its permissions and Finder tag; nothing left beside it
    const FileTimes timesAfter = timesOf(path);
    QVERIFY(timesAfter.inode != timesBefore.inode);
    QVERIFY(timesAfter.modified.tv_sec > timesBefore.modified.tv_sec);
    QVERIFY(timesAfter.created == timesBefore.created);
    struct stat st;
    QCOMPARE(::stat(QFile::encodeName(path).constData(), &st), 0);
    QCOMPARE(int(st.st_mode & 07777), 0640);
    QCOMPARE(xattrOf(path, tagsName), greenTag);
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
    const SaveResult undone = QVCocoaFunctions::saveOrientation(path, turned.identity(), 0,
                                                                turned.previousOrientation);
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
    // Saved twice: modified now, created when it was
    const FileTimes timesAfter = timesOf(path);
    QVERIFY(timesAfter.modified.tv_sec > timesBefore.modified.tv_sec);
    QVERIFY(timesAfter.created == timesBefore.created);
}

void RotationFileTests::alreadySoWritesNothing()
{
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 6);
    const QString path = photo(QStringLiteral("same.jpg"), original);
    QVERIFY(!path.isEmpty());
    const QVImageCore::FileVersion version = QVImageCore::getFileVersion(path);
    const FileTimes timesBefore = timesOf(path);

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
    QCOMPARE(timesOf(path).inode, timesBefore.inode);
    QVERIFY(timesOf(path).modified == timesBefore.modified);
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

void RotationFileTests::readOnlyFolderLeavesTheFile()
{
    // A writable photo in a folder that can't take a new file: the turned copy has nowhere to go
    const QString folder = dir.filePath(QStringLiteral("readonly-folder"));
    QVERIFY(QDir().mkpath(folder));
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = QDir(folder).filePath(QStringLiteral("photo.jpg"));
    QVERIFY(writeFile(path, original));
    const QByteArray nativeFolder = QFile::encodeName(folder);
    QCOMPARE(::chmod(nativeFolder.constData(), 0555), 0);
    const auto restore =
            qScopeGuard([&nativeFolder]() { ::chmod(nativeFolder.constData(), 0755); });
    const FileTimes timesBefore = timesOf(path);

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(result.status, Status::ReadOnly);
    QVERIFY(readFile(path) == original);
    QCOMPARE(timesOf(path).inode, timesBefore.inode);
    QCOMPARE(copiesIn(folder), QStringList());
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

void RotationFileTests::changedBeforeTheReplaceStaysAsChanged()
{
    // Another program writes the photo while its turned copy is being made: the copy is dropped
    // and the file stays as that program wrote it
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("raced.jpg"), original);
    const QByteArray other = makePhoto(CFSTR("public.jpeg"), 3);
    QString copySeen;
    QVCocoaFunctions::setBeforeReplaceForTests([&](const QString &file, const QString &copyPath) {
        copySeen = copyPath;
        return file == path && writeFile(file, other);
    });

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(result.status, Status::Changed);
    QCOMPARE(result.turns(), 0);
    QVERIFY(readFile(path) == other);
    // The copy was made beside it, and is gone
    QCOMPARE(QFileInfo(copySeen).absolutePath(), QFileInfo(path).absolutePath());
    QVERIFY(!QFile::exists(copySeen));
}

void RotationFileTests::rewrittenInPlaceBeforeTheReplaceStaysAsRewritten()
{
    // Another program rewrites the photo in place while its turned copy is made: other bytes, the
    // same size, its modification time put back, so only its change time tells. The copy is
    // dropped and the file stays as that program wrote it.
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("rewritten.jpg"), original);
    const QVImageCore::FileVersion version = QVImageCore::getFileVersion(path);
    int previous = 0;
    int now = 0;
    QString error;
    bool unsupported = false;
    const QByteArray theirs = QVCocoaFunctions::reorientImageData(original, 0, 3, &previous, &now,
                                                                  &error, &unsupported);
    QCOMPARE(theirs.size(), original.size());
    QVERIFY(theirs != original);
    bool rewritten = false;
    QVCocoaFunctions::setBeforeReplaceForTests([&](const QString &file, const QString &) {
        rewritten = rewriteInPlace(file, theirs);
        return rewritten;
    });

    const SaveResult result = QVCocoaFunctions::saveOrientation(path, version, 1, 0);
    QVERIFY(rewritten);
    // Its version alone can't tell
    QCOMPARE(QVImageCore::getFileVersion(path), version);
    QCOMPARE(result.status, Status::Changed);
    QCOMPARE(result.turns(), 0);
    QVERIFY(readFile(path) == theirs);
    QCOMPARE(readWithImageIO(readFile(path)).orientation, 3);
    QCOMPARE(copiesIn(dir.path()), QStringList());
}

void RotationFileTests::failureBeforeTheReplaceLeavesTheFile()
{
    // Anything that stops it after the turned copy is written and before it takes the file's place
    // leaves the file byte for byte as it was, and no copy
    for (const char *type : { "public.jpeg", "public.heic", "public.tiff" }) {
        CFStringRef cfType = CFStringCreateWithCString(nullptr, type, kCFStringEncodingUTF8);
        const QByteArray original = makePhoto(cfType, 6);
        CFRelease(cfType);
        if (original.isEmpty())
            continue;
        const QString path = photo(QStringLiteral("stopped"), original);
        const FileTimes timesBefore = timesOf(path);
        bool copyWritten = false;
        QVCocoaFunctions::setBeforeReplaceForTests(
                [&copyWritten](const QString &, const QString &copyPath) {
                    copyWritten = readWithImageIO(readFile(copyPath)).orientation == 3;
                    return false;
                });

        const SaveResult result =
                QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
        QVERIFY2(copyWritten, type);
        QCOMPARE(result.status, Status::Failed);
        QVERIFY2(readFile(path) == original, type);
        QCOMPARE(timesOf(path).inode, timesBefore.inode);
        QVERIFY(timesOf(path).modified == timesBefore.modified);
        QCOMPARE(copiesIn(dir.path()), QStringList());
    }
}

void RotationFileTests::endingBeforeTheReplaceLeavesTheFile()
{
    // The process ends (a crash, a forced quit) after the turned copy is written and before it
    // takes the file's place: this test run again, ending itself there (see main)
    for (const char *type : { "public.jpeg", "public.tiff" }) {
        CFStringRef cfType = CFStringCreateWithCString(nullptr, type, kCFStringEncodingUTF8);
        const QByteArray original = makePhoto(cfType, 1);
        CFRelease(cfType);
        const QString path = photo(QStringLiteral("ended"), original);
        const FileTimes timesBefore = timesOf(path);

        QProcess process;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("BOM_ROTATION_END_BEFORE_REPLACE"), path);
        process.setProcessEnvironment(environment);
        process.start(QCoreApplication::applicationFilePath(), {});
        QVERIFY(process.waitForFinished(30000));
        QCOMPARE(process.exitCode(), 3);

        // The file as it was, still a photo with its orientation; its copy stays behind, hidden
        QVERIFY2(readFile(path) == original, type);
        QCOMPARE(timesOf(path).inode, timesBefore.inode);
        QCOMPARE(readWithImageIO(readFile(path)).orientation, 1);
        const QStringList copies = copiesIn(dir.path());
        QCOMPARE(copies.size(), 1);
        QVERIFY(copies.first().startsWith(QLatin1Char('.')));
        QVERIFY(QFile::remove(dir.filePath(copies.first())));
    }
}

void RotationFileTests::linkTurnsThePhotoItLeadsTo()
{
    // Opened through a symbolic link: the photo it leads to turns, and the link stays a link
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString target = photo(QStringLiteral("target.jpg"), original);
    const QString link = dir.filePath(QStringLiteral("link.jpg"));
    QVERIFY(QFile::link(target, link));
    const auto removeLink = qScopeGuard([&link]() { QFile::remove(link); });

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(link, QVImageCore::getFileVersion(link), 1, 0);
    QVERIFY2(result.isSaved(), qPrintable(result.detail));
    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(QFileInfo(link).canonicalFilePath(), QFileInfo(target).canonicalFilePath());
    QCOMPARE(readWithImageIO(readFile(target)).orientation, 6);
    QCOMPARE(result.version, QVImageCore::getFileVersion(link));
}

void RotationFileTests::retargetedLinkStaysAsItWas()
{
    // The link leads to A when the save starts and to B before the turned copy would take A's
    // place: neither turns, and for an Undo through the link likewise
    const QByteArray originalA = makePhoto(CFSTR("public.jpeg"), 1);
    const QByteArray originalB = makePhoto(CFSTR("public.jpeg"), 3);
    const QString a = photo(QStringLiteral("a.jpg"), originalA);
    const QString b = photo(QStringLiteral("b.jpg"), originalB);
    const QString link = dir.filePath(QStringLiteral("retargeted.jpg"));
    QVERIFY(QFile::link(a, link));
    const auto removeLink = qScopeGuard([&link]() { QFile::remove(link); });
    const auto retarget = [&link](const QString &to) {
        return QFile::remove(link) && QFile::link(to, link);
    };

    QVCocoaFunctions::setBeforeReplaceForTests(
            [&](const QString &, const QString &) { return retarget(b); });
    const SaveResult result =
            QVCocoaFunctions::saveOrientation(link, QVImageCore::getFileVersion(link), 1, 0);
    QCOMPARE(result.status, Status::Changed);
    QVERIFY(readFile(a) == originalA);
    QVERIFY(readFile(b) == originalB);
    QCOMPARE(QFileInfo(link).canonicalFilePath(), QFileInfo(b).canonicalFilePath());

    // Saved through the link to A; the link then leads to B: Undo writes to neither
    QVCocoaFunctions::setBeforeReplaceForTests({});
    QVERIFY(retarget(a));
    const SaveResult saved =
            QVCocoaFunctions::saveOrientation(link, QVImageCore::getFileVersion(link), 1, 0);
    QVERIFY2(saved.isSaved(), qPrintable(saved.detail));
    const QByteArray turnedA = readFile(a);
    QVERIFY(retarget(b));
    const SaveResult undone =
            QVCocoaFunctions::saveOrientation(link, saved.identity(), 0, saved.previousOrientation);
    QCOMPARE(undone.status, Status::Changed);
    QVERIFY(readFile(a) == turnedA);
    QVERIFY(readFile(b) == originalB);
}

void RotationFileTests::fileTurnedIntoALinkStaysAsItWas()
{
    // The photo itself becomes a link to the very same file (moved away under another name) while
    // its copy is made: the file it was is still of the version read, but the link isn't turned
    // into a file, and the photo stays as it was
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("becomes-link.jpg"), original);
    const QString moved = dir.filePath(QStringLiteral("moved-away.jpg"));
    QVCocoaFunctions::setBeforeReplaceForTests([&](const QString &file, const QString &) {
        return QFile::rename(file, moved) && QFile::link(moved, file);
    });
    const auto removeBoth = qScopeGuard([&]() {
        QFile::remove(path);
        QFile::remove(moved);
    });

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(result.status, Status::Changed);
    QVERIFY(QFileInfo(path).isSymLink());
    QVERIFY(readFile(moved) == original);
}

void RotationFileTests::undoOnlyWritesTheFileItSaved_data()
{
    QTest::addColumn<QString>("change");
    // Nothing (Undo writes), another photo put at its path (a sync client, say), another file with
    // the very same bytes and modification time, and the saved file itself rewritten in place,
    // same size, its modification time put back
    QTest::newRow("unchanged") << QStringLiteral("none");
    QTest::newRow("another photo") << QStringLiteral("other");
    QTest::newRow("same bytes, another file") << QStringLiteral("same bytes");
    QTest::newRow("rewritten in place") << QStringLiteral("in place");
}

void RotationFileTests::undoOnlyWritesTheFileItSaved()
{
    QFETCH(QString, change);
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("synced.jpg"), original);
    const SaveResult saved =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QVERIFY2(saved.isSaved(), qPrintable(saved.detail));
    QCOMPARE(saved.version, QVImageCore::getFileVersion(path));
    QVERIFY(saved.identity().matches(PhotoRotation::identityOf(path)));
    const QByteArray savedBytes = readFile(path);

    QByteArray there = savedBytes;
    if (change == QLatin1String("other")) {
        there = makePhoto(CFSTR("public.jpeg"), 3);
        const QString arriving = photo(QStringLiteral("arriving.jpg"), there);
        QVERIFY(::rename(QFile::encodeName(arriving).constData(),
                         QFile::encodeName(path).constData())
                == 0);
    } else if (change == QLatin1String("same bytes")) {
        QVERIFY(replaceWithSameBytes(path));
        QVERIFY(QVImageCore::getFileVersion(path) != saved.version);
    } else if (change == QLatin1String("in place")) {
        // Turned another way by another program, in the same file, the same size, and its
        // modification time put back: only its change time tells
        int previous = 0;
        int now = 0;
        QString error;
        bool unsupported = false;
        there = QVCocoaFunctions::reorientImageData(savedBytes, 0, 3, &previous, &now, &error,
                                                    &unsupported);
        QCOMPARE(there.size(), savedBytes.size());
        QVERIFY(rewriteInPlace(path, there));
        QCOMPARE(QVImageCore::getFileVersion(path), saved.version);
    }

    const SaveResult undone =
            QVCocoaFunctions::saveOrientation(path, saved.identity(), 0, saved.previousOrientation);
    if (change == QLatin1String("none")) {
        QVERIFY2(undone.isSaved(), qPrintable(undone.detail));
        QCOMPARE(readWithImageIO(readFile(path)).orientation, 1);
        return;
    }
    QCOMPARE(undone.status, Status::Changed);
    QVERIFY(readFile(path) == there);
}

void RotationFileTests::somethingElseRightAfterTheSwapGetsNoUndo_data()
{
    QTest::addColumn<QString>("change");
    // The moment after the turned copy took the path: another photo arrives there, another file
    // with the same bytes does, or the copy itself is rewritten in place
    QTest::newRow("another photo") << QStringLiteral("other");
    QTest::newRow("same bytes, another file") << QStringLiteral("same bytes");
    QTest::newRow("rewritten in place") << QStringLiteral("in place");
}

void RotationFileTests::somethingElseRightAfterTheSwapGetsNoUndo()
{
    // What is there is left alone (another file's creation date too), the save gives no identity
    // an Undo could write to, and an Undo with it writes nothing
    QFETCH(QString, change);
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = photo(QStringLiteral("swapped.jpg"), original);
    const QByteArray other = makePhoto(CFSTR("public.jpeg"), 3);
    const QString arriving = photo(QStringLiteral("right-after.jpg"), other);
    const FileTimes arrivingTimes = timesOf(arriving);
    QByteArray there;
    QVCocoaFunctions::setAfterReplaceForTests([&](const QString &file) {
        if (change == QLatin1String("other")) {
            ::rename(QFile::encodeName(arriving).constData(), QFile::encodeName(file).constData());
            there = other;
        } else if (change == QLatin1String("same bytes")) {
            there = readFile(file);
            replaceWithSameBytes(file);
        } else {
            int previous = 0;
            int now = 0;
            QString error;
            bool unsupported = false;
            there = QVCocoaFunctions::reorientImageData(readFile(file), 0, 3, &previous, &now,
                                                        &error, &unsupported);
            rewriteInPlace(file, there);
        }
    });

    const SaveResult saved =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(saved.status, Status::Saved);
    QVERIFY(saved.version.size < 0);
    QVERIFY(!saved.identity().matches(PhotoRotation::identityOf(path)));
    QVERIFY(readFile(path) == there);
    if (change == QLatin1String("other"))
        QVERIFY(timesOf(path).created == arrivingTimes.created);

    QVCocoaFunctions::setAfterReplaceForTests({});
    const SaveResult undone =
            QVCocoaFunctions::saveOrientation(path, saved.identity(), 0, saved.previousOrientation);
    QCOMPARE(undone.status, Status::Changed);
    QVERIFY(readFile(path) == there);
    QFile::remove(arriving);
}

void RotationFileTests::pipeInItsPlaceDoesntHoldTheSave()
{
    // A named pipe put at the photo's path, before the swap or right after it: the save notices
    // it at once instead of waiting for a writer to the pipe
    for (const bool afterSwap : { false, true }) {
        const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
        const QString path = photo(QStringLiteral("piped.jpg"), original);
        const auto pipeThere = [](const QString &file) {
            const QByteArray nativeFile = QFile::encodeName(file);
            return ::unlink(nativeFile.constData()) == 0
                    && ::mkfifo(nativeFile.constData(), 0600) == 0;
        };
        if (afterSwap) {
            QVCocoaFunctions::setAfterReplaceForTests(
                    [&](const QString &file) { pipeThere(file); });
        } else {
            QVCocoaFunctions::setBeforeReplaceForTests(
                    [&](const QString &file, const QString &) { return pipeThere(file); });
        }
        const QVImageCore::FileVersion version = QVImageCore::getFileVersion(path);
        QFuture<SaveResult> save = QtConcurrent::run([path, version]() {
            return QVCocoaFunctions::saveOrientation(path, version, 1, 0);
        });
        QVERIFY(QTest::qWaitFor([&save]() { return save.isFinished(); }, 10000));
        const SaveResult result = save.result();
        if (afterSwap) {
            QCOMPARE(result.status, Status::Saved);
            QVERIFY(result.version.size < 0);
        } else {
            QCOMPARE(result.status, Status::Changed);
        }
        QVCocoaFunctions::setBeforeReplaceForTests({});
        QVCocoaFunctions::setAfterReplaceForTests({});
        QVERIFY(QFile::remove(path));
    }
}

void RotationFileTests::refusedReplaceRemovesTheCopyLater()
{
    // The folder stops taking changes after the copy is written: the system refuses the replace,
    // the photo stays byte for byte, and the copy, which can't be removed then either, goes as
    // soon as it can
    const QString folder = dir.filePath(QStringLiteral("refused"));
    QVERIFY(QDir().mkpath(folder));
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = QDir(folder).filePath(QStringLiteral("photo.jpg"));
    QVERIFY(writeFile(path, original));
    const QByteArray nativeFolder = QFile::encodeName(folder);
    const auto restore =
            qScopeGuard([&nativeFolder]() { ::chmod(nativeFolder.constData(), 0755); });
    QVCocoaFunctions::setBeforeReplaceForTests([&nativeFolder](const QString &, const QString &) {
        return ::chmod(nativeFolder.constData(), 0555) == 0;
    });

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QCOMPARE(result.status, Status::Failed);
    QVERIFY2(result.detail.contains(QLatin1String("Couldn't replace")), qPrintable(result.detail));
    QVERIFY(readFile(path) == original);
    QCOMPARE(copiesIn(folder).size(), 1);
    QCOMPARE(PhotoRotation::retryRemovingCopies(), 1);

    // A try while the folder can't even be looked into doesn't forget it
    QCOMPARE(::chmod(nativeFolder.constData(), 0000), 0);
    QCOMPARE(PhotoRotation::retryRemovingCopies(), 1);
    QCOMPARE(::chmod(nativeFolder.constData(), 0555), 0);
    QCOMPARE(copiesIn(folder).size(), 1);

    // Writable again: the next try removes it, and only it
    QCOMPARE(::chmod(nativeFolder.constData(), 0755), 0);
    QCOMPARE(PhotoRotation::retryRemovingCopies(), 0);
    QVERIFY(!PhotoRotation::hasCopiesToRemove());
    QCOMPARE(copiesIn(folder), QStringList());
    QVERIFY(readFile(path) == original);
}

void RotationFileTests::unsearchableFolderKeepsTheCopyToRemove()
{
    // The folder can't be looked into at all when the save would remove its copy: the copy can't
    // be told or removed then, so it waits for a later try rather than being forgotten
    const QString folder = dir.filePath(QStringLiteral("unsearchable"));
    QVERIFY(QDir().mkpath(folder));
    const QByteArray original = makePhoto(CFSTR("public.jpeg"), 1);
    const QString path = QDir(folder).filePath(QStringLiteral("photo.jpg"));
    QVERIFY(writeFile(path, original));
    const QByteArray nativeFolder = QFile::encodeName(folder);
    const auto restore =
            qScopeGuard([&nativeFolder]() { ::chmod(nativeFolder.constData(), 0755); });
    QVCocoaFunctions::setBeforeReplaceForTests([&nativeFolder](const QString &, const QString &) {
        return ::chmod(nativeFolder.constData(), 0000) == 0;
    });

    const SaveResult result =
            QVCocoaFunctions::saveOrientation(path, QVImageCore::getFileVersion(path), 1, 0);
    QVERIFY(!result.isSaved());
    QVERIFY(PhotoRotation::hasCopiesToRemove());

    QCOMPARE(::chmod(nativeFolder.constData(), 0755), 0);
    QCOMPARE(copiesIn(folder).size(), 1);
    QCOMPARE(PhotoRotation::retryRemovingCopies(), 0);
    QCOMPARE(copiesIn(folder), QStringList());
    QVERIFY(readFile(path) == original);
}

void RotationFileTests::onlyItsOwnCopiesAreRemoved()
{
    // Files that look like Bom's copies but that this run didn't make stay, whatever their age or
    // their neighbours: the review's three (an exact name beside its photo, one with a newline at
    // its end, one beside a file that only shares the start of its name), and one of Bom's names
    // whose file was put there by something else after Bom's copy went
    const QString folder = dir.filePath(QStringLiteral("lookalikes"));
    QVERIFY(QDir().mkpath(folder));
    const QByteArray photoBytes = makePhoto(CFSTR("public.jpeg"), 1);
    QVERIFY(writeFile(QDir(folder).filePath(QStringLiteral("photo.jpg")), photoBytes));
    const QString longName = QString(40, QLatin1Char('a'));
    QVERIFY(writeFile(QDir(folder).filePath(longName + QStringLiteral("-unrelated.txt")), "text"));
    const QStringList lookalikes = { QStringLiteral(".photo.jpg.bom-rotate-user01"),
                                     QStringLiteral(".photo.jpg.bom-rotate-user02\n"),
                                     QLatin1Char('.') + longName
                                             + QStringLiteral(".bom-rotate-Ab12Cd") };
    for (const QString &name : lookalikes) {
        const QString file = QDir(folder).filePath(name);
        QVERIFY(writeFile(file, "the person's own"));
        ageFile(file);
    }

    // A copy of this run's, which another file replaced (same name, another inode) before it
    // could be removed: that file stays too
    const QString claimed = QDir(folder).filePath(QStringLiteral(".photo.jpg.bom-rotate-Zz9Zz9"));
    QVERIFY(writeFile(claimed, "staged"));
    struct stat st;
    QCOMPARE(::lstat(QFile::encodeName(claimed).constData(), &st), 0);
    QVERIFY(QFile::remove(claimed));
    QVERIFY(writeFile(claimed, "someone else's"));
    PhotoRotation::removeOwnCopy(claimed, quint64(st.st_ino), quint64(st.st_dev));
    PhotoRotation::retryRemovingCopies();

    // A save in that folder, which tries this run's leftovers again
    const QString photoPath = QDir(folder).filePath(QStringLiteral("photo.jpg"));
    const SaveResult saved = QVCocoaFunctions::saveOrientation(
            photoPath, QVImageCore::getFileVersion(photoPath), 1, 0);
    QVERIFY2(saved.isSaved(), qPrintable(saved.detail));

    for (const QString &name : lookalikes)
        QCOMPARE(readFile(QDir(folder).filePath(name)), QByteArray("the person's own"));
    QCOMPARE(readFile(claimed), QByteArray("someone else's"));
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

    // Run by endingBeforeTheReplaceLeavesTheFile: turn that file and end the process just before
    // the turned copy would take its place, as a crash would
    const QString endBeforeReplace = qEnvironmentVariable("BOM_ROTATION_END_BEFORE_REPLACE");
    if (!endBeforeReplace.isEmpty()) {
        QVCocoaFunctions::setBeforeReplaceForTests(
                [](const QString &, const QString &) -> bool { ::_exit(3); });
        QVCocoaFunctions::saveOrientation(endBeforeReplace,
                                          QVImageCore::getFileVersion(endBeforeReplace), 1, 0);
        return 4;
    }

    RotationFileTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_rotationfiletests.moc"
