#include "photorotation.h"

#include <QBuffer>
#include <QFile>
#include <QImageReader>
#include <QMutex>

#include <cerrno>

#ifdef Q_OS_UNIX
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace {

// Copies this run made that couldn't be removed yet, waiting to be tried again
struct CopyToRemove
{
    QString path;
    quint64 inode;
    quint64 device;
};
QMutex copiesToRemoveMutex;
QList<CopyToRemove> copiesToRemove;

enum class Removal {
    // Removed now
    Done,
    // Nothing there any more, or positively another file there now: not Bom's to remove
    NotOurs,
    // Couldn't be told or removed now (its folder not searchable or writable, say): try again
    Later
};

Removal tryRemoving(const CopyToRemove &copy)
{
#ifdef Q_OS_UNIX
    const QByteArray path = QFile::encodeName(copy.path);
    struct stat st;
    if (::lstat(path.constData(), &st) != 0)
        return errno == ENOENT || errno == ENOTDIR ? Removal::NotOurs : Removal::Later;
    if (!S_ISREG(st.st_mode) || quint64(st.st_ino) != copy.inode
        || quint64(st.st_dev) != copy.device)
        return Removal::NotOurs;
    if (::unlink(path.constData()) == 0)
        return Removal::Done;
    return errno == ENOENT ? Removal::NotOurs : Removal::Later;
#else
    Q_UNUSED(copy)
    return Removal::NotOurs;
#endif
}

// By quarter turns clockwise, unmirrored and mirrored (mirrored left to right first)
constexpr int plainOrientations[4] = { 1, 6, 3, 8 };
constexpr int mirroredOrientations[4] = { 2, 7, 4, 5 };

int normalizedTurns(int quarterTurns)
{
    return (quarterTurns % 4 + 4) % 4;
}

// The photo's size as the reader shows it: the size it reads, turned a quarter where the reader
// turns it by its transformation; invalid when it can't tell
QSize shownSize(QImageReader &reader)
{
    QSize size = reader.size();
    if (reader.supportsOption(QImageIOHandler::ImageTransformation)
        && reader.transformation().testFlag(QImageIOHandler::TransformationRotate90))
        size.transpose();
    return size;
}

} // namespace

bool PhotoRotation::isOrientation(int orientation)
{
    return orientation >= 1 && orientation <= 8;
}

int PhotoRotation::quarterTurns(int orientation)
{
    for (int turns = 0; turns < 4; ++turns) {
        if (plainOrientations[turns] == orientation || mirroredOrientations[turns] == orientation)
            return turns;
    }
    return 0;
}

bool PhotoRotation::isMirrored(int orientation)
{
    for (const int mirrored : mirroredOrientations) {
        if (mirrored == orientation)
            return true;
    }
    return false;
}

int PhotoRotation::orientation(int quarterTurns, bool mirrored)
{
    const int turns = normalizedTurns(quarterTurns);
    return mirrored ? mirroredOrientations[turns] : plainOrientations[turns];
}

int PhotoRotation::turned(int orientation, int quarterTurns)
{
    if (!isOrientation(orientation))
        orientation = 1;
    // Turning what shows: after the mirror and the file's own turn, so the turns add up
    return PhotoRotation::orientation(PhotoRotation::quarterTurns(orientation) + quarterTurns,
                                      isMirrored(orientation));
}

int PhotoRotation::turnsBetween(int from, int to)
{
    if (!isOrientation(from) || !isOrientation(to) || isMirrored(from) != isMirrored(to))
        return -1;
    return normalizedTurns(quarterTurns(to) - quarterTurns(from));
}

QImageIOHandler::Transformations PhotoRotation::transformation(int orientation)
{
    // As Qt reads EXIF orientations (qt_exifOrientationToTransformation)
    switch (orientation) {
    case 2:
        return QImageIOHandler::TransformationMirror;
    case 3:
        return QImageIOHandler::TransformationRotate180;
    case 4:
        return QImageIOHandler::TransformationFlip;
    case 5:
        return QImageIOHandler::TransformationFlipAndRotate90;
    case 6:
        return QImageIOHandler::TransformationRotate90;
    case 7:
        return QImageIOHandler::TransformationMirrorAndRotate90;
    case 8:
        return QImageIOHandler::TransformationRotate270;
    default:
        return QImageIOHandler::TransformationNone;
    }
}

bool PhotoRotation::readerShows(const QByteArray &data, const QByteArray &original, int orientation,
                                int originalOrientation)
{
    QByteArray dataCopy = data;
    QBuffer buffer(&dataCopy);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    if (!reader.canRead())
        return false;
    if (reader.supportsOption(QImageIOHandler::ImageTransformation))
        return reader.transformation() == transformation(orientation);

    // A reader that turns the pixels itself: by its size, for a quarter turn either way
    const int turns = turnsBetween(originalOrientation, orientation);
    if (turns < 0)
        return false;
    QByteArray originalCopy = original;
    QBuffer originalBuffer(&originalCopy);
    originalBuffer.open(QIODevice::ReadOnly);
    QImageReader originalReader(&originalBuffer);
    originalReader.setAutoTransform(true);
    const QSize before = shownSize(originalReader);
    const QSize after = shownSize(reader);
    if (!before.isValid() || !after.isValid())
        return false;
    return after == (turns % 2 ? before.transposed() : before);
}

QString PhotoRotation::copyNamePrefix(const QString &photoFileName)
{
    return QLatin1Char('.') + photoFileName.left(40);
}

void PhotoRotation::removeOwnCopy(const QString &path, quint64 inode, quint64 device)
{
    const CopyToRemove copy = { path, inode, device };
    if (tryRemoving(copy) != Removal::Later)
        return;
    QMutexLocker locker(&copiesToRemoveMutex);
    copiesToRemove.append(copy);
}

int PhotoRotation::retryRemovingCopies()
{
    QMutexLocker locker(&copiesToRemoveMutex);
    for (int i = copiesToRemove.size() - 1; i >= 0; --i) {
        if (tryRemoving(copiesToRemove.at(i)) != Removal::Later)
            copiesToRemove.removeAt(i);
    }
    return copiesToRemove.size();
}

bool PhotoRotation::hasCopiesToRemove()
{
    QMutexLocker locker(&copiesToRemoveMutex);
    return !copiesToRemove.isEmpty();
}

bool PhotoRotation::FileIdentity::matches(const FileIdentity &actual) const
{
    return version == actual.version && (changeTime < 0 || changeTime == actual.changeTime);
}

PhotoRotation::FileIdentity PhotoRotation::identityOf(const QString &path)
{
    FileIdentity identity;
#ifdef Q_OS_UNIX
    struct stat st;
    if (::stat(QFile::encodeName(path).constData(), &st) != 0)
        return identity;
    identity.version = QVImageCore::versionOfStatus(st);
#  ifdef Q_OS_DARWIN
    const struct timespec &changed = st.st_ctimespec;
#  else
    const struct timespec &changed = st.st_ctim;
#  endif
    identity.changeTime = qint64(changed.tv_sec) * 1000000000 + changed.tv_nsec;
#else
    // No change time to ask for (and nothing saved turned here)
    identity.version = QVImageCore::getFileVersion(path);
    identity.changeTime = 0;
#endif
    return identity;
}

int PhotoRotation::SaveResult::turns() const
{
    if (!isSaved())
        return 0;
    const int turns = turnsBetween(previousOrientation, orientation);
    return turns < 0 ? 0 : turns;
}
