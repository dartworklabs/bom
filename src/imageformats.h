#ifndef IMAGEFORMATS_H
#define IMAGEFORMATS_H

#include <QStringList>

class QJsonObject;

// The image formats QImageReader can read, found without loading any image format plugin.
// QImageReader::supportedImageFormats() and supportedMimeTypes() load every plugin, and with them
// libraries such as libheif and LibRaw, so asking them at startup costs time and memory even when
// no such file is ever opened. These lists come from the formats built into QtGui and the
// metadata each plugin carries, which Qt reads from the file without loading it.
//
// Unlike QImageReader, these can't ask a plugin whether it reads each format it declares. A
// plugin known to declare formats it can't read has them left out (see pluginFormats()); any
// other such format is listed here, and opening such a file shows the read error.
//
// Call them once the application object exists; the result is kept for later calls.
namespace ImageFormats {
// Lower-case suffixes without the dot, sorted and unique
QStringList readableSuffixes();

// MIME types, sorted and unique
QStringList readableMimeTypes();

struct PluginFormats
{
    QStringList suffixes;
    QStringList mimeTypes;
};

// What one plugin file adds to the lists, given the metadata QPluginLoader::metaData() reads
// from it and the file's name. Nothing unless it is an image format plugin Qt would load: one
// built for this Qt's major version and for its minor version or an older one. Only well-formed
// suffixes count (letters and digits, no dot), each with the MIME type at the same position.
PluginFormats pluginFormats(const QJsonObject &plugin, const QString &fileName);
} // namespace ImageFormats

#endif // IMAGEFORMATS_H
