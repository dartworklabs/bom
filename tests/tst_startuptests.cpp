#include "qvapplication.h"

#include <QtTest>
#include <QImageReader>
#include <QPluginLoader>

// Starting the app loads no image format plugin; they load when an image needs one. Qt before 6.9
// loads them all whenever it reads a PNG, and it reads one as it makes the app's menu bar (see
// ImageFormats::QtReadsWithoutPlugins). The app object is made in main(), as the app's own main()
// makes it, so the check sees what its constructor loaded.
class StartupTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void appStartLoadsNoImagePlugin();
    void readingPngLoadsPluginsBeforeQt69();

private:
    static QStringList imageFormatPlugins();
    static QStringList loadedPlugins();
};

void StartupTests::initTestCase()
{
    QVERIFY(qvApp->getMenuBar());
    if (imageFormatPlugins().isEmpty())
        QSKIP("No image format plugins in the library paths");
}

QStringList StartupTests::imageFormatPlugins()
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

QStringList StartupTests::loadedPlugins()
{
    QStringList loaded;
    const QStringList plugins = imageFormatPlugins();
    for (const QString &plugin : plugins) {
        if (QPluginLoader(plugin).isLoaded())
            loaded << QFileInfo(plugin).fileName();
    }
    return loaded;
}

void StartupTests::appStartLoadsNoImagePlugin()
{
    QCOMPARE(loadedPlugins(), QStringList());
}

// Why the menu bar is made without plugins: before Qt 6.9 reading a PNG loads them, which also
// shows that the check above sees a plugin that is loaded; from 6.9 it loads none
void StartupTests::readingPngLoadsPluginsBeforeQt69()
{
    QImageReader reader(QStringLiteral(":/images/checkmark.png"));
    QVERIFY(!reader.read().isNull());
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0)
    QVERIFY(!loadedPlugins().isEmpty());
#else
    QCOMPARE(loadedPlugins(), QStringList());
#endif
}

int main(int argc, char *argv[])
{
    // Settings of their own, apart from the installed app's
    QCoreApplication::setOrganizationName(QStringLiteral("dartworklabs-test"));
    QCoreApplication::setApplicationName(QStringLiteral("BomStartupTests"));
    QVApplication app(argc, argv);
    StartupTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_startuptests.moc"
