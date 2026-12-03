#include "qvcocoafunctions.h"

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSize>

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/attr.h>
#include <sys/stat.h>
#include <unistd.h>

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

// Turning a photo in its file (spec §6.13): ImageIO copies it with another orientation and nothing
// else changed, into a new file beside it that then takes its place. Apart from
// qvcocoafunctions.mm, which works with windows, so a test without windows can link it. Not ARC.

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

// What ImageIO reads of a photo's bytes: its kind, how many images, the first one's orientation
// and its size in pixels as stored
struct ImageFacts
{
    bool readable = false;
    QString type;
    int count = 0;
    int orientation = 0;
    QSize pixelSize;

    bool sameImageAs(const ImageFacts &other) const
    {
        return readable && other.readable && type == other.type && count == other.count
                && pixelSize == other.pixelSize;
    }
};

ImageFacts factsOf(const QByteArray &data)
{
    ImageFacts facts;
    CFDataRef cfData = data.toRawCFData();
    CGImageSourceRef source = CGImageSourceCreateWithData(cfData, nullptr);
    CFRelease(cfData);
    if (!source)
        return facts;
    if (CFStringRef type = CGImageSourceGetType(source))
        facts.type = QString::fromCFString(type);
    facts.count = int(CGImageSourceGetCount(source));
    facts.orientation = orientationOf(source);
    if (CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr)) {
        int width = 0;
        int height = 0;
        const auto number = [properties](CFStringRef key, int *value) {
            const void *item = CFDictionaryGetValue(properties, key);
            return item && CFGetTypeID(item) == CFNumberGetTypeID()
                    && CFNumberGetValue(static_cast<CFNumberRef>(item), kCFNumberIntType, value);
        };
        if (number(kCGImagePropertyPixelWidth, &width)
            && number(kCGImagePropertyPixelHeight, &height))
            facts.pixelSize = QSize(width, height);
        CFRelease(properties);
    }
    CFRelease(source);
    facts.readable = !facts.type.isEmpty() && facts.count > 0 && facts.pixelSize.isValid();
    return facts;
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

// Reads length bytes from the start; false when the file ends before or reading fails
bool readAll(int fd, char *data, qint64 length)
{
    qint64 offset = 0;
    while (offset < length) {
        const ssize_t got = ::pread(fd, data + offset, size_t(length - offset), off_t(offset));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        offset += got;
    }
    return true;
}

bool writeAll(int fd, const char *data, qint64 length)
{
    qint64 offset = 0;
    while (offset < length) {
        const ssize_t put = ::write(fd, data + offset, size_t(length - offset));
        if (put < 0 && errno == EINTR)
            continue;
        if (put <= 0)
            return false;
        offset += put;
    }
    return true;
}

QString errorText(int error)
{
    return QString::fromLocal8Bit(std::strerror(error));
}

// The version of the regular file at path, never through a link there (unknown for a link)
QVImageCore::FileVersion versionNotFollowing(const QString &path)
{
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return {};
    const QVImageCore::FileVersion version = QVImageCore::getOpenFileVersion(fd);
    ::close(fd);
    return version;
}

// Whether a regular file is at path, which one, and whether it is (inode, device)
bool fileAt(const QString &path, quint64 inode, quint64 device)
{
    struct stat st;
    return ::lstat(QFile::encodeName(path).constData(), &st) == 0 && S_ISREG(st.st_mode)
            && quint64(st.st_ino) == inode && quint64(st.st_dev) == device;
}

// Removes Bom's staged copy at path if it is still that file; when it can't (its folder no longer
// writable, say), it is removed later (PhotoRotation::retryRemovingCopies)
void removeStagedCopy(const QByteArray &path, quint64 inode, quint64 device)
{
    const QString name = QFile::decodeName(path);
    if (!fileAt(name, inode, device))
        return;
    if (::unlink(path.constData()) != 0)
        PhotoRotation::rememberCopyToRemove(name, inode, device);
}

#ifdef QV_BUILDING_TESTS
QVCocoaFunctions::BeforeReplace &beforeReplaceForTests()
{
    static QVCocoaFunctions::BeforeReplace beforeReplace;
    return beforeReplace;
}

QVCocoaFunctions::AfterReplace &afterReplaceForTests()
{
    static QVCocoaFunctions::AfterReplace afterReplace;
    return afterReplace;
}
#endif

} // namespace

#ifdef QV_BUILDING_TESTS
void QVCocoaFunctions::setBeforeReplaceForTests(BeforeReplace beforeReplace)
{
    beforeReplaceForTests() = std::move(beforeReplace);
}

void QVCocoaFunctions::setAfterReplaceForTests(AfterReplace afterReplace)
{
    afterReplaceForTests() = std::move(afterReplace);
}
#endif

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

    // Read back: the same kind of file and image, the orientation asked for
    const ImageFacts was = factsOf(data);
    const ImageFacts is = factsOf(result);
    if (!is.sameImageAs(was) || is.count != 1 || is.orientation != target) {
        *error = QStringLiteral("The copy reads back as another image, or with orientation %1, "
                                "not %2")
                         .arg(is.orientation)
                         .arg(target);
        return {};
    }

    *now = target;
    return result;
}

PhotoRotation::SaveResult
QVCocoaFunctions::saveOrientation(const QString &shownPath,
                                  const QVImageCore::FileVersion &expected, int quarterTurns,
                                  int orientation)
{
    SaveResult result;
    // Copies earlier saves couldn't remove get another try
    PhotoRotation::retryRemovingCopies();

    // A photo opened through a symbolic link turns where it is: replacing the link itself would
    // leave the photo as it was. The link is followed once, here; just before the turned copy
    // takes the file's place, the link must still lead to the same file.
    const QFileInfo shownInfo(shownPath);
    const bool throughLink = shownInfo.isSymLink();
    const QString path = throughLink ? shownInfo.canonicalFilePath() : shownPath;
    if (path.isEmpty()) {
        result.status = SaveResult::Status::Changed;
        result.detail = QStringLiteral("The link leads nowhere");
        return result;
    }
    const QByteArray nativePath = QFile::encodeName(path);
    // The file itself, never through a link at its place
    const int fd = ::open(nativePath.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        const int openError = errno;
        if (openError == ENOENT || openError == ENOTDIR || openError == ELOOP)
            result.status = SaveResult::Status::Changed;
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
    // Only a file the person may change: not one that is read-only, locked in Finder, or on a
    // read-only volume (replacing it would only need its folder to be writable)
    if ((before.st_flags & (UF_IMMUTABLE | SF_IMMUTABLE | UF_APPEND | SF_APPEND))
        || ::access(nativePath.constData(), W_OK) != 0) {
        result.status = SaveResult::Status::ReadOnly;
        result.detail = QStringLiteral("Not writable");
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
    if (!readAll(fd, original.data(), original.size())) {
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

    // The turned copy in a new file beside it, hidden, named after it; never over another file
    const QFileInfo info(path);
    QByteArray copyPath = QFile::encodeName(info.absolutePath() + QLatin1Char('/')
                                            + PhotoRotation::copyNamePrefix(info.fileName())
                                            + QStringLiteral(".bom-rotate-XXXXXX"));
    const int copyFd = ::mkstemp(copyPath.data());
    if (copyFd < 0) {
        const int createError = errno;
        // A folder the person can't change
        if (createError == EACCES || createError == EPERM || createError == EROFS)
            result.status = SaveResult::Status::ReadOnly;
        result.detail = QStringLiteral("Couldn't make the copy: %1").arg(errorText(createError));
        return result;
    }
    // Which file the copy is, to tell it from anything that later has its name or the file's
    struct stat staged;
    if (::fstat(copyFd, &staged) != 0) {
        ::close(copyFd);
        ::unlink(copyPath.constData());
        result.detail = QStringLiteral("Couldn't look at the copy");
        return result;
    }
    const quint64 stagedInode = quint64(staged.st_ino);
    const quint64 stagedDevice = quint64(staged.st_dev);
    // Removed on every way out while it is still the copy, unless a failed replace might have left
    // the original where it was; removed later when it can't be now
    bool keepCopy = false;
    const auto removeCopy = qScopeGuard([&]() {
        if (!keepCopy)
            removeStagedCopy(copyPath, stagedInode, stagedDevice);
    });
    const bool written =
            writeAll(copyFd, changed.constData(), changed.size()) && ::fsync(copyFd) == 0;
    const int writeError = errno;
    ::close(copyFd);
    if (!written) {
        result.detail = QStringLiteral("Couldn't write the copy: %1").arg(errorText(writeError));
        return result;
    }

    // The copy as it is on disk: the bytes checked, the same kind of file and image, turned so
    QFile copy(QFile::decodeName(copyPath));
    const QByteArray onDisk = copy.open(QIODevice::ReadOnly) ? copy.readAll() : QByteArray();
    copy.close();
    const ImageFacts copyFacts = factsOf(onDisk);
    if (onDisk != changed || !copyFacts.sameImageAs(factsOf(original))
        || copyFacts.orientation != now) {
        result.detail = QStringLiteral("The copy didn't read back as written");
        return result;
    }

#ifdef QV_BUILDING_TESTS
    if (const BeforeReplace &beforeReplace = beforeReplaceForTests()) {
        if (!beforeReplace(path, QFile::decodeName(copyPath))) {
            result.detail = QStringLiteral("Stopped before replacing it");
            return result;
        }
    }
#endif

    // Still the file read, by the way it was reached: the link (if it was one) still leads to it,
    // or the path shown is still no link; and the file is still a regular file of the version
    // read, not a link to one. Otherwise something else changed it meanwhile, and it stays so.
    const bool sameWay = throughLink
            ? QFileInfo(shownPath).isSymLink() && QFileInfo(shownPath).canonicalFilePath() == path
            : !QFileInfo(shownPath).isSymLink();
    if (!sameWay || versionNotFollowing(path) != version) {
        result.status = SaveResult::Status::Changed;
        result.detail = QStringLiteral("Changed while it was being turned");
        return result;
    }

    @autoreleasepool {
        NSURL *fileUrl = [NSURL fileURLWithPath:path.toNSString()];
        NSURL *copyUrl = [NSURL fileURLWithPath:QFile::decodeName(copyPath).toNSString()];
        NSURL *resultUrl = nil;
        NSError *replaceError = nil;
        // In one step, keeping the file's permissions, creation date, Finder tags and other
        // extended attributes; the copy is gone afterwards
        const bool replaced = [[NSFileManager defaultManager] replaceItemAtURL:fileUrl
                                                                 withItemAtURL:copyUrl
                                                                backupItemName:nil
                                                                       options:0
                                                              resultingItemURL:&resultUrl
                                                                         error:&replaceError];
        if (!replaced) {
            result.detail = QStringLiteral("Couldn't replace it: %1")
                                    .arg(QString::fromNSString(replaceError.localizedDescription));
            // The copy goes (now or later) only while the file is still there as it was: should a
            // failed replace ever leave the original elsewhere, nothing is removed and where it may
            // be is told
            if (versionNotFollowing(path) != version) {
                keepCopy = true;
                // Where Foundation says the original went, under this key (documented, but not
                // declared in the headers)
                const id originalAt = replaceError.userInfo[@"NSFileOriginalItemLocationKey"];
                const QString originalPath = [originalAt isKindOfClass:[NSURL class]]
                        ? QString::fromNSString(static_cast<NSURL *>(originalAt).path)
                        : QStringLiteral("(not told)");
                result.detail += QStringLiteral("; the file isn't where it was, nothing removed; "
                                                "the original may be at %1, the copy at %2")
                                         .arg(originalPath, QFile::decodeName(copyPath));
                qWarning().noquote() << "Rotating" << path << "-" << result.detail;
            }
            return result;
        }
    }

#ifdef QV_BUILDING_TESTS
    if (const AfterReplace &afterReplace = afterReplaceForTests())
        afterReplace(path);
#endif

    result.status = SaveResult::Status::Saved;
    result.orientation = now;
    // The file now there, if it is the one this save put there: the copy itself, or (where the
    // replace keeps the file and swaps its contents) the bytes checked. Only that file gets the
    // creation date back and gives the version an Undo may write to; another file that took its
    // place meanwhile is left alone, and no Undo can touch it (an unknown version matches none).
    const int savedFd = ::open(nativePath.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (savedFd < 0) {
        result.detail = QStringLiteral("Something else took its place");
        return result;
    }
    const auto closeSaved = qScopeGuard([savedFd]() { ::close(savedFd); });
    struct stat savedStat;
    bool isSaved = ::fstat(savedFd, &savedStat) == 0 && S_ISREG(savedStat.st_mode);
    if (isSaved
        && (quint64(savedStat.st_ino) != stagedInode
            || quint64(savedStat.st_dev) != stagedDevice)) {
        isSaved = savedStat.st_size == changed.size();
        if (isSaved) {
            QByteArray there(changed.size(), Qt::Uninitialized);
            isSaved = readAll(savedFd, there.data(), there.size()) && there == changed;
        }
    }
    if (!isSaved) {
        result.detail = QStringLiteral("Something else took its place");
        return result;
    }

    // Its creation date to the nanosecond (the replace keeps whole seconds), so sorting by it
    // leaves it where it was
    struct attrlist attributes = {};
    attributes.bitmapcount = ATTR_BIT_MAP_COUNT;
    attributes.commonattr = ATTR_CMN_CRTIME;
    struct timespec created = before.st_birthtimespec;
    if (::fsetattrlist(savedFd, &attributes, &created, sizeof(created), 0) != 0)
        result.detail =
                QStringLiteral("Its creation date couldn't be put back: %1").arg(errorText(errno));
    result.version = QVImageCore::getOpenFileVersion(savedFd);
    return result;
}
