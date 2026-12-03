#ifndef PHOTORESIZE_H
#define PHOTORESIZE_H

#include <QByteArray>
#include <QSize>
#include <QString>

#include <functional>

// What Resize… (spec §6.15) does to a photo: the size it gets from a choice (never larger than it
// is), the kind of file it is saved as and the name of its copy, and the resized photo's bytes.
// macOS resizes with ImageIO, keeping the photo's metadata (date taken, orientation, camera,
// place); other systems with Qt, which keeps none of it.
namespace PhotoResize {

// The size choices, in the window's order
enum class Preset { Long2048, Long1080, Half, Custom };
enum class Unit { Pixels, Percent };
// JPEG (and HEIC) quality: 95, 85 and 70
enum class Quality { Best, High, Medium };

struct Settings
{
    Preset preset = Preset::Long2048;
    // The custom size: the long edge in pixels, or a percentage of the photo
    int customValue = 1600;
    Unit unit = Unit::Pixels;
    // Saved as JPEG whatever the photo is; otherwise each keeps its kind where it can
    bool toJpeg = false;
    Quality quality = Quality::High;
    // Replaces the original (which goes to the Trash) rather than saving a copy beside it
    bool replaceOriginal = false;
};

// What the window knows of a photo
struct Photo
{
    QString path;
    QString fileName;
    // The name without its extension, and the extension as it is written ("IMG_4203", "JPG")
    QString baseName;
    QString suffix;
    // The kind of image, in lower case as the image reader names it ("jpeg", "png", "heic")
    QByteArray format;
    // As it shows: with the photo's own orientation applied
    QSize size;
    qint64 bytes = 0;
    // A still picture with pixels to shrink: not a vector drawing, not an animation, not unreadable
    bool resizable = false;
};

// The photo's header only (no pixels), its orientation applied. It can wait while a cloud drive
// downloads the file, so it is for a worker thread.
Photo readPhoto(const QString &path);

// "jpg" → "jpeg", "tif" → "tiff", "heif" → "heic", in lower case
QByteArray normalizedFormat(const QByteArray &format);

int jpegQuality(Quality quality);

// The size a photo of this size gets: smaller by the choice, or as it is when the choice wouldn't
// make it smaller (it is never enlarged)
QSize targetSize(const QSize &original, const Settings &settings);
// Whether the choice makes it smaller
bool shrinks(const Photo &photo, const Settings &settings);

// Whether the writer here saves this kind of image as it is: JPEG and PNG everywhere, HEIC and
// TIFF on macOS too. Other kinds are saved as JPEG.
bool canKeepFormat(const QByteArray &format);
// Whether the writer here keeps a photo's metadata (macOS's ImageIO does; Qt keeps none)
bool keepsMetadata();
bool isJpeg(const QByteArray &format);
// Kinds with a quality setting
bool isLossy(const QByteArray &format);

// What the photo is saved as: JPEG when asked or when its kind can't be kept, else its own kind
QByteArray outputFormat(const Photo &photo, const Settings &settings);
// The extension of what it is saved as: its own, or "jpg" for a photo turned into a JPEG
QString outputSuffix(const Photo &photo, const Settings &settings);

// The word in a copy's name, "smaller" ("IMG_4203 (smaller).jpg"), in the app's language
QString copyWord();
// The number-th name a copy of the photo called baseName may take: "IMG_4203 (smaller).jpg" for
// 1, then "IMG_4203 (smaller 2).jpg" and so on
QString copyFileName(const QString &baseName, const QString &suffix, int number);
// The name of the copy beside the photo: "IMG_4203 (smaller).jpg", or "(smaller 2)", "(smaller 3)"
// … when a name is taken (taken says whether a name in the photo's folder is)
QString copyName(const Photo &photo, const Settings &settings,
                 const std::function<bool(const QString &name)> &taken);
// The same, with the folder as it is now
QString copyName(const Photo &photo, const Settings &settings);

// About how many bytes the smaller photo has, from the photo's own bytes per pixel
qint64 estimatedBytes(const Photo &photo, const Settings &settings);

// What a resized photo is made into
struct Output
{
    QSize size;
    QByteArray format;
    // 1–100, for the lossy kinds
    int quality = 85;
};

Output outputFor(const Photo &photo, const Settings &settings);

// The size the photo, as it shows now, is made: wanted, unless the photo has another shape than
// when wanted was worked out (it changed since), then its own shape within wanted, never larger
QSize fittedSize(const QSize &shown, const QSize &wanted);

// The photo at source made into output: its bytes, or empty with why in error. ImageIO on macOS
// (keeping the metadata; what it can't read goes through Qt), Qt elsewhere. Reads the whole photo,
// so it is for a worker thread.
QByteArray encode(const QString &source, const Output &output, QString *error);
// Qt's way, on every system: the photo's orientation applied, no metadata kept
QByteArray encodeWithQt(const QString &source, const Output &output, QString *error);
#ifdef Q_OS_MACOS
// ImageIO's (qvcocoaresize.mm, in builds with the Cocoa functions): a thumbnail of the photo at
// the size with its orientation applied, written with the photo's properties (EXIF, GPS, TIFF,
// IPTC) and orientation 1
QByteArray encodeWithImageIO(const QString &source, const Output &output, QString *error);
#endif

} // namespace PhotoResize

#endif // PHOTORESIZE_H
