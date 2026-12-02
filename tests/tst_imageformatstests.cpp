#include "imageformats.h"

#include <QtTest>
#include <QImageReader>
#include <QPluginLoader>

// The formats Bom lists for its file dialog and folders come from the formats built into QtGui and
// each image format plugin's metadata, so listing them at startup loads no plugin; the lists must
// still be the ones QImageReader gives after loading every plugin
class ImageFormatsTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void listingLoadsNoPlugin();
    void extensionListMatchesEagerList();
    void mimeTypeListMatchesEagerList();

private:
    static QStringList imageFormatPlugins();
    static QStringList loadedPlugins();
    static QString describeDifference(const QSet<QString> &lazy, const QSet<QString> &eager);

    QStringList lazySuffixes;
    QStringList lazyMimeTypes;
};

void ImageFormatsTests::initTestCase()
{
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

void ImageFormatsTests::extensionListMatchesEagerList()
{
    QStringList sorted = lazySuffixes;
    sorted.sort();
    sorted.removeDuplicates();
    QCOMPARE(lazySuffixes, sorted);

    const QSet<QString> lazy(lazySuffixes.cbegin(), lazySuffixes.cend());
    for (const QString &suffix : lazy)
        QCOMPARE(suffix, suffix.toLower());
    QSet<QString> eager;
    const QList<QByteArray> formats = QImageReader::supportedImageFormats();
    for (const QByteArray &format : formats)
        eager << QString::fromLatin1(format).toLower();

    QVERIFY2(lazy == eager, qPrintable(describeDifference(lazy, eager)));
}

void ImageFormatsTests::mimeTypeListMatchesEagerList()
{
    QStringList sorted = lazyMimeTypes;
    sorted.sort();
    sorted.removeDuplicates();
    QCOMPARE(lazyMimeTypes, sorted);

    const QSet<QString> lazy(lazyMimeTypes.cbegin(), lazyMimeTypes.cend());
    QSet<QString> eager;
    const QList<QByteArray> mimeTypes = QImageReader::supportedMimeTypes();
    for (const QByteArray &mimeType : mimeTypes)
        eager << QString::fromLatin1(mimeType);
    // Qt lists an empty one for a plugin key without a MIME type (qapng's), which names no file
    eager.remove(QString());

    QVERIFY2(lazy == eager, qPrintable(describeDifference(lazy, eager)));
}

QTEST_GUILESS_MAIN(ImageFormatsTests)

#include "tst_imageformatstests.moc"
