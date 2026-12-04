#include <QtTest>

#include "actionmanager.h"
#include "bomcontrolbar.h"
#include "bomglyphs.h"
#include "bominfopanel.h"
#include "mainwindow.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"
#include "bomrenamewindow.h"
#include "qvoptionsdialog.h"
#include "shortcutmanager.h"

#include <QAbstractButton>
#include <QContextMenuEvent>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMovie>
#include <QPainter>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTranslator>

#include <functional>

// Bom's default shortcuts and right-click menus (spec §6.10, §6.12): fewer keys that change the
// photo, rotating as in Preview, a user's own shortcuts kept; a short menu on a photo and on the
// empty window. Offscreen, without the Cocoa functions, with settings in a temporary INI file.
class ShortcutMenuTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void defaultsTable();
    void defaultsOnEveryKeyboardScheme_data();
    void defaultsOnEveryKeyboardScheme();
    void keptDefaultsMove_data();
    void keptDefaultsMove();
    void keptDefaultsMoveOnce();
    void reloadMovesOnEveryKeyboardScheme_data();
    void reloadMovesOnEveryKeyboardScheme();
    void clearedStaysClearedOnEveryKeyboardScheme_data();
    void clearedStaysClearedOnEveryKeyboardScheme();
    void userKeyWinsOverNewDefault();
    void advancedSettingsListsNewDefaults();
    void barTooltipsFollowShortcuts();
    void photoMenu();
    void animatedPhotoMenu();
    void emptyWindowMenu();
    void photoMenuItemsDoTheirActions();
    void animationItemsDoTheirActions();
    void pauseFollowsTheAnimationShown();
    void emptyMenuItemsDoTheirActions();
    void shareFromMenuPointsAtTheClick();
    void renderContextMenus();

private:
    // The shortcut's entry in a list, or a default one with an empty name
    static ShortcutManager::SShortcut entry(const QList<ShortcutManager::SShortcut> &list,
                                            const QString &name);
    static QString key(const QKeySequence &sequence) { return sequence.toString(); }

    // A menu's visible items by key, "-" for a separator
    static QStringList visibleKeys(const QMenu *menu);
    // A shown window, and one with a file open in it
    static MainWindow *showWindow();
    static bool openFile(MainWindow *window, const QString &path);
    static void closeWindow(MainWindow *window);
    // Right-clicks the window at point (its centre by default); returns the menu that popped up
    static QMenu *rightClick(MainWindow *window, QPoint point = QPoint());
    static QAction *actionIn(const QMenu *menu, const QString &key);

    QString writePhoto(const QString &name, const QSize &size = QSize(64, 48));
    QString writeAnimation(const QString &name);

    QTemporaryDir dataDir;
};

namespace {

// A visible popup menu, if there is one
QMenu *visibleMenu()
{
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *menu = qobject_cast<QMenu *>(widget)) {
            if (menu->isVisible())
                return menu;
        }
    }
    return nullptr;
}

void closeMenus()
{
    while (QMenu *menu = visibleMenu())
        menu->close();
}

// Two frames of one pixel each, red then blue, looping: the smallest animated GIF
QByteArray twoFrameGif()
{
    static const unsigned char bytes[] = {
        'G', 'I', 'F', '8', '9', 'a', 0x01, 0x00, 0x01, 0x00, 0x80, 0x00, 0x00,
        // Global colours: red, blue
        0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
        // Loop forever
        0x21, 0xFF, 0x0B, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 0x03, 0x01, 0x00,
        0x00, 0x00,
        // Frame 1: 1/10 s, colour 0
        0x21, 0xF9, 0x04, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
        0x01, 0x00, 0x00, 0x02, 0x02, 0x44, 0x01, 0x00,
        // Frame 2: 1/10 s, colour 1
        0x21, 0xF9, 0x04, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
        0x01, 0x00, 0x00, 0x02, 0x02, 0x4C, 0x01, 0x00,
        // End
        0x3B
    };
    return QByteArray(reinterpret_cast<const char *>(bytes), int(sizeof(bytes)));
}

// Qt's keys for the standard keys the defaults use, by keyboard scheme (Qt 6.8's
// qplatformtheme.cpp; GNOME and KDE also get the X11 keys)
ShortcutManager::KeyBindings schemeBindings(const QString &scheme)
{
    return [scheme](QKeySequence::StandardKey standardKey) -> QList<QKeySequence> {
        const bool mac = scheme == QLatin1String("mac");
        const bool windows = scheme == QLatin1String("windows");
        const bool gnome = scheme == QLatin1String("gnome");
        const bool kde = scheme == QLatin1String("kde");
        const bool x11 = scheme == QLatin1String("x11") || gnome || kde;
        QList<QKeySequence> keys;
        switch (standardKey) {
        case QKeySequence::Open:
            keys << QKeySequence(Qt::CTRL | Qt::Key_O);
            break;
        case QKeySequence::Save:
            keys << QKeySequence(Qt::CTRL | Qt::Key_S);
            break;
        case QKeySequence::New:
            keys << QKeySequence(Qt::CTRL | Qt::Key_N);
            break;
        case QKeySequence::Refresh:
            if (mac || gnome)
                keys << QKeySequence(Qt::CTRL | Qt::Key_R);
            if (windows || x11)
                keys << QKeySequence(Qt::Key_F5);
            break;
        case QKeySequence::Undo:
            keys << QKeySequence(Qt::CTRL | Qt::Key_Z);
            if (windows)
                keys << QKeySequence(Qt::ALT | Qt::Key_Backspace);
            if (x11)
                keys << QKeySequence(Qt::Key_F14);
            break;
        case QKeySequence::Copy:
            keys << QKeySequence(Qt::CTRL | Qt::Key_C);
            if (windows || x11)
                keys << QKeySequence(Qt::CTRL | Qt::Key_Insert);
            if (x11)
                keys << QKeySequence(Qt::Key_F16);
            break;
        case QKeySequence::Paste:
            keys << QKeySequence(Qt::CTRL | Qt::Key_V);
            if (x11)
                keys << QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Insert)
                     << QKeySequence(Qt::Key_F18);
            if (windows || x11)
                keys << QKeySequence(Qt::SHIFT | Qt::Key_Insert);
            if (mac)
                keys << QKeySequence(Qt::META | Qt::Key_Y);
            break;
        case QKeySequence::Delete:
            keys << QKeySequence(Qt::Key_Delete);
            if (x11)
                keys << QKeySequence(Qt::CTRL | Qt::Key_D);
            if (mac)
                keys << QKeySequence(Qt::META | Qt::Key_D);
            break;
        case QKeySequence::ZoomIn:
            keys << QKeySequence(Qt::CTRL | Qt::Key_Plus);
            break;
        case QKeySequence::ZoomOut:
            keys << QKeySequence(Qt::CTRL | Qt::Key_Minus);
            break;
        case QKeySequence::Preferences:
            if (mac)
                keys << QKeySequence(Qt::CTRL | Qt::Key_Comma);
            break;
        case QKeySequence::Quit:
            if (!windows)
                keys << QKeySequence(Qt::CTRL | Qt::Key_Q);
            break;
        case QKeySequence::FullScreen:
            if (mac)
                keys << QKeySequence(Qt::META | Qt::CTRL | Qt::Key_F);
            if (gnome)
                keys << QKeySequence(Qt::CTRL | Qt::Key_F11);
            if (windows || kde)
                keys << QKeySequence(Qt::Key_F11);
            if (windows)
                keys << QKeySequence(Qt::ALT | Qt::Key_Enter);
            if (kde)
                keys << QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F);
            break;
        default:
            break;
        }
        return keys;
    };
}

} // namespace

ShortcutManager::SShortcut ShortcutMenuTests::entry(const QList<ShortcutManager::SShortcut> &list,
                                                    const QString &name)
{
    for (const auto &shortcut : list) {
        if (shortcut.name == name)
            return shortcut;
    }
    return {};
}

QStringList ShortcutMenuTests::visibleKeys(const QMenu *menu)
{
    QStringList keys;
    const auto actions = menu->actions();
    for (const QAction *action : actions) {
        if (!action->isVisible())
            continue;
        keys << (action->isSeparator() ? QStringLiteral("-") : ActionManager::actionKey(action));
    }
    return keys;
}

MainWindow *ShortcutMenuTests::showWindow()
{
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        return nullptr;
    return window;
}

bool ShortcutMenuTests::openFile(MainWindow *window, const QString &path)
{
    window->openFile(path);
    return QTest::qWaitFor(
            [&]() {
                return window->getIsPixmapLoaded()
                        && window->getCurrentFileDetails().fileInfo.absoluteFilePath()
                        == QFileInfo(path).absoluteFilePath();
            },
            5000);
}

void ShortcutMenuTests::closeWindow(MainWindow *window)
{
    closeMenus();
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

QMenu *ShortcutMenuTests::rightClick(MainWindow *window, QPoint point)
{
    if (point.isNull())
        point = window->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, window->mapToGlobal(point));
    QCoreApplication::sendEvent(window, &event);
    QMenu *menu = nullptr;
    if (!QTest::qWaitFor([&]() { return (menu = visibleMenu()) != nullptr; }, 2000))
        return nullptr;
    return menu;
}

QAction *ShortcutMenuTests::actionIn(const QMenu *menu, const QString &key)
{
    const auto actions = menu->actions();
    for (QAction *action : actions) {
        if (!action->isSeparator() && ActionManager::actionKey(action) == key)
            return action;
    }
    return nullptr;
}

QString ShortcutMenuTests::writePhoto(const QString &name, const QSize &size)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor("#7FA6C9"));
    const QString path = dataDir.filePath(name);
    return image.save(path) ? path : QString();
}

QString ShortcutMenuTests::writeAnimation(const QString &name)
{
    const QString path = dataDir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(twoFrameGif()) < 0)
        return {};
    return path;
}

void ShortcutMenuTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
    // The app checked the saved shortcuts once as it started
    QCOMPARE(settings.value(ShortcutManager::defaultsVersionKey).toInt(),
             ShortcutManager::defaultsVersion);
}

void ShortcutMenuTests::init()
{
    QSettings settings;
    settings.remove("shortcuts");
    settings.beginGroup("options");
    // There is no display to ask for a color space; deleting asks first
    settings.setValue("colorspaceconversion", 2);
    settings.setValue("askdelete", true);
    settings.endGroup();
    // Opening starts in the test's folder, not the home folder
    settings.setValue("recents/lastFileDialogDir", dataDir.path());
    qvApp->getSettingsManager().loadSettings();
    qvApp->getShortcutManager().updateShortcuts();
}

void ShortcutMenuTests::cleanup()
{
    closeMenus();
    {
        QSettings settings;
        settings.remove("shortcuts");
        settings.setValue(ShortcutManager::defaultsVersionKey, ShortcutManager::defaultsVersion);
    }
    qvApp->getShortcutManager().updateShortcuts();
}

void ShortcutMenuTests::defaultsTable()
{
    const auto &list = qvApp->getShortcutManager().getShortcutsList();
    const auto &actionManager = qvApp->getActionManager();
    const QString ctrlR = key(Qt::CTRL | Qt::Key_R);

    // New: rotating as in Preview, F for full screen (and the platform's full screen keys)
    QCOMPARE(entry(list, "rotateright").defaultShortcuts, QStringList(ctrlR));
    QCOMPARE(entry(list, "rotateleft").defaultShortcuts, QStringList(key(Qt::CTRL | Qt::Key_L)));
    QStringList fullScreen = QStringList(key(Qt::Key_F))
            + ShortcutManager::keyBindingsToStringList(QKeySequence::FullScreen);
#ifdef Q_OS_WIN
    fullScreen << key(Qt::ALT | Qt::Key_Return);
#elif defined Q_OS_UNIX && !defined Q_OS_MACOS
    if (fullScreen.contains(key(Qt::CTRL | Qt::Key_F11)) && !fullScreen.contains(key(Qt::Key_F11)))
        fullScreen << key(Qt::Key_F11);
#endif
    QCOMPARE(entry(list, "fullscreen").defaultShortcuts, fullScreen);
    QCOMPARE(entry(list, "fullscreen").readableName, QStringLiteral("Full Screen"));

    // Rename keeps Cmd+Return and F2; Reload loses Ctrl+R where the platform gave it that, and
    // has Shift+Cmd+R on macOS
    QCOMPARE(entry(list, "rename").defaultShortcuts,
             QStringList({ key(Qt::CTRL | Qt::Key_Return), key(Qt::Key_F2) }));
    QStringList reload = ShortcutManager::keyBindingsToStringList(QKeySequence::Refresh);
    reload.removeAll(ctrlR);
#ifdef Q_OS_MACOS
    reload << key(Qt::CTRL | Qt::SHIFT | Qt::Key_R);
    QVERIFY(actionManager.getAction("reloadfile")
                    ->shortcuts()
                    .contains(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R)));
#endif
    QCOMPARE(entry(list, "reloadfile").defaultShortcuts, reload);

    // In the menus only, and assignable in Advanced Settings: the flips, Random, Share
    for (const char *name : { "mirror", "flip", "randomfile", "share" }) {
        const auto shortcut = entry(list, name);
        QVERIFY2(!shortcut.name.isEmpty(), name);
        QVERIFY2(shortcut.editable, name);
        QVERIFY2(shortcut.defaultShortcuts.isEmpty(), name);
    }
    QCOMPARE(entry(list, "share").readableName, QStringLiteral("Share"));

    // The actions have them
    const auto shortcutsOf = [&actionManager](const char *name) {
        return actionManager.getAction(name)->shortcuts();
    };
    QCOMPARE(shortcutsOf("rotateright"),
             QList<QKeySequence>({ QKeySequence(Qt::CTRL | Qt::Key_R) }));
    QCOMPARE(shortcutsOf("rotateleft"),
             QList<QKeySequence>({ QKeySequence(Qt::CTRL | Qt::Key_L) }));
    QCOMPARE(shortcutsOf("fullscreen").value(0), QKeySequence(Qt::Key_F));
    for (const char *name : { "mirror", "flip", "randomfile", "share" })
        QVERIFY2(shortcutsOf(name).isEmpty(), name);

    // The old keys that changed the photo are no action's now, and F only full screen's
    const QList<QKeySequence> removed = { QKeySequence(Qt::Key_Up), QKeySequence(Qt::Key_Down),
                                          QKeySequence(Qt::Key_R),
                                          QKeySequence(Qt::CTRL | Qt::Key_F) };
    const auto &library = actionManager.getActionLibrary();
    for (auto it = library.cbegin(); it != library.cend(); ++it) {
        for (const QKeySequence &sequence : removed)
            QVERIFY2(!it.value()->shortcuts().contains(sequence), qPrintable(it.key()));
        if (it.key() != QLatin1String("fullscreen"))
            QVERIFY2(!it.value()->shortcuts().contains(QKeySequence(Qt::Key_F)),
                     qPrintable(it.key()));
    }

    // No key is the default of two items
    QHash<QString, QString> owners;
    for (const auto &shortcut : list) {
        for (const QString &sequence : shortcut.defaultShortcuts) {
            QVERIFY2(!owners.contains(sequence),
                     qPrintable(sequence + ": " + owners.value(sequence) + ", " + shortcut.name));
            owners.insert(sequence, shortcut.name);
        }
    }
}

void ShortcutMenuTests::defaultsOnEveryKeyboardScheme_data()
{
    QTest::addColumn<QString>("scheme");
    // Reload's keys from the scheme (Shift+Cmd+R comes on top in macOS builds)
    QTest::addColumn<QStringList>("reload");
    QTest::addColumn<QStringList>("fullScreen");
    const QString f = key(Qt::Key_F);
    const QString f5 = key(Qt::Key_F5);
    QTest::newRow("macOS") << "mac" << QStringList()
                           << QStringList({ f, key(Qt::META | Qt::CTRL | Qt::Key_F) });
    QTest::newRow("Windows") << "windows" << QStringList(f5)
                             << QStringList({ f, key(Qt::Key_F11), key(Qt::ALT | Qt::Key_Enter) });
    QTest::newRow("X11") << "x11" << QStringList(f5) << QStringList(f);
    QTest::newRow("GNOME") << "gnome" << QStringList(f5)
                           << QStringList({ f, key(Qt::CTRL | Qt::Key_F11) });
    QTest::newRow("KDE") << "kde" << QStringList(f5)
                         << QStringList(
                                    { f, key(Qt::Key_F11), key(Qt::CTRL | Qt::SHIFT | Qt::Key_F) });
}

void ShortcutMenuTests::defaultsOnEveryKeyboardScheme()
{
    QFETCH(QString, scheme);
    QFETCH(QStringList, reload);
    QFETCH(QStringList, fullScreen);

    // Each platform's keys for the standard keys: Reload doesn't keep Cmd+R (macOS) or Ctrl+R
    // (GNOME), which rotate right, and no key is the default of two items
    const auto previous = ShortcutManager::setKeyBindings(schemeBindings(scheme));
    QList<ShortcutManager::SShortcut> list;
    {
        ShortcutManager manager;
        list = manager.getShortcutsList();
    }
    ShortcutManager::setKeyBindings(previous);
    qvApp->getShortcutManager().updateShortcuts();

    QStringList expectedReload = reload;
#ifdef Q_OS_MACOS
    expectedReload << key(Qt::CTRL | Qt::SHIFT | Qt::Key_R);
#endif
    QCOMPARE(entry(list, "reloadfile").defaultShortcuts, expectedReload);
    QStringList expectedFullScreen = fullScreen;
#ifdef Q_OS_WIN
    expectedFullScreen << key(Qt::ALT | Qt::Key_Return);
#elif defined Q_OS_UNIX && !defined Q_OS_MACOS
    if (scheme == QLatin1String("gnome"))
        expectedFullScreen << key(Qt::Key_F11);
#endif
    QCOMPARE(entry(list, "fullscreen").defaultShortcuts, expectedFullScreen);
    QCOMPARE(entry(list, "rotateright").defaultShortcuts, QStringList(key(Qt::CTRL | Qt::Key_R)));
    QCOMPARE(entry(list, "rename").defaultShortcuts,
             QStringList({ key(Qt::CTRL | Qt::Key_Return), key(Qt::Key_F2) }));
    QHash<QString, QString> owners;
    for (const auto &shortcut : list) {
        for (const QString &sequence : shortcut.defaultShortcuts) {
            QVERIFY2(!owners.contains(sequence),
                     qPrintable(sequence + ": " + owners.value(sequence) + ", " + shortcut.name));
            owners.insert(sequence, shortcut.name);
        }
    }
}

void ShortcutMenuTests::keptDefaultsMove_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QVariant>("saved");
    // Removed from the settings: the user kept the old default, so it follows the new one
    QTest::addColumn<bool>("forgotten");
    QTest::addColumn<QStringList>("inUse");

    const QString ctrlR = key(Qt::CTRL | Qt::Key_R);
    const QStringList refresh = ShortcutManager::keyBindingsToStringList(QKeySequence::Refresh);
    QStringList newReload = refresh;
    newReload.removeAll(ctrlR);
#ifdef Q_OS_MACOS
    newReload << key(Qt::CTRL | Qt::SHIFT | Qt::Key_R);
#endif
    QStringList oldRename = { key(Qt::CTRL | Qt::Key_Return), key(Qt::Key_F2) };
    if (!refresh.contains(ctrlR))
        oldRename << ctrlR;
    const QStringList fullScreenKeys =
            ShortcutManager::keyBindingsToStringList(QKeySequence::FullScreen);
    QStringList oldFullScreen = fullScreenKeys;
    QStringList newFullScreen = QStringList(key(Qt::Key_F)) + fullScreenKeys;
#ifdef Q_OS_WIN
    oldFullScreen << key(Qt::ALT | Qt::Key_Return);
    newFullScreen << key(Qt::ALT | Qt::Key_Return);
#elif defined Q_OS_UNIX && !defined Q_OS_MACOS
    if (fullScreenKeys.contains(key(Qt::CTRL | Qt::Key_F11))
        && !fullScreenKeys.contains(key(Qt::Key_F11))) {
        oldFullScreen << key(Qt::Key_F11);
        newFullScreen << key(Qt::Key_F11);
    }
#endif

    // Saved by an older version, which saved every shortcut: the old defaults
    QTest::newRow("Rotate Right kept Up") << "rotateright" << QVariant(QStringList(key(Qt::Key_Up)))
                                          << true << QStringList(ctrlR);
    QTest::newRow("Rotate Left kept Down")
            << "rotateleft" << QVariant(QStringList(key(Qt::Key_Down))) << true
            << QStringList(key(Qt::CTRL | Qt::Key_L));
    QTest::newRow("Flip Horizontal kept F")
            << "mirror" << QVariant(QStringList(key(Qt::Key_F))) << true << QStringList();
    QTest::newRow("Flip Vertical kept Ctrl+F")
            << "flip" << QVariant(QStringList(key(Qt::CTRL | Qt::Key_F))) << true << QStringList();
    QTest::newRow("Random kept R")
            << "randomfile" << QVariant(QStringList(key(Qt::Key_R))) << true << QStringList();
    QTest::newRow("Rename kept its keys")
            << "rename" << QVariant(oldRename) << true
            << QStringList({ key(Qt::CTRL | Qt::Key_Return), key(Qt::Key_F2) });
    // (where the platform had no keys for them, what is saved is empty: cleared, so it stays)
    QTest::newRow("Reload kept its keys") << "reloadfile" << QVariant(refresh) << !refresh.isEmpty()
                                          << (refresh.isEmpty() ? refresh : newReload);
    QTest::newRow("Full Screen kept its keys")
            << "fullscreen" << QVariant(oldFullScreen) << !oldFullScreen.isEmpty()
            << (oldFullScreen.isEmpty() ? oldFullScreen : newFullScreen);
    // Cleared by the user: stays cleared, F doesn't come back
    QTest::newRow("Full Screen cleared (no keys)")
            << "fullscreen" << QVariant(QStringList()) << false << QStringList();
    QTest::newRow("Full Screen cleared (an empty key)")
            << "fullscreen" << QVariant(QStringList(QString())) << false << QStringList(QString());

    // The user's own: stays, also where it holds an old default among others, and cleared ones
    QTest::newRow("Rotate Right of the user's")
            << "rotateright" << QVariant(QStringList(key(Qt::CTRL | Qt::ALT | Qt::Key_R))) << false
            << QStringList(key(Qt::CTRL | Qt::ALT | Qt::Key_R));
    QTest::newRow("Rotate Right with Up and more")
            << "rotateright" << QVariant(QStringList({ key(Qt::Key_Up), key(Qt::Key_Right) }))
            << false << QStringList({ key(Qt::Key_Up), key(Qt::Key_Right) });
    QTest::newRow("Flip Horizontal of the user's")
            << "mirror" << QVariant(QStringList(key(Qt::SHIFT | Qt::Key_H))) << false
            << QStringList(key(Qt::SHIFT | Qt::Key_H));
    QTest::newRow("Random cleared (an empty key)")
            << "randomfile" << QVariant(QStringList(QString())) << false << QStringList(QString());
    QTest::newRow("Rotate Left cleared (no keys)")
            << "rotateleft" << QVariant(QStringList()) << false << QStringList();
    QTest::newRow("Rename without Ctrl+Return")
            << "rename" << QVariant(QStringList(key(Qt::Key_F2))) << false
            << QStringList(key(Qt::Key_F2));
    // A shortcut whose default didn't change is left as it is, even when it is the default
    QTest::newRow("Zoom In saved as its default")
            << "zoomin"
            << QVariant(entry(qvApp->getShortcutManager().getShortcutsList(), "zoomin")
                                .defaultShortcuts)
            << false
            << entry(qvApp->getShortcutManager().getShortcutsList(), "zoomin").defaultShortcuts;
}

void ShortcutMenuTests::keptDefaultsMove()
{
    QFETCH(QString, name);
    QFETCH(QVariant, saved);
    QFETCH(bool, forgotten);
    QFETCH(QStringList, inUse);

    // As an older version left them: no record of the check, every shortcut saved
    {
        QSettings settings;
        settings.remove(ShortcutManager::defaultsVersionKey);
        settings.setValue("shortcuts/" + name, saved);
    }
    QStringList shortcuts;
    {
        ShortcutManager manager;
        shortcuts = entry(manager.getShortcutsList(), name).shortcuts;
    }

    QSettings settings;
    QCOMPARE(settings.value(ShortcutManager::defaultsVersionKey).toInt(),
             ShortcutManager::defaultsVersion);
    QCOMPARE(!settings.contains("shortcuts/" + name), forgotten);
    if (!forgotten)
        QCOMPARE(settings.value("shortcuts/" + name).toStringList(), saved.toStringList());
    QCOMPARE(shortcuts, inUse);

    // and the app's actions follow
    qvApp->getShortcutManager().updateShortcuts();
    QList<QKeySequence> sequences;
    const QStringList &inUseKeys = inUse;
    for (const QString &sequence : inUseKeys) {
        if (!sequence.isEmpty())
            sequences << QKeySequence::fromString(sequence);
    }
    QList<QKeySequence> actionSequences = qvApp->getActionManager().getAction(name)->shortcuts();
    actionSequences.removeAll(QKeySequence());
    QCOMPARE(actionSequences, sequences);
}

void ShortcutMenuTests::keptDefaultsMoveOnce()
{
    // After the check, Up chosen again for Rotate Right (Advanced Settings saves it) is the user's
    {
        QSettings settings;
        settings.setValue("shortcuts/rotateright", QStringList(key(Qt::Key_Up)));
    }
    {
        ShortcutManager manager;
        QCOMPARE(entry(manager.getShortcutsList(), "rotateright").shortcuts,
                 QStringList(key(Qt::Key_Up)));
    }
    QSettings settings;
    QCOMPARE(settings.value("shortcuts/rotateright").toStringList(), QStringList(key(Qt::Key_Up)));
}

void ShortcutMenuTests::reloadMovesOnEveryKeyboardScheme_data()
{
    QTest::addColumn<QString>("scheme");
    // What an older version saved: the scheme's Refresh keys
    QTest::addColumn<QStringList>("saved");
    // Reload's new default in this build
    QTest::addColumn<QStringList>("inUse");
    const QString ctrlR = key(Qt::CTRL | Qt::Key_R);
    const QString f5 = key(Qt::Key_F5);
    QStringList shiftCtrlR;
#ifdef Q_OS_MACOS
    shiftCtrlR << key(Qt::CTRL | Qt::SHIFT | Qt::Key_R);
#endif
    // macOS: the old Cmd+R moves to Shift+Cmd+R
    QTest::newRow("macOS, Cmd+R") << "mac" << QStringList(ctrlR) << shiftCtrlR;
    QTest::newRow("GNOME, Ctrl+R and F5")
            << "gnome" << QStringList({ ctrlR, f5 }) << QStringList(f5) + shiftCtrlR;
    for (const char *scheme : { "windows", "x11", "kde" })
        QTest::addRow("%s, F5", scheme)
                << scheme << QStringList(f5) << QStringList(f5) + shiftCtrlR;
}

void ShortcutMenuTests::reloadMovesOnEveryKeyboardScheme()
{
    QFETCH(QString, scheme);
    QFETCH(QStringList, saved);
    QFETCH(QStringList, inUse);

    {
        QSettings settings;
        settings.remove(ShortcutManager::defaultsVersionKey);
        settings.setValue("shortcuts/reloadfile", saved);
    }
    const auto previous = ShortcutManager::setKeyBindings(schemeBindings(scheme));
    QList<ShortcutManager::SShortcut> list;
    {
        ShortcutManager manager;
        list = manager.getShortcutsList();
    }
    ShortcutManager::setKeyBindings(previous);

    // Forgotten, so Reload follows its new default, which no other item has
    QVERIFY(!QSettings().contains("shortcuts/reloadfile"));
    QCOMPARE(entry(list, "reloadfile").shortcuts, inUse);
    for (const auto &shortcut : list) {
        if (shortcut.name == QLatin1String("reloadfile"))
            continue;
        for (const QString &sequence : inUse)
            QVERIFY2(!shortcut.defaultShortcuts.contains(sequence), qPrintable(shortcut.name));
    }
}

void ShortcutMenuTests::clearedStaysClearedOnEveryKeyboardScheme_data()
{
    QTest::addColumn<QString>("scheme");
    QTest::addColumn<QString>("name");
    QTest::addColumn<QStringList>("cleared");
    for (const char *scheme : { "mac", "windows", "x11", "gnome", "kde" }) {
        for (const char *name : { "fullscreen", "reloadfile", "rotateright", "mirror" }) {
            QTest::addRow("%s, %s, no keys", scheme, name) << scheme << name << QStringList();
            QTest::addRow("%s, %s, an empty key", scheme, name)
                    << scheme << name << QStringList(QString());
        }
    }
}

void ShortcutMenuTests::clearedStaysClearedOnEveryKeyboardScheme()
{
    QFETCH(QString, scheme);
    QFETCH(QString, name);
    QFETCH(QStringList, cleared);

    // As an older version left it, the item cleared by the user. Where the platform had no keys for
    // it (Full Screen in Qt's X11 scheme), the cleared value is the old default too: it still
    // stays, and the new default (F) doesn't come in.
    {
        QSettings settings;
        settings.remove(ShortcutManager::defaultsVersionKey);
        settings.setValue("shortcuts/" + name, cleared);
    }
    const auto previous = ShortcutManager::setKeyBindings(schemeBindings(scheme));
    QStringList shortcuts;
    {
        ShortcutManager manager;
        shortcuts = entry(manager.getShortcutsList(), name).shortcuts;
    }
    ShortcutManager::setKeyBindings(previous);

    QSettings settings;
    QVERIFY(settings.contains("shortcuts/" + name));
    QCOMPARE(settings.value("shortcuts/" + name).toStringList(), cleared);
    QCOMPARE(shortcuts.join(QString()), QString());
}

void ShortcutMenuTests::userKeyWinsOverNewDefault()
{
    // Keys the user took before they became defaults: Cmd+L for Zoom In, F for Zoom Out
    const QString ctrlL = key(Qt::CTRL | Qt::Key_L);
    const QString f = key(Qt::Key_F);
    {
        QSettings settings;
        settings.setValue("shortcuts/zoomin", QStringList(ctrlL));
        settings.setValue("shortcuts/zoomout", QStringList(f));
    }
    auto &shortcutManager = qvApp->getShortcutManager();
    shortcutManager.updateShortcuts();
    const auto &list = shortcutManager.getShortcutsList();

    // The user's keep working: the defaults that would take them go without them
    QCOMPARE(entry(list, "zoomin").shortcuts, QStringList(ctrlL));
    QCOMPARE(entry(list, "zoomout").shortcuts, QStringList(f));
    QVERIFY(entry(list, "rotateleft").shortcuts.isEmpty());
    QVERIFY(!entry(list, "fullscreen").shortcuts.contains(f));
    QCOMPARE(entry(list, "fullscreen").shortcuts,
             entry(list, "fullscreen").defaultShortcuts.mid(1));
    // Their defaults and saved values are as they were
    QCOMPARE(entry(list, "rotateleft").defaultShortcuts, QStringList(ctrlL));
    QCOMPARE(entry(list, "rotateleft").savedShortcuts, QStringList(ctrlL));
    QVERIFY(!QSettings().contains("shortcuts/rotateleft"));
    const auto &actionManager = qvApp->getActionManager();
    QCOMPARE(actionManager.getAction("zoomin")->shortcuts(),
             QList<QKeySequence>({ QKeySequence(Qt::CTRL | Qt::Key_L) }));
    QVERIFY(actionManager.getAction("rotateleft")->shortcuts().isEmpty());

    // Once the user lets it go, the default has it again
    {
        QSettings settings;
        settings.setValue("shortcuts/zoomin", QStringList(key(Qt::CTRL | Qt::Key_Plus)));
    }
    shortcutManager.updateShortcuts();
    QCOMPARE(entry(shortcutManager.getShortcutsList(), "rotateleft").shortcuts, QStringList(ctrlL));
}

void ShortcutMenuTests::advancedSettingsListsNewDefaults()
{
    auto *advanced = new QVOptionsDialog;
    auto *table = advanced->findChild<QTableWidget *>("shortcutsTable");
    QVERIFY(table);
    const auto &list = qvApp->getShortcutManager().getShortcutsList();
    QCOMPARE(table->rowCount(), list.size());
    const auto capsOf = [table, &list](const QString &name) {
        for (int row = 0; row < list.size(); ++row) {
            if (list.at(row).name == name)
                return table->item(row, 1)->data(Qt::UserRole).toStringList();
        }
        return QStringList(QStringLiteral("(missing)"));
    };
    const auto nameOf = [table, &list](const QString &name) {
        for (int row = 0; row < list.size(); ++row) {
            if (list.at(row).name == name)
                return table->item(row, 0)->text();
        }
        return QString();
    };
    const auto native = [](const QKeySequence &sequence) {
        return sequence.toString(QKeySequence::NativeText);
    };

    QCOMPARE(capsOf("rotateright"), QStringList(native(QKeySequence(Qt::CTRL | Qt::Key_R))));
    QCOMPARE(capsOf("rotateleft"), QStringList(native(QKeySequence(Qt::CTRL | Qt::Key_L))));
    QCOMPARE(capsOf("rename"),
             QStringList({ native(QKeySequence(Qt::CTRL | Qt::Key_Return)),
                           native(QKeySequence(Qt::Key_F2)) }));
    QCOMPARE(capsOf("fullscreen").value(0), native(QKeySequence(Qt::Key_F)));
    QVERIFY(!capsOf("reloadfile").contains(native(QKeySequence(Qt::CTRL | Qt::Key_R))));
#ifdef Q_OS_MACOS
    QVERIFY(capsOf("reloadfile").contains(native(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R))));
#endif
    for (const char *name : { "mirror", "flip", "randomfile", "share" })
        QVERIFY2(capsOf(name).isEmpty(), name);
    QCOMPARE(nameOf("fullscreen"), QStringLiteral("Full Screen"));
    QCOMPARE(nameOf("share"), QStringLiteral("Share"));
    QCOMPARE(nameOf("mirror"), QStringLiteral("Flip Horizontal"));

    delete advanced;
}

void ShortcutMenuTests::barTooltipsFollowShortcuts()
{
    auto *window = new MainWindow;
    auto *bar = window->findChild<BomControlBar *>();
    const auto native = [](const QKeySequence &sequence) {
        return sequence.toString(QKeySequence::NativeText);
    };

    // Rotate is Cmd+R now; Share has no key unless the user gives it one
    QCOMPARE(bar->button(BomControlBar::Button::Rotate)->toolTip(),
             QStringLiteral("Rotate (%1)").arg(native(QKeySequence(Qt::CTRL | Qt::Key_R))));
    QCOMPARE(bar->button(BomControlBar::Button::Share)->toolTip(), QStringLiteral("Share"));
    {
        QSettings settings;
        settings.setValue("shortcuts/share", QStringList(key(Qt::CTRL | Qt::SHIFT | Qt::Key_S)));
        settings.setValue("shortcuts/rotateright", QStringList(key(Qt::Key_BracketRight)));
        settings.setValue("shortcuts/increasespeed", QStringList());
    }
    qvApp->getShortcutManager().updateShortcuts();
    QCOMPARE(bar->button(BomControlBar::Button::Share)->toolTip(),
             QStringLiteral("Share (%1)")
                     .arg(native(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S))));
    QCOMPARE(bar->button(BomControlBar::Button::Rotate)->toolTip(),
             QStringLiteral("Rotate (%1)").arg(native(QKeySequence(Qt::Key_BracketRight))));

    closeWindow(window);
}

void ShortcutMenuTests::photoMenu()
{
    const QString photo = writePhoto("still.png");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openFile(window, photo));
    QVERIFY(!window->getCurrentFileDetails().isMovieLoaded);

    // On a photo: Share | Rotate, Resize | Rename, Copy | Show in Finder, Open With, Info | Move to
    // Trash
    QMenu *menu = rightClick(window);
    QVERIFY(menu);
    QCOMPARE(menu, window->findChild<QMenu *>("contextMenu"));
    const QStringList still = {
        "share", "-", "rotateleft",           "rotateright", "resize",       "-", "rename",
        "copy",  "-", "opencontainingfolder", "openwith",    "showfileinfo", "-", "delete"
    };
    QCOMPARE(visibleKeys(menu), still);

    // The menu bar's actions: their words, their shortcuts, all of them on with a photo
    const auto &actionManager = qvApp->getActionManager();
    const auto actions = menu->actions();
    for (const QAction *action : actions) {
        if (action->isSeparator() || !action->isVisible())
            continue;
        const QString key = ActionManager::actionKey(action);
        QVERIFY2(action->isEnabled(), qPrintable(key));
        if (action->menu()) {
            QCOMPARE(action->text(), QStringLiteral("Open With"));
            continue;
        }
        QCOMPARE(action->text(), actionManager.getAction(key)->text());
        QCOMPARE(action->shortcuts(), actionManager.getAction(key)->shortcuts());
    }
    QCOMPARE(actionIn(menu, "rotateright")->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_R));
    QCOMPARE(actionIn(menu, "rotateleft")->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_L));
    QCOMPARE(actionIn(menu, "share")->text(), QStringLiteral("&Share..."));
    closeMenus();

    // A photo that can't be opened gets the photo's menu, with nothing to do
    const QString broken = dataDir.filePath("broken.png");
    {
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a photo");
    }
    window->openFile(broken);
    QTRY_VERIFY(window->getCurrentFileDetails().errorData.hasError);
    menu = rightClick(window);
    QCOMPARE(menu, window->findChild<QMenu *>("contextMenu"));
    QVERIFY(!actionIn(menu, "share")->isEnabled());
    QVERIFY(!actionIn(menu, "rotateright")->isEnabled());
    // Resize… is for photos that show only (spec §6.15)
    QVERIFY(!actionIn(menu, "resize")->isEnabled());

    closeWindow(window);
}

void ShortcutMenuTests::animatedPhotoMenu()
{
    const QString animation = writeAnimation("moving.gif");
    QVERIFY(!animation.isEmpty());
    const QString photo = writePhoto("after.png");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openFile(window, animation));
    QTRY_VERIFY(window->getCurrentFileDetails().isMovieLoaded);

    // Below Move to Trash, for an animated image: Pause (Resume once paused) and Next Frame
    QMenu *menu = rightClick(window);
    QVERIFY(menu);
    QCOMPARE(visibleKeys(menu),
             QStringList({ "share", "-", "rotateleft", "rotateright", "resize", "-", "rename",
                           "copy", "-", "opencontainingfolder", "openwith", "showfileinfo", "-",
                           "delete", "-", "pause", "nextframe" }));
    QVERIFY(actionIn(menu, "pause")->isEnabled());
    QVERIFY(actionIn(menu, "nextframe")->isEnabled());
    const auto &actionManager = qvApp->getActionManager();
    QCOMPARE(actionIn(menu, "pause")->shortcuts(), actionManager.getAction("pause")->shortcuts());
    QCOMPARE(actionIn(menu, "nextframe")->shortcuts(),
             actionManager.getAction("nextframe")->shortcuts());
    closeMenus();

    // and not for a still photo after it
    QVERIFY(openFile(window, photo));
    QTRY_VERIFY(!window->getCurrentFileDetails().isMovieLoaded);
    menu = rightClick(window);
    QVERIFY(menu);
    QVERIFY(!visibleKeys(menu).contains("pause"));
    QVERIFY(!visibleKeys(menu).contains("nextframe"));
    QCOMPARE(visibleKeys(menu).constLast(), QStringLiteral("delete"));

    closeWindow(window);
}

void ShortcutMenuTests::emptyWindowMenu()
{
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(!window->getIsPixmapLoaded());

    // On the empty window: Open Photo..., Open Recent
    QMenu *menu = rightClick(window);
    QVERIFY(menu);
    QCOMPARE(menu, window->findChild<QMenu *>("emptyContextMenu"));
    QCOMPARE(visibleKeys(menu), QStringList({ "open", "recents" }));
    QAction *open = actionIn(menu, "open");
    QCOMPARE(open->text(), QStringLiteral("Open &Photo..."));
    QCOMPARE(open->shortcuts(), qvApp->getActionManager().getAction("open")->shortcuts());
    QVERIFY(open->isEnabled());
    QMenu *recents = actionIn(menu, "recents")->menu();
    QVERIFY(recents);
    QCOMPARE(recents->title(), QStringLiteral("Open &Recent"));
    QCOMPARE(ActionManager::actionKey(recents->actions().constLast()),
             QStringLiteral("clearrecents"));

    // Not opening, the View, Tools or Help menus: those are in the menu bar
    closeMenus();
    const QStringList barOnly = { "openurl", "view", "tools", "help", "nextfile", "previousfile" };
    for (const char *name : { "contextMenu", "emptyContextMenu" }) {
        const auto *contextMenu = window->findChild<QMenu *>(name);
        const auto actions = contextMenu->actions();
        for (const QAction *action : actions)
            QVERIFY2(!barOnly.contains(ActionManager::actionKey(action)),
                     qPrintable(ActionManager::actionKey(action)));
    }
    QCOMPARE(window->findChild<QMenu *>("emptyContextMenu")->actions().size(), 2);

    closeWindow(window);
}

void ShortcutMenuTests::photoMenuItemsDoTheirActions()
{
    const QString photo = writePhoto("actions.png");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openFile(window, photo));
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QMenu *menu = window->findChild<QMenu *>("contextMenu");

    // Rotate left and right, on screen
    QCOMPARE(graphicsView->getLoadedPixmap().size(), QSize(64, 48));
    actionIn(menu, "rotateleft")->trigger();
    QTRY_COMPARE(graphicsView->getLoadedPixmap().size(), QSize(48, 64));
    actionIn(menu, "rotateright")->trigger();
    QTRY_COMPARE(graphicsView->getLoadedPixmap().size(), QSize(64, 48));

    // Rename: the Rename… window for the photo
    actionIn(menu, "rename")->trigger();
    BomRenameWindow *rename = nullptr;
    QTRY_VERIFY((rename = window->findChild<BomRenameWindow *>()) != nullptr);
    QTRY_VERIFY(rename->isVisible());
    QCOMPARE(rename->preview().rows.size(), 1);
    QCOMPARE(rename->preview().rows.first().oldName, QStringLiteral("actions.png"));
    rename->reject();
    QTRY_VERIFY(!window->findChild<BomRenameWindow *>());

    // Info: the info panel, open and closed again
    actionIn(menu, "showfileinfo")->trigger();
    auto *info = window->findChild<BomInfoPanel *>();
    QTRY_VERIFY(info->isVisible());
    QVERIFY(window->isInfoPanelOpen());
    actionIn(menu, "showfileinfo")->trigger();
    QTRY_VERIFY(!info->isVisible());
    QVERIFY(!window->isInfoPanelOpen());

    // Move to Trash: asks first (as set here), about this photo; no is no
    actionIn(menu, "delete")->trigger();
    QMessageBox *question = nullptr;
    QTRY_VERIFY((question = window->findChild<QMessageBox *>()) != nullptr);
    QTRY_VERIFY(question->isVisible());
    QVERIFY2(question->text().contains(QStringLiteral("actions.png")),
             qPrintable(question->text()));
    question->reject();
    QVERIFY(QFile::exists(photo));

    closeWindow(window);
}

void ShortcutMenuTests::animationItemsDoTheirActions()
{
    const QString animation = writeAnimation("frames.gif");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openFile(window, animation));
    QTRY_VERIFY(window->getCurrentFileDetails().isMovieLoaded);
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QMenu *menu = window->findChild<QMenu *>("contextMenu");

    // Pause, then Resume
    QAction *pause = actionIn(menu, "pause");
    pause->trigger();
    QTRY_COMPARE(graphicsView->getLoadedMovie().state(), QMovie::Paused);
    QCOMPARE(pause->text(), QStringLiteral("Res&ume"));

    // Next Frame while paused
    const int frame = graphicsView->getLoadedMovie().currentFrameNumber();
    actionIn(menu, "nextframe")->trigger();
    QTRY_COMPARE(graphicsView->getLoadedMovie().currentFrameNumber(), (frame + 1) % 2);

    pause->trigger();
    QTRY_COMPARE(graphicsView->getLoadedMovie().state(), QMovie::Running);

    closeWindow(window);
}

void ShortcutMenuTests::pauseFollowsTheAnimationShown()
{
    QAction *library = qvApp->getActionManager().getAction("pause");
    // Its icon as it was, however this test ends
    struct IconKeeper
    {
        QAction *action;
        QIcon icon;
        ~IconKeeper() { action->setIcon(icon); }
    } keeper{ library, library->icon() };
#ifdef Q_OS_MACOS
    // macOS menus show SF Symbols, not the actions' icons: stand in the Windows and Linux glyph
    library->setIcon(glyphIcon(BomGlyph::Pause));
#endif
    const qint64 icon = library->icon().cacheKey();
    QVERIFY(!library->icon().isNull());

    const QString first = writeAnimation("first.gif");
    const QString second = writeAnimation("second.gif");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openFile(window, first));
    QTRY_VERIFY(window->getCurrentFileDetails().isMovieLoaded);
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    const auto state = [graphicsView]() { return graphicsView->getLoadedMovie().state(); };
    QAction *pause = actionIn(window->findChild<QMenu *>("contextMenu"), "pause");
    const QString resume = QStringLiteral("Res&ume");
    // Every Pause of the window (the menu bar's too) says the same, with its own icon (Bom's glyph
    // on Windows and Linux) whether it says Pause or Resume
    const auto sayAll = [window, icon](const QString &text) {
        const auto clones = qvApp->getActionManager().getAllClonesOfAction("pause", window);
        if (clones.size() < 3)
            return false;
        for (const QAction *clone : clones) {
            if (clone->text() != text || clone->icon().cacheKey() != icon)
                return false;
        }
        return true;
    };
    QCOMPARE(state(), QMovie::Running);
    QVERIFY(sayAll(library->text()));

    // Paused: Resume
    pause->trigger();
    QTRY_COMPARE(state(), QMovie::Paused);
    QVERIFY(sayAll(resume));

    // Another animation, playing: Pause again as soon as it shows, and choosing it pauses that one
    QVERIFY(openFile(window, second));
    QTRY_VERIFY(window->getCurrentFileDetails().isMovieLoaded);
    QTRY_COMPARE(state(), QMovie::Running);
    QVERIFY(sayAll(library->text()));
    QVERIFY(rightClick(window));
    QVERIFY(sayAll(library->text()));
    closeMenus();
    pause->trigger();
    QTRY_COMPARE(state(), QMovie::Paused);
    QVERIFY(sayAll(resume));
    pause->trigger();
    QTRY_COMPARE(state(), QMovie::Running);
    QVERIFY(sayAll(library->text()));

    // Paused another way: the menu says Resume as it opens
    graphicsView->setPaused(true);
    QCOMPARE(state(), QMovie::Paused);
    QVERIFY(rightClick(window));
    QCOMPARE(pause->text(), resume);
    closeMenus();
    graphicsView->setPaused(false);

    closeWindow(window);
}

void ShortcutMenuTests::emptyMenuItemsDoTheirActions()
{
    const QString photo = writePhoto("recent.png");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QMenu *menu = window->findChild<QMenu *>("emptyContextMenu");

    // Open Photo...: the file picker, in the folder opened last
    actionIn(menu, "open")->trigger();
    QFileDialog *picker = nullptr;
    QTRY_VERIFY((picker = window->findChild<QFileDialog *>()) != nullptr);
    QTRY_VERIFY(picker->isVisible());
    QCOMPARE(QDir(picker->directory()).canonicalPath(), QDir(dataDir.path()).canonicalPath());
    picker->reject();
    picker->deleteLater();

    // Open Recent: a recent photo opens
    qvApp->getActionManager().addFileToRecentsList(QFileInfo(photo));
    QMenu *recents = actionIn(menu, "recents")->menu();
    QAction *first = actionIn(recents, "recent0");
    QVERIFY(first);
    QTRY_VERIFY(first->isVisible());
    QCOMPARE(first->text(), QStringLiteral("recent.png"));
    first->trigger();
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QCOMPARE(window->getCurrentFileDetails().fileInfo.fileName(), QStringLiteral("recent.png"));
    qvApp->getActionManager().clearRecentsList();

    closeWindow(window);
}

void ShortcutMenuTests::shareFromMenuPointsAtTheClick()
{
    const QString photo = writePhoto("share.png");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openFile(window, photo));
    QTRY_VERIFY(!window->isOpenWithLookupPending());

    // Right-clicked near the top left: Share there shows the apps (without macOS's share menu)
    // next to that place, not at the bar's button
    const QPoint click(140, 120);
    QMenu *menu = rightClick(window, click);
    QVERIFY(menu);
    QAction *share = actionIn(menu, "share");
    QVERIFY(share->isEnabled());
    menu->close();
    QTRY_VERIFY(!visibleMenu());
    share->trigger();
    QMenu *shareMenu = nullptr;
    QTRY_VERIFY((shareMenu = visibleMenu()) != nullptr);
    QVERIFY(shareMenu != menu);
    const QPoint anchor = window->mapToGlobal(click);
    const QRect placed = shareMenu->geometry();
    QVERIFY2(!placed.contains(anchor),
             qPrintable(QStringLiteral("%1,%2 %3x%4")
                                .arg(placed.x())
                                .arg(placed.y())
                                .arg(placed.width())
                                .arg(placed.height())));
    QVERIFY(placed.adjusted(-8, -8, 8, 8).contains(anchor));
    QStringList texts;
    const auto actions = shareMenu->actions();
    for (const QAction *action : actions)
        texts << action->text();
    QVERIFY(texts.contains(qvApp->getActionManager().getAction("openwithother")->text()));

    closeWindow(window);
}

void ShortcutMenuTests::renderContextMenus()
{
    // For looking at the menus as Windows and Linux draw them: BOM_RENDER_DIR=<dir>
    const QString outDir = qEnvironmentVariable("BOM_RENDER_DIR");
    if (outDir.isEmpty())
        QSKIP("Set BOM_RENDER_DIR to render the context menus");
    QVERIFY(QDir().mkpath(outDir));

    QTranslator korean;
    bool hasKorean = false;
#ifdef KO_CATALOG_QM
    hasKorean = korean.load(QStringLiteral(KO_CATALOG_QM));
#endif

    const QString still = writePhoto("render.png");
    const QString animation = writeAnimation("render.gif");
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openFile(window, still));

    const bool hidden = QCoreApplication::testAttribute(Qt::AA_DontShowIconsInMenus);
    QCoreApplication::setAttribute(Qt::AA_DontShowIconsInMenus, false);
    // A copy with the line icons, its visible items, in English or Korean
    const auto render = [&](const QMenu *source, const QString &name, bool inKorean) {
        QMenu menu;
        const auto actions = source->actions();
        for (const QAction *action : actions) {
            if (!action->isVisible())
                continue;
            if (action->isSeparator()) {
                menu.addSeparator();
                continue;
            }
            QString text = action->text();
            if (inKorean) {
                const QString context = ActionManager::actionKey(action) == QLatin1String("open")
                        ? QStringLiteral("MainWindow")
                        : QStringLiteral("ActionManager");
                const QString translated =
                        korean.translate(context.toLatin1().constData(), text.toUtf8().constData());
                if (!translated.isEmpty())
                    text = translated;
            }
            BomGlyph glyph = BomGlyph::Info;
            const bool hasGlyph = ActionManager::menuGlyph(ActionManager::actionKey(action), glyph);
            QAction *copy = menu.addAction(hasGlyph ? glyphIcon(glyph) : QIcon(), text);
            copy->setShortcuts(action->shortcuts());
            copy->setEnabled(true);
            if (action->menu())
                copy->setMenu(new QMenu(&menu));
        }
        menu.adjustSize();
        const qreal scale = 2;
        QImage image(menu.size() * scale, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(scale);
        image.fill(Qt::white);
        menu.render(&image);
        return image.save(QStringLiteral("%1/context-%2%3.png")
                                  .arg(outDir, name, inKorean ? QStringLiteral("-ko") : QString()));
    };

    const QMenu *photoMenu = window->findChild<QMenu *>("contextMenu");
    const QMenu *emptyMenu = window->findChild<QMenu *>("emptyContextMenu");
    for (const bool inKorean : { false, true }) {
        if (inKorean && !hasKorean)
            continue;
        QVERIFY(render(photoMenu, QStringLiteral("photo"), inKorean));
        QVERIFY(render(emptyMenu, QStringLiteral("empty"), inKorean));
    }
    QVERIFY(openFile(window, animation));
    QTRY_VERIFY(window->getCurrentFileDetails().isMovieLoaded);
    for (const bool inKorean : { false, true }) {
        if (inKorean && !hasKorean)
            continue;
        QVERIFY(render(photoMenu, QStringLiteral("animated"), inKorean));
    }
    QCoreApplication::setAttribute(Qt::AA_DontShowIconsInMenus, hidden);

    closeWindow(window);
}

int main(int argc, char *argv[])
{
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    QVApplication app(argc, argv);
    ShortcutMenuTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_shortcutmenutests.moc"
