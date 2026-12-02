#include "imageformats.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImageIOPlugin>
#include <QImageReader>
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

// Chooses plugin files as Qt's plugin loader does (Qt 5.15 and 6.8 or later), given in the order
// it meets them. Of the plugins it keeps only what decides between them for each key.
class PluginChooser
{
public:
    explicit PluginChooser(const ImageFormats::LoaderRules &rules) : rules(rules)
    {
        const int major = rules.qtVersion.majorVersion();
        qtVersionNoPatch = (major << 16) | (rules.qtVersion.minorVersion() << 8);
        qtVersion = qtVersionNoPatch | rules.qtVersion.microVersion();
    }

    // Whether Qt's loader passes over a file by its name in the folder
    bool skipsName(const QString &fileName) const
    {
        if (rules.skipsAvxCopies
            && (fileName.endsWith(QLatin1String(".avx2"))
                || fileName.endsWith(QLatin1String(".avx512"))))
            return true;
        return rules.skipsOtherBuildDylibs
                && fileName.endsWith(QLatin1String("_debug.dylib")) != rules.isDebugQt;
    }

    // Whether the file is new: Qt keeps one library per file, which a second name adds nothing to
    bool meetsFile(const QString &canonicalFilePath)
    {
        if (canonicalFilePath.isEmpty() || filesMet.contains(canonicalFilePath))
            return false;
        filesMet.insert(canonicalFilePath);
        return true;
    }

    // Adds the plugin's formats if Qt's loader would use it
    void add(const QJsonObject &plugin, const QString &canonicalFilePath)
    {
        // Not a plugin Qt can use
        const Holder candidate = { versionOf(plugin), isDebugPlugin(plugin) };
        if (((candidate.version >> 16) & 0xff) != rules.qtVersion.majorVersion()
            || ((candidate.version >> 8) & 0xff) > rules.qtVersion.minorVersion())
            return;
        if (rules.needsSameDebugMode && candidate.isDebug != rules.isDebugQt)
            return;
        if (!isImageFormatPlugin(plugin))
            return;

        // Qt uses a plugin only if it takes at least one key, or has none
        const QStringList keys = keysOf(plugin);
        int keysTaken = 0;
        for (const QString &key : keys) {
            const auto holder = keyHolders.constFind(key);
            if (holder == keyHolders.constEnd() || takesKey(*holder, candidate)) {
                keyHolders.insert(key, candidate);
                ++keysTaken;
            }
        }
        if (keysTaken == 0 && !keys.isEmpty())
            return;

        addDeclaredFormats(plugin, unreadableKeys(canonicalFilePath), found);
    }

    ImageFormats::Formats result()
    {
        sortAndRemoveDuplicates(found);
        return found;
    }

private:
    struct Holder
    {
        int version;
        bool isDebug;
    };

    // Whether a plugin takes a key from the earlier plugin holding it
    bool takesKey(const Holder &earlier, const Holder &plugin) const
    {
        // Qt 5.15: the first plugin keeps it, unless built for a newer Qt and this one isn't
        if (rules.qtVersion.majorVersion() < 6)
            return earlier.version > qtVersion && plugin.version <= qtVersion;

        if (plugin.isDebug != earlier.isDebug && plugin.isDebug != rules.isDebugQt)
            return false;
        // Qt 6.8: as Qt 5.15, without the patch
        if (rules.qtVersion < QVersionNumber(6, 9))
            return earlier.version > qtVersionNoPatch && plugin.version <= qtVersionNoPatch;
        // Qt 6.9 and later: the plugin built for this Qt's minor version keeps it; otherwise the
        // newest plugin built for an older one
        if (earlier.version == qtVersionNoPatch)
            return false;
        return !(earlier.version < qtVersionNoPatch
                 && (plugin.version > qtVersionNoPatch || plugin.version < earlier.version));
    }

    const ImageFormats::LoaderRules rules;
    int qtVersionNoPatch = 0;
    int qtVersion = 0;
    QSet<QString> filesMet;
    QHash<QString, Holder> keyHolders;
    ImageFormats::Formats found;
};

// What QImageReader lists, which loads every image format plugin to ask it, kept to well-formed
// suffixes
ImageFormats::Formats formatsFromQt()
{
    ImageFormats::Formats formats;
    const QList<QByteArray> suffixes = QImageReader::supportedImageFormats();
    for (const QByteArray &suffix : suffixes) {
        const QString lowerCase = QString::fromLatin1(suffix).toLower();
        if (isWellFormedSuffix(lowerCase))
            formats.suffixes << lowerCase;
    }
    const QList<QByteArray> mimeTypes = QImageReader::supportedMimeTypes();
    for (const QByteArray &mimeType : mimeTypes) {
        if (!mimeType.isEmpty())
            formats.mimeTypes << QString::fromLatin1(mimeType);
    }
    sortAndRemoveDuplicates(formats);
    return formats;
}

ImageFormats::Formats findFormats()
{
    // Qt 6.0 to 6.7 meet and choose plugins in ways not modeled here: by name on macOS, and from
    // 6.4 in the file system's order. Bom is built with Qt 5.15 and 6.8 or later, so under any
    // other Qt it asks QImageReader, though that loads every plugin.
    const ImageFormats::LoaderRules rules = ImageFormats::LoaderRules::forThisQt();
    if (!rules.isModeled())
        return formatsFromQt();

    ImageFormats::Formats formats = ImageFormats::builtInFormats();

    const ImageFormats::Formats pluginFormats =
            ImageFormats::formatsInPluginFolders(QCoreApplication::libraryPaths(), rules);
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

bool ImageFormats::LoaderRules::isModeled() const
{
    const int major = qtVersion.majorVersion();
    return (major == 5 && qtVersion.minorVersion() == 15)
            || (major == 6 && qtVersion >= QVersionNumber(6, 8));
}

ImageFormats::Formats ImageFormats::pluginFormats(const QList<PluginFile> &plugins,
                                                  const LoaderRules &rules)
{
    PluginChooser chooser(rules);
    for (const PluginFile &file : plugins) {
        if (chooser.skipsName(file.fileName) || !chooser.meetsFile(file.canonicalFilePath))
            continue;
        chooser.add(file.metaData, file.canonicalFilePath);
    }
    return chooser.result();
}

ImageFormats::Formats ImageFormats::formatsInPluginFolders(const QStringList &libraryPaths,
                                                           const LoaderRules &rules)
{
    // Qt 6.8 and later meet the files in the order the file system lists them; Qt 5.15 by name
    const QDir::SortFlags order = rules.qtVersion >= QVersionNumber(6, 8)
            ? QDir::Unsorted
            : QDir::Name | QDir::IgnoreCase;

    PluginChooser chooser(rules);
    for (const QString &libraryPath : libraryPaths) {
        const QDir dir(libraryPath + QLatin1String("/imageformats"));
#ifdef Q_OS_WIN
        const QStringList files = dir.entryList({ QStringLiteral("*.dll") }, QDir::Files, order);
#else
        const QStringList files = dir.entryList(QDir::Files, order);
#endif
        for (const QString &file : files) {
            if (chooser.skipsName(file))
                continue;
            const QString canonicalFilePath =
                    QFileInfo(dir.absoluteFilePath(file)).canonicalFilePath();
            if (!chooser.meetsFile(canonicalFilePath))
                continue;
            // Read from the file without loading it, and only for files Qt's loader looks at
            chooser.add(QPluginLoader(canonicalFilePath).metaData(), canonicalFilePath);
        }
    }
    return chooser.result();
}

ImageFormats::QtReadsWithoutPlugins::QtReadsWithoutPlugins()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0)
    libraryPaths = QCoreApplication::libraryPaths();
    QCoreApplication::setLibraryPaths({});
#endif
}

ImageFormats::QtReadsWithoutPlugins::~QtReadsWithoutPlugins()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0)
    QCoreApplication::setLibraryPaths(libraryPaths);
#endif
}
