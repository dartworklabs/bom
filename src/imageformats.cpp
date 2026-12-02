#include "imageformats.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QImageIOPlugin>
#include <QJsonArray>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QPluginLoader>
#include <QSet>
#include <QVersionNumber>

namespace {

struct BuiltInFormat
{
    const char *suffix;
    const char *mimeType;
};

// The formats compiled into QtGui, which QImageReader lists without any plugin: Qt's
// _qt_BuiltInFormats (qimagereaderwriterhelpers), under the same switches. Qt 5.15, 6.8 and 6.12
// build in the same ones; a Qt version that differs gets its own entries here.
const BuiltInFormat builtInFormats[] = {
#ifndef QT_NO_IMAGEFORMAT_PNG
    { "png", "image/png" },
#endif
#ifndef QT_NO_IMAGEFORMAT_BMP
    { "bmp", "image/bmp" },
#endif
#ifndef QT_NO_IMAGEFORMAT_PPM
    { "ppm", "image/x-portable-pixmap" },
    { "pgm", "image/x-portable-graymap" },
    { "pbm", "image/x-portable-bitmap" },
#endif
#ifndef QT_NO_IMAGEFORMAT_XBM
    { "xbm", "image/x-xbitmap" },
#endif
#ifndef QT_NO_IMAGEFORMAT_XPM
    { "xpm", "image/x-xpixmap" },
#endif
};

bool isImageFormatPlugin(const QJsonObject &plugin)
{
    return plugin.value(QLatin1String("IID")).toString()
            == QLatin1String(QImageIOHandlerFactoryInterface_iid);
}

// Qt loads plugins built for its own major version and for its minor version or an older one.
// QPluginLoader::metaData() returns the metadata of any other plugin too.
bool isForThisQt(const QJsonObject &plugin)
{
    const int version = plugin.value(QLatin1String("version")).toInt();
    const QVersionNumber qtVersion = QLibraryInfo::version();
    return ((version >> 16) & 0xff) == qtVersion.majorVersion()
            && ((version >> 8) & 0xff) <= qtVersion.minorVersion();
}

// A file name's suffix as plugins declare it, lower case: letters and digits, maybe with - _ +
bool isWellFormedSuffix(const QString &suffix)
{
    if (suffix.isEmpty() || !suffix.at(0).isLetterOrNumber())
        return false;
    for (const QChar c : suffix) {
        const bool isAsciiLetterOrNumber =
                (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || c.isDigit();
        if (c.unicode() > 127
            || !(isAsciiLetterOrNumber || c == QLatin1Char('-') || c == QLatin1Char('_')
                 || c == QLatin1Char('+')))
            return false;
    }
    return true;
}

// Formats a plugin declares but can't read, so Qt's own list leaves them out. The kimg_heif that
// release builds bundle (jurplel/kimageformats-binaries, see dist/scripts/download-plugins.ps1)
// declares AVCI and HEJ2, but the libheif it is built with has no decoder for them, so the
// plugin tells Qt it can't read them (checked on the Qt 6.8.3 macOS bundle). This goes by the
// file's name, so a kimg_heif built with those decoders loses them here too.
QStringList unreadableKeys(const QString &fileName)
{
    if (QFileInfo(fileName).baseName() == QLatin1String("kimg_heif"))
        return { QStringLiteral("avci"), QStringLiteral("hej2") };
    return {};
}

// Adds what the plugin's metadata declares, leaving out the keys given. The MIME types go with
// the keys at the same positions; a key may have none.
void addDeclaredFormats(const QJsonObject &plugin, const QStringList &skippedKeys,
                        ImageFormats::PluginFormats &formats)
{
    const QJsonObject metaData = plugin.value(QLatin1String("MetaData")).toObject();
    const QJsonArray keys = metaData.value(QLatin1String("Keys")).toArray();
    const QJsonArray mimeTypes = metaData.value(QLatin1String("MimeTypes")).toArray();
    for (int i = 0; i < keys.size(); ++i) {
        const QString suffix = keys.at(i).toString().toLower();
        if (!isWellFormedSuffix(suffix) || skippedKeys.contains(suffix))
            continue;
        formats.suffixes << suffix;
        const QString mimeType = mimeTypes.at(i).toString();
        if (!mimeType.isEmpty())
            formats.mimeTypes << mimeType;
    }
}

ImageFormats::PluginFormats findFormats()
{
    ImageFormats::PluginFormats formats;
    for (const auto &format : builtInFormats) {
        formats.suffixes << QLatin1String(format.suffix);
        formats.mimeTypes << QLatin1String(format.mimeType);
    }

    // The files Qt's plugin loader looks at, each once however many paths lead to it
    QSet<QString> pluginFiles;
    const QStringList libraryPaths = QCoreApplication::libraryPaths();
    for (const QString &libraryPath : libraryPaths) {
        const QDir dir(libraryPath + QLatin1String("/imageformats"));
#ifdef Q_OS_WIN
        const QStringList files = dir.entryList({ QStringLiteral("*.dll") }, QDir::Files);
#else
        const QStringList files = dir.entryList(QDir::Files);
#endif
        for (const QString &file : files) {
            const QString path = QFileInfo(dir.absoluteFilePath(file)).canonicalFilePath();
            if (path.isEmpty() || pluginFiles.contains(path))
                continue;
            pluginFiles.insert(path);

            // Read from the file without loading it
            const ImageFormats::PluginFormats pluginFormats =
                    ImageFormats::pluginFormats(QPluginLoader(path).metaData(), file);
            formats.suffixes << pluginFormats.suffixes;
            formats.mimeTypes << pluginFormats.mimeTypes;
        }
    }

    // Linked into the app, so built for this Qt
    const auto staticPlugins = QPluginLoader::staticPlugins();
    for (const auto &staticPlugin : staticPlugins) {
        const QJsonObject plugin = staticPlugin.metaData();
        if (isImageFormatPlugin(plugin))
            addDeclaredFormats(plugin, {}, formats);
    }

    formats.suffixes.removeDuplicates();
    formats.suffixes.sort();
    formats.mimeTypes.removeDuplicates();
    formats.mimeTypes.sort();
    return formats;
}

// Found once: the plugins don't change while the app runs
const ImageFormats::PluginFormats &cachedFormats()
{
    static const ImageFormats::PluginFormats found = findFormats();
    return found;
}

} // namespace

QStringList ImageFormats::readableSuffixes()
{
    return cachedFormats().suffixes;
}

QStringList ImageFormats::readableMimeTypes()
{
    return cachedFormats().mimeTypes;
}

ImageFormats::PluginFormats ImageFormats::pluginFormats(const QJsonObject &plugin,
                                                        const QString &fileName)
{
    PluginFormats formats;
    if (isImageFormatPlugin(plugin) && isForThisQt(plugin))
        addDeclaredFormats(plugin, unreadableKeys(fileName), formats);
    return formats;
}
