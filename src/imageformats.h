#ifndef IMAGEFORMATS_H
#define IMAGEFORMATS_H

#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QVersionNumber>

// The image formats QImageReader can read, found without loading any image format plugin on the
// Qt versions Bom is built with (see the fallback below). QImageReader::supportedImageFormats()
// and supportedMimeTypes() load every plugin, and with them libraries such as libheif and LibRaw,
// so asking them at startup costs time and memory even when no such file is ever opened. These
// lists come from the formats built into QtGui and the metadata each plugin carries, which Qt
// reads from the file without loading it.
//
// Unlike QImageReader, these can't ask a plugin whether it reads each format it declares. A
// plugin known to declare formats it can't read has them left out (see pluginFormats()); any
// other such format is listed here, and opening such a file shows the read error.
//
// Under a Qt whose plugin loader isn't modeled here (see LoaderRules::isModeled()), they are
// QImageReader's own lists, which load every plugin.
//
// Call them once the application object exists; the result is kept for later calls.
namespace ImageFormats {
// Lower-case suffixes without the dot, sorted and unique
QStringList readableSuffixes();

// MIME types, sorted and unique
QStringList readableMimeTypes();

// How the lists are made, open for tests

// Sorted and unique
struct Formats
{
    QStringList suffixes;
    QStringList mimeTypes;
};

// The formats compiled into QtGui
Formats builtInFormats();

// What decides which plugin files Qt's plugin loader uses, besides their metadata: the running
// Qt's in forThisQt(), other ones in tests
struct LoaderRules
{
    QVersionNumber qtVersion;
    bool isDebugQt = false;
    // Qt 5 on macOS skips files named *_debug.dylib in a release Qt, and the others in a debug one
    bool skipsOtherBuildDylibs = false;
    // On x86 Qt skips .avx2 and .avx512 files, optimized copies it loads in place of the plugin
    bool skipsAvxCopies = false;
    // On Windows (MSVC builds) Qt rejects a plugin built in the other of debug and release mode
    bool needsSameDebugMode = false;

    static LoaderRules forThisQt();

    // Whether the choice of plugins below follows this Qt's loader: Qt 5.15, and Qt 6 from 6.8,
    // the versions Bom is built with and whose loaders were checked
    bool isModeled() const;
};

struct PluginFile
{
    // The name in the plugin folder, and the file it leads to: itself unless it is a symlink
    QString fileName;
    QString canonicalFilePath;
    // As QPluginLoader::metaData() reads it from the file
    QJsonObject metaData;
};

// What plugin files add to the lists, given in the order Qt's plugin loader meets them, under
// rules for which isModeled() holds. A file counts when, as in Qt's loader, it passes the rules
// above, is an image format plugin built for this Qt's major version and its minor version or an
// older one, isn't a file met before under another name, and keeps at least one of its keys from
// the plugins before it (by the rules of the Qt version given). A plugin can still declare a
// format it can't read (see the .cpp for the one left out). Only well-formed suffixes count
// (letters and digits, no dot), each with the MIME type at the same position.
Formats pluginFormats(const QList<PluginFile> &plugins, const LoaderRules &rules);

// The plugin files in the imageformats folders of the library paths given. Each file's metadata
// is read, without loading it, only if Qt's loader would look at the file.
Formats formatsInPluginFolders(const QStringList &libraryPaths, const LoaderRules &rules);

// While one exists, the library paths are empty, so the images Qt reads in the meantime load no
// image format plugin, if they are Qt's first: Qt before 6.9 loads every image format plugin to
// ask whether it reads a format QtGui reads itself, such as PNG, before it reads the image
// (createReadHandlerHelper in qimagereader.cpp; 6.9 tries QtGui's own readers first). Qt makes its
// image plugin loader for its first image read and then finds no plugin; once the paths are back,
// it reads the plugins' metadata from the files, still without loading any. Later reads of such a
// format load them all again. The paths are the whole process's, so a plugin looked up elsewhere
// meanwhile isn't found: use it only before anything else runs. Under Qt 6.9 and later it does
// nothing.
class QtReadsWithoutPlugins
{
public:
    QtReadsWithoutPlugins();
    ~QtReadsWithoutPlugins();
    QtReadsWithoutPlugins(const QtReadsWithoutPlugins &) = delete;
    QtReadsWithoutPlugins &operator=(const QtReadsWithoutPlugins &) = delete;

private:
    QStringList libraryPaths;
};
} // namespace ImageFormats

#endif // IMAGEFORMATS_H
