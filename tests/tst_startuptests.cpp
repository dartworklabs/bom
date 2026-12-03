#include "qvapplication.h"

#include <QtTest>
#include <QImageReader>
#include <QImageWriter>
#include <QLibraryInfo>
#include <QPixmapCache>
#include <QPluginLoader>
#include <QStyle>
#include <QStyleFactory>
#include <QTemporaryDir>

#include <algorithm>

// On macOS, starting the app and opening its first window load no image format plugin; they load
// when an image needs one. Qt before 6.9 loads them all whenever it reads a PNG, and it reads one
// as it makes a menu bar (see ActionManager::buildMenuBar). The app object is made in main(), as
// the app's own main() makes it, so the first check sees what its constructor loaded.
//
// Runs offscreen with macOS's style, as on a Mac (QT_STYLE_OVERRIDE picks another one), and with
// settings in a temporary folder. To check the app's deployed plugins (the folder holding
// imageformats, such as Bom.app/Contents/PlugIns), set BOM_PLUGIN_DIR to it: the formats only its
// plugins read must then come from there.
class StartupTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void appStartLoadsNoImagePlugin();
    void firstWindowLoadsNoImagePlugin();
    void menuBarAfterIconLeavesCache();
    void pluginFormatReadsAfterStart_data();
    void pluginFormatReadsAfterStart();

private:
    static QString pluginDir();
    static QStringList imageFormatPlugins();
    static QStringList loadedPluginPaths();
    static QStringList loadedPlugins();
    static QString styleName();
    static bool isMacStyle();
    static MainWindow *openWindow();
    static void closeWindow(MainWindow *window);

    QTemporaryDir dir;
};

// Set in main(), before the app object: the style the run asks Qt for, and the ones Qt has
static QString requestedStyle;
static QStringList availableStyles;

static QString qtPluginDir()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QLibraryInfo::path(QLibraryInfo::PluginsPath);
#else
    return QLibraryInfo::location(QLibraryInfo::PluginsPath);
#endif
}

static QString deployedPluginDir()
{
    return qEnvironmentVariable("BOM_PLUGIN_DIR");
}

// The folder holding imageformats that the app was started with
QString StartupTests::pluginDir()
{
    const QString deployed = deployedPluginDir();
    return deployed.isEmpty() ? qtPluginDir() : deployed;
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

QStringList StartupTests::loadedPluginPaths()
{
    QStringList loaded;
    const QStringList plugins = imageFormatPlugins();
    for (const QString &plugin : plugins) {
        if (QPluginLoader(plugin).isLoaded())
            loaded << plugin;
    }
    return loaded;
}

QStringList StartupTests::loadedPlugins()
{
    QStringList loaded = loadedPluginPaths();
    for (QString &plugin : loaded)
        plugin = QFileInfo(plugin).fileName();
    return loaded;
}

QString StartupTests::styleName()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
    return QApplication::style()->name();
#else
    return QApplication::style()->objectName();
#endif
}

// macOS's style is named "macos" from Qt 6, "macintosh" in Qt 5; Qt 6 takes either
static bool isMacStyleName(const QString &name)
{
    return name.compare(QLatin1String("macos"), Qt::CaseInsensitive) == 0
            || name.compare(QLatin1String("macintosh"), Qt::CaseInsensitive) == 0;
}

bool StartupTests::isMacStyle()
{
    return isMacStyleName(styleName());
}

// As main() opens it after making the app object
MainWindow *StartupTests::openWindow()
{
    MainWindow *window = QVApplication::newWindow();
    if (!QTest::qWaitForWindowExposed(window))
        qWarning("The window wasn't exposed");
    // Let it paint
    QTest::qWait(100);
    return window;
}

void StartupTests::closeWindow(MainWindow *window)
{
    window->close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void StartupTests::initTestCase()
{
    QVERIFY(dir.isValid());
    QVERIFY(qvApp->getMenuBar());
    QGuiApplication::setQuitOnLastWindowClosed(false);

    // The style asked for is the one the app uses: Qt falls back to another one without a word
#ifdef Q_OS_MACOS
    QVERIFY2(!requestedStyle.isEmpty(),
             qPrintable(QStringLiteral("Qt has no macOS style under the names it has used "
                                       "(macos, macintosh); its styles: %1")
                                .arg(availableStyles.join(QLatin1String(", ")))));
#endif
    if (!requestedStyle.isEmpty()) {
        const bool isRequested = styleName().compare(requestedStyle, Qt::CaseInsensitive) == 0
                || (isMacStyleName(requestedStyle) && isMacStyle());
        QVERIFY2(isRequested,
                 qPrintable(QStringLiteral("Asked for the %1 style, but the app uses %2")
                                    .arg(requestedStyle, styleName())));
    }

    // The plugin paths are back after the app's menu bar, which is made without them on macOS
    QStringList libraryPaths;
    const QStringList paths = QCoreApplication::libraryPaths();
    for (const QString &path : paths)
        libraryPaths << QDir(path).canonicalPath();
    const QString expected = QDir(pluginDir()).canonicalPath();
    QVERIFY2(libraryPaths.contains(expected),
             qPrintable(QStringLiteral("%1 isn't in the library paths: %2")
                                .arg(expected, paths.join(QLatin1String(", ")))));
    if (imageFormatPlugins().isEmpty())
        QSKIP("No image format plugins in the library paths");
}

void StartupTests::appStartLoadsNoImagePlugin()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0) && !defined Q_OS_MACOS
    QSKIP("Bom avoids loading them for the app's menu bar on macOS only");
#endif
    QCOMPARE(loadedPlugins(), QStringList());
}

void StartupTests::firstWindowLoadsNoImagePlugin()
{
    MainWindow *window = openWindow();
    const QStringList loaded = loadedPlugins();
    closeWindow(window);
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0)
    // Other styles than macOS's read the icon again for the window's menu bar
    if (!isMacStyle()) {
        qInfo("With the %s style the first window loaded %d of %d image format plugins",
              qPrintable(styleName()), int(loaded.size()), int(imageFormatPlugins().size()));
        QSKIP("Only macOS's style keeps the menu bar's icon for the window's menu bar");
    }
#endif
    QCOMPARE(loaded, QStringList());
}

// Later menu bars take the icon from Qt's pixmap cache while it stays there. Qt trims unused
// entries from the cache when the app is idle; the window opened after that reads the icon again,
// which before Qt 6.9 loads every plugin, while from 6.9 Qt reads the PNG itself
void StartupTests::menuBarAfterIconLeavesCache()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0)
    if (!isMacStyle())
        QSKIP("Only macOS's style keeps the icon in the cache");
#endif
    // Nothing has loaded them yet, so what is loaded below, the window loaded
    const QStringList before = loadedPlugins();
    QCOMPARE(before, QStringList());

    QPixmapCache::clear();
    MainWindow *window = openWindow();
    const QStringList after = loadedPlugins();
    closeWindow(window);
#if QT_VERSION < QT_VERSION_CHECK(6, 9, 0)
    QVERIFY2(after.size() > before.size(), qPrintable(after.join(QLatin1String(", "))));
#else
    QCOMPARE(after, before);
#endif
}

void StartupTests::pluginFormatReadsAfterStart_data()
{
    QTest::addColumn<QString>("format");
    QTest::newRow("gif") << "gif";
    // From kimageformats, which the app's deployed plugins have
    QTest::newRow("avif") << "avif";
}

// Qt's image plugin loader, made for the app's menu bar while the paths were empty, finds the
// plugins once they are back. With BOM_PLUGIN_DIR, each format must come from a plugin there.
void StartupTests::pluginFormatReadsAfterStart()
{
    QFETCH(QString, format);
    const QString deployed = deployedPluginDir();
    const QString fileName = dir.filePath(QStringLiteral("image.") + format);
    QSize size;
    if (format == QLatin1String("gif")) {
        // 1 x 1; Qt can't write GIF
        static const unsigned char gif[] = { 'G',  'I',  'F',  '8',  '9',  'a',  0x01, 0x00, 0x01,
                                             0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff,
                                             0xff, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01,
                                             0x00, 0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3b };
        QFile file(fileName);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(reinterpret_cast<const char *>(gif), sizeof(gif)), qint64(sizeof(gif)));
        file.close();
        size = QSize(1, 1);
    } else {
        QImageWriter writer(fileName, format.toLatin1());
        if (!writer.canWrite()) {
            if (!deployed.isEmpty())
                QFAIL(qPrintable(QStringLiteral("No plugin in BOM_PLUGIN_DIR writes %1, which the "
                                                "app's kimageformats plugins do")
                                         .arg(format)));
            QSKIP("No plugin writes this format here; set BOM_PLUGIN_DIR to the app's plugins");
        }
        QImage image(16, 8, QImage::Format_RGB32);
        image.fill(qRgb(40, 120, 200));
        QVERIFY2(writer.write(image), qPrintable(writer.errorString()));
        size = image.size();
    }

    QImageReader reader(fileName);
    QCOMPARE(reader.format(), format.toLatin1());
    const QImage read = reader.read();
    QVERIFY2(!read.isNull(), qPrintable(reader.errorString()));
    QCOMPARE(read.size(), size);

    // A plugin for the format is loaded (which also shows that the checks above see one), from the
    // deployed folder when one is given
    const QString expectedDir = QDir(pluginDir() + QLatin1String("/imageformats")).canonicalPath();
    const QStringList loaded = loadedPluginPaths();
    const bool found = std::any_of(loaded.cbegin(), loaded.cend(), [&](const QString &plugin) {
        // The folder it is in, not where it leads if it is a symlink (as in Homebrew's Qt)
        const QFileInfo info(plugin);
        return info.fileName().contains(format)
                && QDir(info.absolutePath()).canonicalPath() == expectedDir;
    });
    QVERIFY2(found,
             qPrintable(QStringLiteral("No %1 plugin from %2 is loaded; loaded: %3")
                                .arg(format, expectedDir, loaded.join(QLatin1String(", ")))));
}

int main(int argc, char *argv[])
{
    // Settings of their own in a temporary folder, so stored recent files or update preferences
    // don't change what starting reads, and nothing is left behind
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("dartworklabs-test"));
    QCoreApplication::setApplicationName(QStringLiteral("BomStartupTests"));
    // The first window shows no welcome dialog
    QSettings().setValue(QStringLiteral("firstlaunch"), true);

    const QString deployed = deployedPluginDir();
    if (!deployed.isEmpty()) {
        // Qt's own too, for the offscreen platform
        QCoreApplication::setLibraryPaths({ deployed, qtPluginDir() });
    }

    // macOS's style, as on a Mac: "macos" from Qt 6, "macintosh" in Qt 5
    requestedStyle = qEnvironmentVariable("QT_STYLE_OVERRIDE");
#ifdef Q_OS_MACOS
    if (requestedStyle.isEmpty()) {
        availableStyles = QStyleFactory::keys();
        for (const char *name : { "macos", "macintosh" }) {
            if (availableStyles.contains(QLatin1String(name), Qt::CaseInsensitive)) {
                requestedStyle = QLatin1String(name);
                qputenv("QT_STYLE_OVERRIDE", name);
                break;
            }
        }
    }
#endif

    QVApplication app(argc, argv);
    StartupTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_startuptests.moc"
