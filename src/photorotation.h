#ifndef PHOTOROTATION_H
#define PHOTOROTATION_H

#include "qvimagecore.h"

#include <QByteArray>
#include <QImageIOHandler>
#include <QString>

// Turning a photo in its file (spec §6.13): the file's orientation (EXIF/TIFF Orientation 1–8,
// HEIF's rotation and mirroring) changes, its pixels don't. macOS writes it with ImageIO
// (QVCocoaFunctions::saveOrientation); elsewhere photos turn on screen only.
namespace PhotoRotation {

// An orientation is a mirror (left to right) or none, then a turn clockwise by quarter turns:
// 1 none, 6 one quarter, 3 a half, 8 three quarters; mirrored 2, 7, 4 and 5 likewise
bool isOrientation(int orientation);
int quarterTurns(int orientation);
bool isMirrored(int orientation);
int orientation(int quarterTurns, bool mirrored);

// The orientation of a photo that showed as orientation does, turned by quarterTurns clockwise
// (negative: counter-clockwise) as it shows: its mirroring stays, the turns add up
int turned(int orientation, int quarterTurns);

// The quarter turns clockwise (0–3) that take a photo showing as from to showing as to, or -1 when
// one is mirrored and the other isn't (no turn does that)
int turnsBetween(int from, int to);

// How Qt's image reader shows an orientation (QImageIOHandler::Transformations)
QImageIOHandler::Transformations transformation(int orientation);

// Whether Bom's image reader, given a file's bytes with this orientation, shows its pixels turned
// as the orientation says, as far as it tells: a reader that reads the orientation says which one
// it read; one that turns the pixels itself (kimageformats' HEIF) has the photo's size swapped from
// original's for an odd number of quarter turns. A reader that ignores orientations (Qt's PNG)
// can't be told from one that turns by a half itself: ask only for formats known to keep it.
bool readerShows(const QByteArray &data, const QByteArray &original, int orientation,
                 int originalOrientation);

// Bom's own turned copies, which wait beside a photo while it is saved turned:
// ".<the photo's name, at most 40 characters>.bom-rotate-XXXXXX" (6 letters or digits)
QString copyNamePrefix(const QString &photoFileName);
// Whether a file name is exactly a copy's, and the start of the photo's name it holds
bool isCopyName(const QString &fileName, QString *photoNameStart = nullptr);

// Removes in folder Bom's turned copies left behind (a crash, a failed save) that are older than
// maxAgeSeconds, and only while a photo they were made for is still there (a copy could otherwise
// be the only one): regular files named exactly as copies are, nothing else. Returns the names
// removed.
QStringList removeStaleCopies(const QString &folder, qint64 maxAgeSeconds = 3600);

// A copy a failed save couldn't remove (its folder no longer writable, say): it is tried again by
// retryRemovingCopies, and only while that path is still the same file (inode and device), so a
// file that later took its name stays. Any thread.
void rememberCopyToRemove(const QString &path, quint64 inode, quint64 device);
// Tries again; returns how many are still left to remove
int retryRemovingCopies();

// What saving a turn did
struct SaveResult
{
    enum class Status {
        // Written, and read back as written; or already so (nothing written)
        Saved,
        // Not a kind of file whose orientation can be changed without changing its pixels (or one
        // Bom wouldn't show turned): PNG, GIF, WebP, AVIF, animations, several images in one file
        Unsupported,
        // The file can't be written: locked, read-only, or on a read-only volume
        ReadOnly,
        // Not the version shown any more, or gone
        Changed,
        // Reading or writing failed, or what was written didn't read back as it should; the file
        // is as it was
        Failed
    };

    Status status = Status::Failed;
    // The orientation the file had, and has now (1–8; 0 when unknown)
    int previousOrientation = 0;
    int orientation = 0;
    // The file's version now (the one it had when nothing was written)
    QVImageCore::FileVersion version;
    // What went wrong, for the log
    QString detail;

    bool isSaved() const { return status == Status::Saved; }
    // The quarter turns clockwise the file now shows turned from before: 0 unless saved
    int turns() const;
};

} // namespace PhotoRotation

#endif // PHOTOROTATION_H
