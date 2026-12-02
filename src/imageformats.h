#ifndef IMAGEFORMATS_H
#define IMAGEFORMATS_H

#include <QStringList>

// The image formats QImageReader can read, found without loading any image format plugin.
// QImageReader::supportedImageFormats() and supportedMimeTypes() load every plugin, and with them
// libraries such as libheif and LibRaw, so asking them at startup costs time and memory even when
// no such file is ever opened. These lists come from the formats built into QtGui and the
// metadata each plugin carries, which Qt reads from the file without loading it.
//
// Unlike QImageReader, these can't ask a plugin whether it reads each format it declares: a
// plugin missing a decoder at run time (kimageformats' HEIF plugin without one for HEJ2, say)
// still has that format listed here, and opening such a file shows the read error.
//
// Call them once the application object exists; the result is kept for later calls.
namespace ImageFormats {
// Lower-case suffixes without the dot, sorted and unique
QStringList readableSuffixes();

// MIME types, sorted and unique
QStringList readableMimeTypes();
} // namespace ImageFormats

#endif // IMAGEFORMATS_H
