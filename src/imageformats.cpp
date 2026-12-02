#include "imageformats.h"

#include <QCoreApplication>
#include <QDir>
#include <QImageIOPlugin>
#include <QJsonArray>
#include <QJsonObject>
#include <QPluginLoader>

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

struct Formats
{
    QStringList suffixes;
    QStringList mimeTypes;
};

// Adds the formats one plugin declares in its metadata, if it is an image format plugin
void addPluginFormats(const QJsonObject &plugin, Formats &formats)
{
    if (plugin.value(QLatin1String("IID")).toString()
        != QLatin1String(QImageIOHandlerFactoryInterface_iid))
        return;

    const QJsonObject metaData = plugin.value(QLatin1String("MetaData")).toObject();
    const QJsonArray keys = metaData.value(QLatin1String("Keys")).toArray();
    const QJsonArray mimeTypes = metaData.value(QLatin1String("MimeTypes")).toArray();

    // The MIME types go with the keys at the same positions; a key may have none
    for (int i = 0; i < keys.size(); ++i) {
        formats.suffixes << keys.at(i).toString().toLower();
        const QString mimeType = mimeTypes.at(i).toString();
        if (!mimeType.isEmpty())
            formats.mimeTypes << mimeType;
    }
}

Formats findFormats()
{
    Formats formats;
    for (const auto &format : builtInFormats) {
        formats.suffixes << QLatin1String(format.suffix);
        formats.mimeTypes << QLatin1String(format.mimeType);
    }

    // The files Qt's plugin loader looks at
    const QStringList libraryPaths = QCoreApplication::libraryPaths();
    for (const QString &libraryPath : libraryPaths) {
        const QDir dir(libraryPath + QLatin1String("/imageformats"));
#ifdef Q_OS_WIN
        const QStringList files = dir.entryList({ QStringLiteral("*.dll") }, QDir::Files);
#else
        const QStringList files = dir.entryList(QDir::Files);
#endif
        // Read from each file without loading it; empty for a file that isn't a plugin, or is
        // one built for another Qt
        for (const QString &file : files)
            addPluginFormats(QPluginLoader(dir.absoluteFilePath(file)).metaData(), formats);
    }

    const auto staticPlugins = QPluginLoader::staticPlugins();
    for (const auto &staticPlugin : staticPlugins)
        addPluginFormats(staticPlugin.metaData(), formats);

    formats.suffixes.removeDuplicates();
    formats.suffixes.sort();
    formats.mimeTypes.removeDuplicates();
    formats.mimeTypes.sort();
    return formats;
}

// Found once: the plugins don't change while the app runs
const Formats &cachedFormats()
{
    static const Formats found = findFormats();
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
