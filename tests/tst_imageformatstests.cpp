#include "imageformats.h"

#include <QtTest>
#include <QImageIOPlugin>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QPluginLoader>
#include <QTemporaryDir>
#include <QVersionNumber>

#include <algorithm>

using ImageFormats::LoaderRules;
using ImageFormats::PluginFile;

Q_DECLARE_METATYPE(ImageFormats::LoaderRules)
Q_DECLARE_METATYPE(ImageFormats::PluginFile)

// The formats Bom lists for its file dialog and folders come from the formats built into QtGui and
// each image format plugin's metadata, so listing them at startup loads no plugin; the lists must
// still be the ones QImageReader gives after loading every plugin.
//
// To check a deployed plugin folder instead of Qt's (the one holding imageformats, such as
// Bom.app/Contents/PlugIns), set BOM_PLUGIN_DIR to it.
class ImageFormatsTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void listingLoadsNoPlugin();
    void listsMatchEagerLists_data();
    void listsMatchEagerLists();
    void pluginFormats_data();
    void pluginFormats();
    void aliasDoesNotBypassHeifScreen();
    void modeledQtVersions_data();
    void modeledQtVersions();
    void qtReadsWithoutPluginsRestoresPaths();

private:
    static QStringList imageFormatPlugins();
    static QStringList loadedPlugins();
    static QString describeDifference(const QSet<QString> &lazy, const QSet<QString> &eager);

    QString pluginDir;
    QStringList lazySuffixes;
    QStringList lazyMimeTypes;
};

void ImageFormatsTests::initTestCase()
{
    pluginDir = qEnvironmentVariable("BOM_PLUGIN_DIR");
    if (!pluginDir.isEmpty()) {
        QVERIFY2(QDir(pluginDir + QLatin1String("/imageformats")).exists(),
                 "BOM_PLUGIN_DIR has no imageformats folder");
        QCoreApplication::setLibraryPaths({ pluginDir });
    }

    // Before anything asks QImageReader, so loading the plugins can't feed the lazy lists
    lazySuffixes = ImageFormats::readableSuffixes();
    lazyMimeTypes = ImageFormats::readableMimeTypes();
}

QStringList ImageFormatsTests::imageFormatPlugins()
{
    QStringList plugins;
    const QStringList libraryPaths = QCoreApplication::libraryPaths();
    for (const QString &libraryPath : libraryPaths) {
        const QDir dir(libraryPath + QLatin1String("/imageformats"));
        const QStringList files = dir.entryList(QDir::Files);
        for (const QString &file : files) {
            const QString path = dir.absoluteFilePath(file);
            if (QLibrary::isLibrary(path))
                plugins << path;
        }
    }
    return plugins;
}

QStringList ImageFormatsTests::loadedPlugins()
{
    QStringList loaded;
    const QStringList plugins = imageFormatPlugins();
    for (const QString &plugin : plugins) {
        if (QPluginLoader(plugin).isLoaded())
            loaded << QFileInfo(plugin).fileName();
    }
    return loaded;
}

QString ImageFormatsTests::describeDifference(const QSet<QString> &lazy, const QSet<QString> &eager)
{
    QStringList missing = (eager - lazy).values();
    QStringList extra = (lazy - eager).values();
    missing.sort();
    extra.sort();
    return QStringLiteral("missing from the lazy list: [%1]; only in the lazy list: [%2]")
            .arg(missing.join(QLatin1Char(' ')), extra.join(QLatin1Char(' ')));
}

void ImageFormatsTests::listingLoadsNoPlugin()
{
    QVERIFY(!lazySuffixes.isEmpty());
    if (!LoaderRules::forThisQt().isModeled())
        QSKIP("This Qt's lists come from QImageReader, which loads the plugins");
    QCOMPARE(loadedPlugins(), QStringList());

    // The check sees a plugin that is loaded: QImageReader's own list loads them all
    if (imageFormatPlugins().isEmpty()) {
        if (!pluginDir.isEmpty())
            QFAIL("BOM_PLUGIN_DIR has no image format plugins");
        QSKIP("No image format plugins to load");
    }
    QImageReader::supportedImageFormats();
    QVERIFY(!loadedPlugins().isEmpty());
}

void ImageFormatsTests::listsMatchEagerLists_data()
{
    // One process can check one set of plugin folders: Qt's plugin loader keeps every folder it
    // has seen
    QTest::addColumn<bool>("isDeployedFolder");
    QTest::newRow("Qt's plugin folders") << false;
    QTest::newRow("BOM_PLUGIN_DIR") << true;
}

void ImageFormatsTests::listsMatchEagerLists()
{
    QFETCH(bool, isDeployedFolder);
    if (isDeployedFolder && pluginDir.isEmpty())
        QSKIP("Set BOM_PLUGIN_DIR to a deployed plugin folder to check it");
    if (!isDeployedFolder && !pluginDir.isEmpty())
        QSKIP("Checking BOM_PLUGIN_DIR instead");

    if (isDeployedFolder) {
        // An empty or broken deployment would match too, with QtGui's formats alone
        const QStringList builtIn = ImageFormats::builtInFormats().suffixes;
        QStringList fromPlugins =
                ImageFormats::formatsInPluginFolders({ pluginDir }, LoaderRules::forThisQt())
                        .suffixes;
        fromPlugins.erase(std::remove_if(fromPlugins.begin(), fromPlugins.end(),
                                         [&builtIn](const QString &suffix) {
                                             return builtIn.contains(suffix);
                                         }),
                          fromPlugins.end());
        QVERIFY2(!fromPlugins.isEmpty(),
                 "BOM_PLUGIN_DIR has no plugin adding a format QtGui doesn't have");
    }

    QStringList sorted = lazySuffixes;
    sorted.sort();
    sorted.removeDuplicates();
    QCOMPARE(lazySuffixes, sorted);
    sorted = lazyMimeTypes;
    sorted.sort();
    sorted.removeDuplicates();
    QCOMPARE(lazyMimeTypes, sorted);

    const QSet<QString> lazy(lazySuffixes.cbegin(), lazySuffixes.cend());
    for (const QString &suffix : lazy)
        QCOMPARE(suffix, suffix.toLower());
    QSet<QString> eager;
    const QList<QByteArray> formats = QImageReader::supportedImageFormats();
    for (const QByteArray &format : formats)
        eager << QString::fromLatin1(format).toLower();
    QVERIFY2(lazy == eager, qPrintable(describeDifference(lazy, eager)));

    const QSet<QString> lazyMime(lazyMimeTypes.cbegin(), lazyMimeTypes.cend());
    QSet<QString> eagerMime;
    const QList<QByteArray> mimeTypes = QImageReader::supportedMimeTypes();
    for (const QByteArray &mimeType : mimeTypes)
        eagerMime << QString::fromLatin1(mimeType);
    // Qt lists an empty one for a plugin key without a MIME type (qapng's), which names no file
    eagerMime.remove(QString());
    QVERIFY2(lazyMime == eagerMime, qPrintable(describeDifference(lazyMime, eagerMime)));
}

// Metadata as QPluginLoader::metaData() reads it from a plugin file
static QJsonObject
pluginMetaData(int qtVersion, const QJsonArray &keys, const QJsonArray &mimeTypes,
               const QString &iid = QStringLiteral(QImageIOHandlerFactoryInterface_iid),
               bool isDebug = false)
{
    QJsonObject metaData;
    metaData.insert(QStringLiteral("Keys"), keys);
    metaData.insert(QStringLiteral("MimeTypes"), mimeTypes);
    QJsonObject plugin;
    plugin.insert(QStringLiteral("IID"), iid);
    plugin.insert(QStringLiteral("version"), qtVersion);
    plugin.insert(QStringLiteral("debug"), isDebug);
    plugin.insert(QStringLiteral("MetaData"), metaData);
    return plugin;
}

// A plugin file in a folder; the name it leads to, when it is a symlink
static PluginFile pluginFile(const QString &fileName, const QJsonObject &metaData,
                             const QString &targetName = QString())
{
    const QString target = targetName.isEmpty() ? fileName : targetName;
    return { fileName, QStringLiteral("/plugins/") + target, metaData };
}

static int qtVersion(int major, int minor, int patch = 0)
{
    return (major << 16) | (minor << 8) | patch;
}

static LoaderRules rulesFor(int major, int minor, int patch)
{
    LoaderRules rules;
    rules.qtVersion = QVersionNumber(major, minor, patch);
    return rules;
}

void ImageFormatsTests::pluginFormats_data()
{
    QTest::addColumn<QList<PluginFile>>("plugins");
    QTest::addColumn<LoaderRules>("rules");
    QTest::addColumn<QStringList>("suffixes");
    QTest::addColumn<QStringList>("mimeTypes");

    const LoaderRules qt5 = rulesFor(5, 15, 2);
    const LoaderRules qt68 = rulesFor(6, 8, 3);
    const LoaderRules qt612 = rulesFor(6, 12, 0);
    const QJsonArray jpegKeys = { "jpg", "JPEG" };
    const QJsonArray jpegMimeTypes = { "image/jpeg", "image/jpeg" };
    const QStringList jpeg = { "jpeg", "jpg" };
    const QStringList jpegMime = { "image/jpeg" };
    const QStringList none;

    // Built for which Qt
    const auto jpegFor = [&](int version) {
        return QList<PluginFile>{ pluginFile("libqjpeg.dylib",
                                             pluginMetaData(version, jpegKeys, jpegMimeTypes)) };
    };
    QTest::newRow("this Qt") << jpegFor(qtVersion(6, 8)) << qt68 << jpeg << jpegMime;
    QTest::newRow("older minor version") << jpegFor(qtVersion(6, 7)) << qt68 << jpeg << jpegMime;
    QTest::newRow("newer minor version") << jpegFor(qtVersion(6, 9)) << qt68 << none << none;
    QTest::newRow("older major version") << jpegFor(qtVersion(5, 15)) << qt68 << none << none;
    QTest::newRow("newer major version") << jpegFor(qtVersion(7, 0)) << qt68 << none << none;
    QTest::newRow("no version") << jpegFor(0) << qt68 << none << none;
    QTest::newRow("another kind of plugin") << QList<PluginFile>{
        pluginFile("libqjpeg.dylib",
                   pluginMetaData(qtVersion(6, 8), jpegKeys, jpegMimeTypes,
                                  QStringLiteral("org.qt-project.Qt.QStyleFactoryInterface")))
    } << qt68 << none << none;

    // Each MIME type stays with the key at its position
    const QJsonArray oddKeys = { "", ".png", 5, "a b", "tif", "*", "x/y", "im24" };
    const QJsonArray oddMimeTypes = { "image/x-empty", "image/x-dot",       "image/x-number",
                                      "image/x-space", "image/tiff",        "image/x-star",
                                      "image/x-slash", "image/x-sun-raster" };
    QTest::newRow("malformed keys") << QList<PluginFile>{ pluginFile(
            "libqtest.dylib", pluginMetaData(qtVersion(6, 8), oddKeys, oddMimeTypes)) }
                                    << qt68 << QStringList{ "im24", "tif" }
                                    << QStringList{ "image/tiff", "image/x-sun-raster" };
    QTest::newRow("key without a MIME type") << QList<PluginFile>{
        pluginFile("libqapng.dylib", pluginMetaData(qtVersion(6, 8), { "apng" }, {}))
    } << qt68 << QStringList{ "apng" } << none;

    // The bundled build declares formats it has no decoder for
    const QJsonObject heif =
            pluginMetaData(qtVersion(6, 8), { "heif", "heic", "hej2", "avci" },
                           { "image/heif", "image/heif", "image/hej2k", "image/avci" });
    const QStringList heifScreened = { "heic", "heif" };
    const QStringList heifMimeScreened = { "image/heif" };
    QTest::newRow("kimageformats HEIF") << QList<PluginFile>{ pluginFile("kimg_heif.dylib", heif) }
                                        << qt68 << heifScreened << heifMimeScreened;
    QTest::newRow("kimageformats HEIF on Linux")
            << QList<PluginFile>{ pluginFile("kimg_heif.so", heif) } << qt68 << heifScreened
            << heifMimeScreened;
    QTest::newRow("kimageformats HEIF behind an alias met first")
            << QList<PluginFile>{ pluginFile("0-heif-alias.dylib", heif, "kimg_heif.dylib"),
                                  pluginFile("kimg_heif.dylib", heif) }
            << qt68 << heifScreened << heifMimeScreened;
    QTest::newRow("another HEIF plugin")
            << QList<PluginFile>{ pluginFile("libqmacheif.dylib", heif) } << qt68
            << QStringList{ "avci", "heic", "heif", "hej2" }
            << QStringList{ "image/avci", "image/heif", "image/hej2k" };

    // Two plugins for the same format: Qt uses the later one only if it takes a key
    const auto tga = [](int version, const QString &mimeType) {
        return pluginMetaData(version, { "tga" }, { mimeType });
    };
    const auto pair = [](const QJsonObject &first, const QJsonObject &second) {
        return QList<PluginFile>{ pluginFile("a.dylib", first), pluginFile("b.dylib", second) };
    };
    const QStringList tgaSuffix = { "tga" };
    const QStringList firstMime = { "image/x-tga" };
    const QStringList bothMime = { "image/x-targa", "image/x-tga" };
    QTest::newRow("Qt 5.15: the first plugin keeps its key") << pair(
            tga(qtVersion(5, 15, 2), "image/x-tga"), tga(qtVersion(5, 15, 2), "image/x-targa"))
                                                             << qt5 << tgaSuffix << firstMime;
    QTest::newRow("Qt 5.15: one new key keeps the whole later plugin")
            << pair(tga(qtVersion(5, 15, 2), "image/x-tga"),
                    pluginMetaData(qtVersion(5, 15, 2), { "tga", "icb" },
                                   { "image/x-targa", "image/x-icb" }))
            << qt5 << QStringList{ "icb", "tga" }
            << QStringList{ "image/x-icb", "image/x-targa", "image/x-tga" };
    QTest::newRow("Qt 5.15: one built for a newer patch gives its key up")
            << pair(tga(qtVersion(5, 15, 3), "image/x-tga"),
                    tga(qtVersion(5, 15, 2), "image/x-targa"))
            << qt5 << tgaSuffix << bothMime;
    QTest::newRow("Qt 6.8: the first plugin keeps its key")
            << pair(tga(qtVersion(6, 8), "image/x-tga"), tga(qtVersion(6, 8), "image/x-targa"))
            << qt68 << tgaSuffix << firstMime;
    QTest::newRow("Qt 6.8: even one built for an older Qt")
            << pair(tga(qtVersion(6, 6), "image/x-tga"), tga(qtVersion(6, 8), "image/x-targa"))
            << qt68 << tgaSuffix << firstMime;
    QTest::newRow("Qt 6.12: the first plugin built for this Qt keeps its key")
            << pair(tga(qtVersion(6, 12), "image/x-tga"), tga(qtVersion(6, 12), "image/x-targa"))
            << qt612 << tgaSuffix << firstMime;
    QTest::newRow("Qt 6.12: one built for this Qt takes it from an older one")
            << pair(tga(qtVersion(6, 8), "image/x-tga"), tga(qtVersion(6, 12), "image/x-targa"))
            << qt612 << tgaSuffix << bothMime;
    QTest::newRow("Qt 6.12: an older one doesn't take it from one for this Qt")
            << pair(tga(qtVersion(6, 12), "image/x-tga"), tga(qtVersion(6, 8), "image/x-targa"))
            << qt612 << tgaSuffix << firstMime;
    QTest::newRow("Qt 6.12: the newer of two older ones takes it")
            << pair(tga(qtVersion(6, 6), "image/x-tga"), tga(qtVersion(6, 8), "image/x-targa"))
            << qt612 << tgaSuffix << bothMime;
    QTest::newRow("Qt 6.12: the older of two older ones doesn't")
            << pair(tga(qtVersion(6, 8), "image/x-tga"), tga(qtVersion(6, 6), "image/x-targa"))
            << qt612 << tgaSuffix << firstMime;
    QTest::newRow("Qt 6.12: a debug one doesn't take it from a release one in a release Qt")
            << pair(tga(qtVersion(6, 8), "image/x-tga"),
                    pluginMetaData(qtVersion(6, 12), { "tga" }, { "image/x-targa" },
                                   QStringLiteral(QImageIOHandlerFactoryInterface_iid), true))
            << qt612 << tgaSuffix << firstMime;

    // Skipped by the file's name or build
    LoaderRules x86 = qt68;
    x86.skipsAvxCopies = true;
    const QList<PluginFile> avxCopy = { pluginFile(
            "libqjpeg.so.avx2", pluginMetaData(qtVersion(6, 8), jpegKeys, jpegMimeTypes)) };
    QTest::newRow("x86: an AVX2 copy") << avxCopy << x86 << none << none;
    QTest::newRow("elsewhere: a file named like an AVX2 copy")
            << avxCopy << qt68 << jpeg << jpegMime;

    LoaderRules qt5Mac = qt5;
    qt5Mac.skipsOtherBuildDylibs = true;
    const QJsonObject qt5Jpeg = pluginMetaData(qtVersion(5, 15, 2), jpegKeys, jpegMimeTypes);
    QTest::newRow("Qt 5 macOS: a debug dylib in a release Qt")
            << QList<PluginFile>{ pluginFile("libqjpeg_debug.dylib", qt5Jpeg) } << qt5Mac << none
            << none;
    QTest::newRow("Qt 5 macOS: a release dylib in a release Qt")
            << QList<PluginFile>{ pluginFile("libqjpeg.dylib", qt5Jpeg) } << qt5Mac << jpeg
            << jpegMime;
    LoaderRules qt5MacDebug = qt5Mac;
    qt5MacDebug.isDebugQt = true;
    QTest::newRow("Qt 5 macOS: a release dylib in a debug Qt")
            << QList<PluginFile>{ pluginFile("libqjpeg.dylib", qt5Jpeg) } << qt5MacDebug << none
            << none;

    LoaderRules msvc = qt68;
    msvc.needsSameDebugMode = true;
    const QList<PluginFile> debugJpeg = { pluginFile(
            "qjpegd.dll",
            pluginMetaData(qtVersion(6, 8), jpegKeys, jpegMimeTypes,
                           QStringLiteral(QImageIOHandlerFactoryInterface_iid), true)) };
    QTest::newRow("MSVC: a debug plugin in a release Qt") << debugJpeg << msvc << none << none;
    QTest::newRow("elsewhere: a debug plugin in a release Qt")
            << debugJpeg << qt68 << jpeg << jpegMime;
}

void ImageFormatsTests::pluginFormats()
{
    QFETCH(QList<PluginFile>, plugins);
    QFETCH(LoaderRules, rules);
    QFETCH(QStringList, suffixes);
    QFETCH(QStringList, mimeTypes);

    const ImageFormats::Formats formats = ImageFormats::pluginFormats(plugins, rules);
    QCOMPARE(formats.suffixes, suffixes);
    QCOMPARE(formats.mimeTypes, mimeTypes);
}

void ImageFormatsTests::aliasDoesNotBypassHeifScreen()
{
#ifdef Q_OS_WIN
    QSKIP("Needs symbolic links");
#else
    // A stand-in plugin with kimg_heif's keys, named kimg_heif, and a symlink to it under another
    // name in a plugin folder Qt looks in first
    const QString fakePlugin = QStringLiteral(FAKE_HEIF_PLUGIN);
    const QString suffix = QFileInfo(fakePlugin).suffix();
    QTemporaryDir aliasRoot;
    QTemporaryDir pluginRoot;
    QVERIFY(aliasRoot.isValid() && pluginRoot.isValid());
    QVERIFY(QDir(aliasRoot.path()).mkdir(QStringLiteral("imageformats")));
    QVERIFY(QDir(pluginRoot.path()).mkdir(QStringLiteral("imageformats")));
    const QString plugin = pluginRoot.path() + QStringLiteral("/imageformats/kimg_heif.") + suffix;
    QVERIFY(QFile::copy(fakePlugin, plugin));
    QVERIFY(QFile::link(plugin,
                        aliasRoot.path() + QStringLiteral("/imageformats/0-heif-alias.") + suffix));

    const ImageFormats::Formats formats = ImageFormats::formatsInPluginFolders(
            { aliasRoot.path(), pluginRoot.path() }, LoaderRules::forThisQt());
    QCOMPARE(formats.suffixes, QStringList({ "heic", "heif" }));
    QCOMPARE(formats.mimeTypes, QStringList({ "image/heif" }));

    // The same plugin as a file of another name keeps them: the screen goes by the file's name
    QTemporaryDir copyRoot;
    QVERIFY(copyRoot.isValid());
    QVERIFY(QDir(copyRoot.path()).mkdir(QStringLiteral("imageformats")));
    QVERIFY(QFile::copy(fakePlugin,
                        copyRoot.path() + QStringLiteral("/imageformats/0-heif-copy.") + suffix));
    const ImageFormats::Formats copied =
            ImageFormats::formatsInPluginFolders({ copyRoot.path() }, LoaderRules::forThisQt());
    QCOMPARE(copied.suffixes, QStringList({ "avci", "heic", "heif", "hej2" }));
#endif
}

void ImageFormatsTests::modeledQtVersions_data()
{
    QTest::addColumn<QVersionNumber>("qtVersion");
    QTest::addColumn<bool>("isModeled");
    QTest::newRow("5.14.2") << QVersionNumber(5, 14, 2) << false;
    QTest::newRow("5.15.2") << QVersionNumber(5, 15, 2) << true;
    QTest::newRow("6.0.0") << QVersionNumber(6, 0, 0) << false;
    QTest::newRow("6.4.0") << QVersionNumber(6, 4, 0) << false;
    QTest::newRow("6.7.3") << QVersionNumber(6, 7, 3) << false;
    QTest::newRow("6.8.0") << QVersionNumber(6, 8, 0) << true;
    QTest::newRow("6.8.3") << QVersionNumber(6, 8, 3) << true;
    QTest::newRow("6.12.0") << QVersionNumber(6, 12, 0) << true;
    QTest::newRow("7.0.0") << QVersionNumber(7, 0, 0) << false;
}

// The lists come from metadata only under the Qt versions Bom is built with
void ImageFormatsTests::modeledQtVersions()
{
    QFETCH(QVersionNumber, qtVersion);
    QFETCH(bool, isModeled);
    LoaderRules rules;
    rules.qtVersion = qtVersion;
    QCOMPARE(rules.isModeled(), isModeled);
}

// Qt's plugin folders are out of the library paths while one exists, and back as they were after
void ImageFormatsTests::qtReadsWithoutPluginsRestoresPaths()
{
    const QStringList paths = QCoreApplication::libraryPaths();
    QVERIFY(!paths.isEmpty());
    {
        const ImageFormats::QtReadsWithoutPlugins withoutPlugins;
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0)
        QCOMPARE(QCoreApplication::libraryPaths(), QStringList());
#else
        QCOMPARE(QCoreApplication::libraryPaths(), paths);
#endif
    }
    QCOMPARE(QCoreApplication::libraryPaths(), paths);
}

QTEST_GUILESS_MAIN(ImageFormatsTests)

#include "tst_imageformatstests.moc"
