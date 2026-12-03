#include "photorotation.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMutex>
#include <QRegularExpression>

#ifdef Q_OS_UNIX
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace {

// Copies a failed save couldn't remove, waiting to be tried again
struct CopyToRemove
{
    QString path;
    quint64 inode;
    quint64 device;
};
QMutex copiesToRemoveMutex;
QList<CopyToRemove> copiesToRemove;

#ifdef Q_OS_UNIX
// Whether path is a regular file (not followed if a link), and which
bool regularFileAt(const QString &path, quint64 *inode = nullptr, quint64 *device = nullptr)
{
    struct stat st;
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0 || !S_ISREG(st.st_mode))
        return false;
    if (inode)
        *inode = st.st_ino;
    if (device)
        *device = quint64(st.st_dev);
    return true;
}
#endif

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

bool PhotoRotation::isCopyName(const QString &fileName, QString *photoNameStart)
{
    static const QRegularExpression pattern(QStringLiteral("^\\.(.+)\\.bom-rotate-[A-Za-z0-9]{6}$"),
                                            QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = pattern.match(fileName);
    if (!match.hasMatch())
        return false;
    if (photoNameStart)
        *photoNameStart = match.captured(1);
    return true;
}

QStringList PhotoRotation::removeStaleCopies(const QString &folder, qint64 maxAgeSeconds)
{
    QStringList removed;
#ifdef Q_OS_UNIX
    const QDir dir(folder);
    const QStringList names =
            dir.entryList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    const QDateTime staleBefore = QDateTime::currentDateTimeUtc().addSecs(-maxAgeSeconds);
    for (const QString &name : names) {
        QString photoNameStart;
        if (!isCopyName(name, &photoNameStart))
            continue;
        const QString path = dir.filePath(name);
        const QFileInfo info(path);
        if (!regularFileAt(path) || info.lastModified().toUTC() > staleBefore)
            continue;
        // A photo it was made for is still there, so it isn't the only copy of one
        bool photoThere = false;
        for (const QString &other : names) {
            if (other != name && !isCopyName(other) && other.left(40) == photoNameStart
                && regularFileAt(dir.filePath(other))) {
                photoThere = true;
                break;
            }
        }
        if (photoThere && ::unlink(QFile::encodeName(path).constData()) == 0)
            removed.append(name);
    }
#else
    Q_UNUSED(folder)
    Q_UNUSED(maxAgeSeconds)
#endif
    return removed;
}

void PhotoRotation::rememberCopyToRemove(const QString &path, quint64 inode, quint64 device)
{
    QMutexLocker locker(&copiesToRemoveMutex);
    copiesToRemove.append({ path, inode, device });
}

int PhotoRotation::retryRemovingCopies()
{
    QMutexLocker locker(&copiesToRemoveMutex);
#ifdef Q_OS_UNIX
    for (int i = copiesToRemove.size() - 1; i >= 0; --i) {
        const CopyToRemove &copy = copiesToRemove.at(i);
        quint64 inode = 0;
        quint64 device = 0;
        // Gone, or another file now: nothing of Bom's to remove there any more
        const bool same = regularFileAt(copy.path, &inode, &device) && inode == copy.inode
                && device == copy.device;
        if (!same || ::unlink(QFile::encodeName(copy.path).constData()) == 0)
            copiesToRemove.removeAt(i);
    }
#endif
    return copiesToRemove.size();
}

int PhotoRotation::SaveResult::turns() const
{
    if (!isSaved())
        return 0;
    const int turns = turnsBetween(previousOrientation, orientation);
    return turns < 0 ? 0 : turns;
}
