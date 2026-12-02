#include "imageformats.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImageIOPlugin>
#include <QJsonArray>
#include <QLibraryInfo>
#include <QPluginLoader>
#include <QSet>

namespace {

struct BuiltInFormat
{
    const char *suffix;
    const char *mimeType;
};

// The formats compiled into QtGui, which QImageReader lists without any plugin: Qt's
// _qt_BuiltInFormats (qimagereaderwriterhelpers), under the same switches. Qt 5.15, 6.8 and 6.12
// build in the same ones; a Qt version that differs gets its own entries here.
const BuiltInFormat builtInFormatTable[] = {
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

// The Qt version a plugin was built with, as QT_VERSION (Qt 6 leaves out the patch)
int versionOf(const QJsonObject &plugin)
{
    return int(plugin.value(QLatin1String("version")).toDouble());
}

bool isDebugPlugin(const QJsonObject &plugin)
{
    return plugin.value(QLatin1String("debug")).toBool();
}

// The plugin's keys as Qt's loader compares them: as written
QStringList keysOf(const QJsonObject &plugin)
{
    QStringList keys;
    const QJsonArray array = plugin.value(QLatin1String("MetaData"))
                                     .toObject()
                                     .value(QLatin1String("Keys"))
                                     .toArray();
    for (const auto &key : array)
        keys << key.toString();
    return keys;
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
// name of the file itself, whatever name leads to it, so a kimg_heif built with those decoders
// loses them here too.
QStringList unreadableKeys(const QString &canonicalFilePath)
{
    if (QFileInfo(canonicalFilePath).baseName() == QLatin1String("kimg_heif"))
        return { QStringLiteral("avci"), QStringLiteral("hej2") };
    return {};
}

// Adds what the plugin's metadata declares, leaving out the keys given. The MIME types go with
// the keys at the same positions; a key may have none.
void addDeclaredFormats(const QJsonObject &plugin, const QStringList &skippedKeys,
                        ImageFormats::Formats &formats)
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

void sortAndRemoveDuplicates(ImageFormats::Formats &formats)
{
    formats.suffixes.removeDuplicates();
    formats.suffixes.sort();
    formats.mimeTypes.removeDuplicates();
    formats.mimeTypes.sort();
}

ImageFormats::Formats findFormats()
{
    ImageFormats::Formats formats = ImageFormats::builtInFormats();

    const ImageFormats::Formats pluginFormats = ImageFormats::formatsInPluginFolders(
            QCoreApplication::libraryPaths(), ImageFormats::LoaderRules::forThisQt());
    formats.suffixes << pluginFormats.suffixes;
    formats.mimeTypes << pluginFormats.mimeTypes;

    // Linked into the app, so built for this Qt, and always used by Qt's loader
    const auto staticPlugins = QPluginLoader::staticPlugins();
    for (const auto &staticPlugin : staticPlugins) {
        const QJsonObject plugin = staticPlugin.metaData();
        if (isImageFormatPlugin(plugin))
            addDeclaredFormats(plugin, {}, formats);
    }

    sortAndRemoveDuplicates(formats);
    return formats;
}

// Found once: the plugins don't change while the app runs
const ImageFormats::Formats &cachedFormats()
{
    static const ImageFormats::Formats found = findFormats();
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

ImageFormats::Formats ImageFormats::builtInFormats()
{
    Formats formats;
    for (const auto &format : builtInFormatTable) {
        formats.suffixes << QLatin1String(format.suffix);
        formats.mimeTypes << QLatin1String(format.mimeType);
    }
    sortAndRemoveDuplicates(formats);
    return formats;
}

ImageFormats::LoaderRules ImageFormats::LoaderRules::forThisQt()
{
    LoaderRules rules;
    rules.qtVersion = QLibraryInfo::version();
    rules.isDebugQt = QLibraryInfo::isDebugBuild();
#ifdef Q_OS_MACOS
    rules.skipsOtherBuildDylibs = rules.qtVersion.majorVersion() == 5;
#endif
#ifdef Q_PROCESSOR_X86
    // Qt 5 checks the debug names on macOS instead
#  ifdef Q_OS_MACOS
    rules.skipsAvxCopies = rules.qtVersion.majorVersion() >= 6;
#  else
    rules.skipsAvxCopies = true;
#  endif
#endif
    // MinGW builds of Qt made in debug-and-release mode check this too; Bom's builds aren't
#if defined Q_OS_WIN && !defined Q_CC_MINGW
    rules.needsSameDebugMode = true;
#endif
    return rules;
}

ImageFormats::Formats ImageFormats::pluginFormats(const QList<PluginFile> &plugins,
                                                  const LoaderRules &rules)
{
    const int major = rules.qtVersion.majorVersion();
    const int minor = rules.qtVersion.minorVersion();
    const int qtVersionNoPatch = (major << 16) | (minor << 8);
    const int qtVersion = qtVersionNoPatch | rules.qtVersion.microVersion();

    // Whether a plugin takes a key from the earlier plugin that has it, as Qt's loader decides
    const auto takesKey = [&](const QJsonObject &earlier, const QJsonObject &plugin) {
        const int earlierVersion = versionOf(earlier);
        const int pluginVersion = versionOf(plugin);
        // Qt 5.15: the first plugin keeps it, unless built for a newer Qt and this one isn't
        if (major < 6)
            return earlierVersion > qtVersion && pluginVersion <= qtVersion;

        const bool pluginIsDebug = isDebugPlugin(plugin);
        if (pluginIsDebug != isDebugPlugin(earlier) && pluginIsDebug != rules.isDebugQt)
            return false;
        // Qt 6.8 (6.0 to 6.7 unchecked): as Qt 5.15
        if (rules.qtVersion < QVersionNumber(6, 9))
            return earlierVersion > qtVersionNoPatch && pluginVersion <= qtVersionNoPatch;
        // Qt 6.9 and later: the plugin built for this Qt's minor version keeps it; otherwise the
        // newest plugin built for an older one
        if (earlierVersion == qtVersionNoPatch)
            return false;
        return !(earlierVersion < qtVersionNoPatch
                 && (pluginVersion > qtVersionNoPatch || pluginVersion < earlierVersion));
    };

    Formats formats;
    QSet<QString> filesMet;
    QHash<QString, int> keyHolders;
    for (int i = 0; i < plugins.size(); ++i) {
        const PluginFile &file = plugins.at(i);
        const QJsonObject &plugin = file.metaData;

        // Skipped by name in the folder
        if (rules.skipsAvxCopies
            && (file.fileName.endsWith(QLatin1String(".avx2"))
                || file.fileName.endsWith(QLatin1String(".avx512"))))
            continue;
        if (rules.skipsOtherBuildDylibs
            && file.fileName.endsWith(QLatin1String("_debug.dylib")) != rules.isDebugQt)
            continue;

        // Qt keeps one library per file, which a second name adds nothing to
        if (filesMet.contains(file.canonicalFilePath))
            continue;
        filesMet.insert(file.canonicalFilePath);

        // Not a plugin Qt can use
        const int version = versionOf(plugin);
        if (((version >> 16) & 0xff) != major || ((version >> 8) & 0xff) > minor)
            continue;
        if (rules.needsSameDebugMode && isDebugPlugin(plugin) != rules.isDebugQt)
            continue;
        if (!isImageFormatPlugin(plugin))
            continue;

        // Qt uses a plugin only if it takes at least one key, or has none
        const QStringList keys = keysOf(plugin);
        int keysTaken = 0;
        for (const QString &key : keys) {
            const auto holder = keyHolders.constFind(key);
            if (holder == keyHolders.constEnd() || takesKey(plugins.at(*holder).metaData, plugin)) {
                keyHolders.insert(key, i);
                ++keysTaken;
            }
        }
        if (keysTaken == 0 && !keys.isEmpty())
            continue;

        addDeclaredFormats(plugin, unreadableKeys(file.canonicalFilePath), formats);
    }

    sortAndRemoveDuplicates(formats);
    return formats;
}

ImageFormats::Formats ImageFormats::formatsInPluginFolders(const QStringList &libraryPaths,
                                                           const LoaderRules &rules)
{
    // Qt 6.8 and later meet the files in the order the file system lists them; Qt 5.15 by name
    // (6.0 to 6.7 unchecked, taken as 5.15)
    const QDir::SortFlags order = rules.qtVersion >= QVersionNumber(6, 8)
            ? QDir::Unsorted
            : QDir::Name | QDir::IgnoreCase;

    QList<PluginFile> plugins;
    for (const QString &libraryPath : libraryPaths) {
        const QDir dir(libraryPath + QLatin1String("/imageformats"));
#ifdef Q_OS_WIN
        const QStringList files = dir.entryList({ QStringLiteral("*.dll") }, QDir::Files, order);
#else
        const QStringList files = dir.entryList(QDir::Files, order);
#endif
        for (const QString &file : files) {
            const QString canonicalFilePath =
                    QFileInfo(dir.absoluteFilePath(file)).canonicalFilePath();
            if (canonicalFilePath.isEmpty())
                continue;
            // Read from the file without loading it
            plugins.append(
                    { file, canonicalFilePath, QPluginLoader(canonicalFilePath).metaData() });
        }
    }
    return pluginFormats(plugins, rules);
}
