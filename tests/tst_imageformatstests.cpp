#include "imageformats.h"

#include <QtTest>
#include <QImageIOPlugin>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QPluginLoader>
#include <QVersionNumber>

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
    QCOMPARE(loadedPlugins(), QStringList());

    // The check sees a plugin that is loaded: QImageReader's own list loads them all
    if (imageFormatPlugins().isEmpty())
        QSKIP("No image format plugins to load");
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
               const QString &iid = QStringLiteral(QImageIOHandlerFactoryInterface_iid))
{
    QJsonObject metaData;
    metaData.insert(QStringLiteral("Keys"), keys);
    metaData.insert(QStringLiteral("MimeTypes"), mimeTypes);
    QJsonObject plugin;
    plugin.insert(QStringLiteral("IID"), iid);
    plugin.insert(QStringLiteral("version"), qtVersion);
    plugin.insert(QStringLiteral("MetaData"), metaData);
    return plugin;
}

static int qtVersion(int major, int minor)
{
    return (major << 16) | (minor << 8);
}

void ImageFormatsTests::pluginFormats_data()
{
    QTest::addColumn<QJsonObject>("plugin");
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QStringList>("suffixes");
    QTest::addColumn<QStringList>("mimeTypes");

    const QVersionNumber qt = QLibraryInfo::version();
    const int major = qt.majorVersion();
    const int minor = qt.minorVersion();
    const QJsonArray jpegKeys = { "jpg", "JPEG" };
    const QJsonArray jpegMimeTypes = { "image/jpeg", "image/jpeg" };
    const QStringList jpegSuffixes = { "jpg", "jpeg" };
    const QStringList jpegMimeTypeList = { "image/jpeg", "image/jpeg" };

    QTest::newRow("this Qt") << pluginMetaData(qtVersion(major, minor), jpegKeys, jpegMimeTypes)
                             << "libqjpeg.dylib" << jpegSuffixes << jpegMimeTypeList;
    QTest::newRow("older minor version")
            << pluginMetaData(qtVersion(major, qMax(minor - 1, 0)), jpegKeys, jpegMimeTypes)
            << "libqjpeg.dylib" << jpegSuffixes << jpegMimeTypeList;
    QTest::newRow("newer minor version")
            << pluginMetaData(qtVersion(major, minor + 1), jpegKeys, jpegMimeTypes)
            << "libqjpeg.dylib" << QStringList() << QStringList();
    QTest::newRow("older major version")
            << pluginMetaData(qtVersion(major - 1, minor), jpegKeys, jpegMimeTypes)
            << "libqjpeg.dylib" << QStringList() << QStringList();
    QTest::newRow("newer major version")
            << pluginMetaData(qtVersion(major + 1, 0), jpegKeys, jpegMimeTypes) << "libqjpeg.dylib"
            << QStringList() << QStringList();
    QTest::newRow("no version") << pluginMetaData(0, jpegKeys, jpegMimeTypes) << "libqjpeg.dylib"
                                << QStringList() << QStringList();
    QTest::newRow("another kind of plugin")
            << pluginMetaData(qtVersion(major, minor), jpegKeys, jpegMimeTypes,
                              QStringLiteral("org.qt-project.Qt.QStyleFactoryInterface"))
            << "libqjpeg.dylib" << QStringList() << QStringList();

    // Each MIME type stays with the key at its position
    const QJsonArray oddKeys = { "", ".png", 5, "a b", "tif", "*", "x/y", "im24" };
    const QJsonArray oddMimeTypes = { "image/x-empty", "image/x-dot",       "image/x-number",
                                      "image/x-space", "image/tiff",        "image/x-star",
                                      "image/x-slash", "image/x-sun-raster" };
    QTest::newRow("malformed keys")
            << pluginMetaData(qtVersion(major, minor), oddKeys, oddMimeTypes) << "libqtest.dylib"
            << QStringList{ "tif", "im24" } << QStringList{ "image/tiff", "image/x-sun-raster" };
    QTest::newRow("key without a MIME type")
            << pluginMetaData(qtVersion(major, minor), { "apng" }, {}) << "libqapng.dylib"
            << QStringList{ "apng" } << QStringList();

    // The bundled build declares formats it has no decoder for
    const QJsonArray heifKeys = { "heif", "heic", "hej2", "avci" };
    const QJsonArray heifMimeTypes = { "image/heif", "image/heif", "image/hej2k", "image/avci" };
    QTest::newRow("kimageformats HEIF")
            << pluginMetaData(qtVersion(major, minor), heifKeys, heifMimeTypes) << "kimg_heif.dylib"
            << QStringList{ "heif", "heic" } << QStringList{ "image/heif", "image/heif" };
    QTest::newRow("kimageformats HEIF on Linux")
            << pluginMetaData(qtVersion(major, minor), heifKeys, heifMimeTypes) << "kimg_heif.so"
            << QStringList{ "heif", "heic" } << QStringList{ "image/heif", "image/heif" };
    QTest::newRow("another HEIF plugin")
            << pluginMetaData(qtVersion(major, minor), heifKeys, heifMimeTypes)
            << "libqmacheif.dylib" << QStringList{ "heif", "heic", "hej2", "avci" }
            << QStringList{ "image/heif", "image/heif", "image/hej2k", "image/avci" };
}

void ImageFormatsTests::pluginFormats()
{
    QFETCH(QJsonObject, plugin);
    QFETCH(QString, fileName);
    QFETCH(QStringList, suffixes);
    QFETCH(QStringList, mimeTypes);

    const ImageFormats::PluginFormats formats = ImageFormats::pluginFormats(plugin, fileName);
    QCOMPARE(formats.suffixes, suffixes);
    QCOMPARE(formats.mimeTypes, mimeTypes);
}

QTEST_GUILESS_MAIN(ImageFormatsTests)

#include "tst_imageformatstests.moc"
