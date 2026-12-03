#include "qvcocoafunctions.h"

#include <QFile>
#include <QScopeGuard>

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#import <CoreFoundation/CoreFoundation.h>
#import <ImageIO/ImageIO.h>

// Turning a photo in its file (spec §6.13): ImageIO copies it with another orientation and nothing
// else changed, and the file takes the bytes that differ. Apart from qvcocoafunctions.mm, which
// works with windows, so a test without windows can link it.

namespace {

using SaveResult = PhotoRotation::SaveResult;

// Kinds of file whose orientation ImageIO changes without touching their pixels, and which Bom's
// image readers then show turned. Checked on macOS 26.7 with Qt 6.8.3 (the release, with
// kimageformats' HEIF) and 6.12: JPEG and TIFF change their Orientation tag, HEIC/HEIF their
// rotation and mirror properties. PNG keeps it in an eXIf chunk that Qt's PNG reader ignores, so
// Bom would show it as before; ImageIO can't do it for GIF, WebP or AVIF.
bool isTurnableType(CFStringRef type)
{
    if (!type)
        return false;
    for (const CFStringRef turnable : { CFSTR("public.jpeg"), CFSTR("public.heic"),
                                        CFSTR("public.heif"), CFSTR("public.tiff") }) {
        if (CFStringCompare(type, turnable, 0) == kCFCompareEqualTo)
            return true;
    }
    return false;
}

// The orientation of the source's first image: 1 when it says none
int orientationOf(CGImageSourceRef source)
{
    int orientation = 1;
    CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr);
    if (properties) {
        const void *value = CFDictionaryGetValue(properties, kCGImagePropertyOrientation);
        if (value && CFGetTypeID(value) == CFNumberGetTypeID())
            CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberIntType, &orientation);
        CFRelease(properties);
    }
    return PhotoRotation::isOrientation(orientation) ? orientation : 1;
}

QString describe(CFErrorRef error)
{
    if (!error)
        return QStringLiteral("no reason given");
    CFStringRef description = CFErrorCopyDescription(error);
    const QString text = description ? QString::fromCFString(description) : QString();
    if (description)
        CFRelease(description);
    return text;
}

// Reads length bytes at offset; false when the file ends before or reading fails
bool readAt(int fd, char *data, qint64 length, qint64 offset)
{
    while (length > 0) {
        const ssize_t got = ::pread(fd, data, size_t(length), off_t(offset));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        data += got;
        length -= got;
        offset += got;
    }
    return true;
}

bool writeAt(int fd, const char *data, qint64 length, qint64 offset)
{
    while (length > 0) {
        const ssize_t put = ::pwrite(fd, data, size_t(length), off_t(offset));
        if (put < 0 && errno == EINTR)
            continue;
        if (put <= 0)
            return false;
        data += put;
        length -= put;
        offset += put;
    }
    return true;
}

QString errorText(int error)
{
    return QString::fromLocal8Bit(std::strerror(error));
}

} // namespace

QByteArray QVCocoaFunctions::reorientImageData(const QByteArray &data, int quarterTurns,
                                               int orientation, int *previous, int *now,
                                               QString *error, bool *unsupported)
{
    *previous = 0;
    *now = 0;
    *unsupported = false;

    CFDataRef sourceData = data.toRawCFData();
    CGImageSourceRef source = CGImageSourceCreateWithData(sourceData, nullptr);
    CFRelease(sourceData);
    if (!source) {
        *error = QStringLiteral("ImageIO can't read it");
        *unsupported = true;
        return {};
    }
    const auto releaseSource = qScopeGuard([source]() { CFRelease(source); });

    CFStringRef type = CGImageSourceGetType(source);
    if (!isTurnableType(type)) {
        *error = QStringLiteral("Not a kind of file whose orientation can be changed: %1")
                         .arg(type ? QString::fromCFString(type) : QStringLiteral("unknown"));
        *unsupported = true;
        return {};
    }
    // Several images (a multi-page TIFF, an image sequence): which one turns is unclear
    if (CGImageSourceGetCount(source) != 1
        || CGImageSourceGetStatus(source) != kCGImageStatusComplete) {
        *error = QStringLiteral("Not one complete image");
        *unsupported = true;
        return {};
    }

    const int before = orientationOf(source);
    const int target = PhotoRotation::isOrientation(orientation)
            ? orientation
            : PhotoRotation::turned(before, quarterTurns);
    *previous = before;
    if (target == before) {
        *now = before;
        return data;
    }

    CFMutableDataRef copied = CFDataCreateMutable(kCFAllocatorDefault, 0);
    const auto releaseCopied = qScopeGuard([copied]() { CFRelease(copied); });
    CGImageDestinationRef destination = CGImageDestinationCreateWithData(copied, type, 1, nullptr);
    if (!destination) {
        *error = QStringLiteral("ImageIO can't write it");
        return {};
    }
    CFNumberRef targetNumber = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &target);
    const void *keys[] = { kCGImageDestinationOrientation };
    const void *values[] = { targetNumber };
    CFDictionaryRef options =
            CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                               &kCFTypeDictionaryValueCallBacks);
    CFRelease(targetNumber);
    CFErrorRef copyError = nullptr;
    // The copy is written when this returns: CGImageDestinationFinalize isn't called after it
    const bool didCopy =
            CGImageDestinationCopyImageSource(destination, source, options, &copyError);
    CFRelease(options);
    CFRelease(destination);
    if (!didCopy) {
        *error = QStringLiteral("ImageIO didn't copy it: %1").arg(describe(copyError));
        if (copyError)
            CFRelease(copyError);
        return {};
    }

    const QByteArray result(reinterpret_cast<const char *>(CFDataGetBytePtr(copied)),
                            CFDataGetLength(copied));

    // Read back: the same kind of file, one image, the orientation asked for
    CFDataRef resultData = result.toRawCFData();
    CGImageSourceRef check = CGImageSourceCreateWithData(resultData, nullptr);
    CFRelease(resultData);
    if (!check) {
        *error = QStringLiteral("The copy can't be read");
        return {};
    }
    const CFStringRef checkType = CGImageSourceGetType(check);
    const bool sameType = checkType && CFStringCompare(checkType, type, 0) == kCFCompareEqualTo;
    const bool oneImage = CGImageSourceGetCount(check) == 1;
    const int readBack = orientationOf(check);
    CFRelease(check);
    if (!sameType || !oneImage || readBack != target) {
        *error = QStringLiteral("The copy reads back with orientation %1, not %2")
                         .arg(readBack)
                         .arg(target);
        return {};
    }

    *now = target;
    return result;
}

PhotoRotation::SaveResult
QVCocoaFunctions::saveOrientation(const QString &path, const QVImageCore::FileVersion &expected,
                                  int quarterTurns, int orientation)
{
    SaveResult result;
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        const int openError = errno;
        if (openError == ENOENT || openError == ENOTDIR)
            result.status = SaveResult::Status::Changed;
        else if (openError == EACCES || openError == EPERM || openError == EROFS)
            result.status = SaveResult::Status::ReadOnly;
        result.detail = errorText(openError);
        return result;
    }
    const auto closeFile = qScopeGuard([fd]() { ::close(fd); });

    struct stat before;
    if (::fstat(fd, &before) != 0) {
        result.detail = errorText(errno);
        return result;
    }
    // The file shown, as it was when its pixels were read or this saver last wrote it
    const QVImageCore::FileVersion version = QVImageCore::getOpenFileVersion(fd);
    if (version != expected) {
        result.status = SaveResult::Status::Changed;
        result.detail = QStringLiteral("Not the version shown any more");
        return result;
    }

    // Photos are far smaller; this is what Qt 5's byte arrays hold
    constexpr qint64 maxSize = 1024 * 1024 * 1024;
    if (before.st_size > maxSize) {
        result.status = SaveResult::Status::Unsupported;
        result.detail = QStringLiteral("Too large");
        return result;
    }
    QByteArray original(static_cast<int>(before.st_size), Qt::Uninitialized);
    if (!readAt(fd, original.data(), original.size(), 0)) {
        result.detail = QStringLiteral("Couldn't read it: %1").arg(errorText(errno));
        return result;
    }

    int previous = 0;
    int now = 0;
    bool unsupported = false;
    QString error;
    const QByteArray changed = reorientImageData(original, quarterTurns, orientation, &previous,
                                                 &now, &error, &unsupported);
    result.previousOrientation = previous;
    if (changed.isEmpty()) {
        if (unsupported)
            result.status = SaveResult::Status::Unsupported;
        result.detail = error;
        return result;
    }
    if (changed == original) {
        // Already turned so: nothing to write
        result.status = SaveResult::Status::Saved;
        result.orientation = now;
        result.version = version;
        return result;
    }
    // Bom itself must show it turned, or the next time the photo shows it would look as before
    if (!PhotoRotation::readerShows(changed, original, now, previous)) {
        result.status = SaveResult::Status::Unsupported;
        result.detail = QStringLiteral("Bom's image reader wouldn't show it turned");
        return result;
    }

    // Only the bytes that change: for a JPEG that is the Orientation tag, so the rest of the file
    // isn't written at all (and a reader at the same moment sees one version or the other). When
    // the size changes, everything from the first change on.
    const char *originalBytes = original.constData();
    const char *changedBytes = changed.constData();
    const qint64 originalSize = original.size();
    const qint64 changedSize = changed.size();
    qint64 first = 0;
    while (first < qMin(originalSize, changedSize) && originalBytes[first] == changedBytes[first])
        ++first;
    qint64 end = changedSize;
    if (changedSize == originalSize) {
        while (end > first && originalBytes[end - 1] == changedBytes[end - 1])
            --end;
    }

    const struct timespec times[2] = { before.st_atimespec, before.st_mtimespec };
    const auto putBack = [&](const QString &why) {
        // The original bytes from the first change to its end, its size and its times
        const bool restored = writeAt(fd, originalBytes + first, originalSize - first, first)
                && ::ftruncate(fd, off_t(originalSize)) == 0 && ::futimens(fd, times) == 0;
        result.status = SaveResult::Status::Failed;
        result.detail = restored ? why : why + QStringLiteral("; putting it back failed too");
        return result;
    };

    if (!writeAt(fd, changedBytes + first, end - first, first))
        return putBack(QStringLiteral("Couldn't write it: %1").arg(errorText(errno)));
    if (changedSize < originalSize && ::ftruncate(fd, off_t(changedSize)) != 0)
        return putBack(QStringLiteral("Couldn't shorten it: %1").arg(errorText(errno)));
    if (::fsync(fd) != 0)
        return putBack(QStringLiteral("Couldn't save it: %1").arg(errorText(errno)));

    // What the file holds now is what was checked
    struct stat after;
    QByteArray written(static_cast<int>(changedSize), Qt::Uninitialized);
    if (::fstat(fd, &after) != 0 || after.st_size != changedSize
        || !readAt(fd, written.data(), changedSize, 0) || written != changed)
        return putBack(QStringLiteral("It didn't read back as written"));

    // Its modification time as it was, so sorting by date leaves it where it was (and the time
    // it was last opened too, which reading it moved)
    if (::futimens(fd, times) != 0)
        result.detail = QStringLiteral("Its times stay changed: %1").arg(errorText(errno));

    result.status = SaveResult::Status::Saved;
    result.orientation = now;
    result.version = QVImageCore::getOpenFileVersion(fd);
    return result;
}
