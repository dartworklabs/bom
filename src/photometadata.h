#ifndef PHOTOMETADATA_H
#define PHOTOMETADATA_H

#include <QDateTime>
#include <QString>

// What a photo's own metadata says about it (spec §6.3, U6). macOS reads it with ImageIO
// (QVCocoaFunctions::readPhotoMetadata); elsewhere it stays empty.
struct PhotoMetadata
{
    // When it was taken (EXIF DateTimeOriginal), invalid when the photo doesn't say. date() and
    // time() are always the clock time the camera recorded. With OffsetTimeOriginal it is that
    // moment at that offset (takenHasOffset); without one no zone is known, so the recorded fields
    // are kept as they are in UTC (a "floating" time), never read as this computer's local time,
    // whose daylight saving could move them.
    QDateTime taken;
    // The camera's make and model as one name, empty when the photo doesn't say
    QString camera;
    // Where it was taken (GPS), in degrees: north and east positive
    bool hasLocation = false;
    double latitude = 0, longitude = 0;
    // taken has the UTC offset the photo gave; without it, taken is a floating clock time
    bool takenHasOffset = false;
};

namespace PhotoMetadataText {

// An EXIF date and time ("2026:12:02 19:39:00") with an optional EXIF offset ("+09:00"): the
// recorded clock time at that offset (and hasOffset true), or the same fields in UTC without one.
// Invalid when the date is.
QDateTime takenDateTime(const QString &dateTime, const QString &offset, bool *hasOffset = nullptr);

// The camera's name from EXIF Make and Model ("Canon", "Canon EOS R5" → "Canon EOS R5"; "Apple",
// "iPhone 15 Pro" → "Apple iPhone 15 Pro"): the model alone when it already starts with the make,
// or with the make's first word ("NIKON CORPORATION", "NIKON D850" → "NIKON D850")
QString cameraName(const QString &make, const QString &model);

} // namespace PhotoMetadataText

#endif // PHOTOMETADATA_H
