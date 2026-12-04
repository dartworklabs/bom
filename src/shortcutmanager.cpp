#include "shortcutmanager.h"
#include "qvapplication.h"
#include "actionmanager.h"

#include <QSettings>

const char *const ShortcutManager::defaultsVersionKey = "shortcutdefaults";
// 2: Bom 1.0's, with fewer keys that change the photo (spec §6.10); before it (none saved), qView's
const int ShortcutManager::defaultsVersion = 2;

namespace {

ShortcutManager::KeyBindings &keyBindings()
{
    static ShortcutManager::KeyBindings bindings;
    return bindings;
}

} // namespace

ShortcutManager::ShortcutManager(QObject *parent) : QObject(parent)
{
    initializeShortcutsList();
    forgetKeptFormerDefaults();
    updateShortcuts();
    hideShortcuts();
}

QStringList ShortcutManager::keyBindingsToStringList(QKeySequence::StandardKey sequence)
{
    const auto seqList =
            keyBindings() ? keyBindings()(sequence) : QKeySequence::keyBindings(sequence);
    QStringList strings;
    for (const auto &seq : seqList) {
        strings << seq.toString();
    }
    return strings;
}

ShortcutManager::KeyBindings ShortcutManager::setKeyBindings(const KeyBindings &bindings)
{
    KeyBindings previous = keyBindings();
    keyBindings() = bindings;
    return previous;
}

QHash<QString, QList<QStringList>> ShortcutManager::formerDefaults()
{
    const auto key = [](auto combination) { return QKeySequence(combination).toString(); };
    const QStringList refresh = keyBindingsToStringList(QKeySequence::Refresh);
    // Rename had Ctrl+R too where it wasn't Refresh's (it is on macOS and in GNOME)
    QStringList rename = { key(Qt::CTRL | Qt::Key_Return), key(Qt::Key_F2) };
    if (!refresh.contains(key(Qt::CTRL | Qt::Key_R)))
        rename << key(Qt::CTRL | Qt::Key_R);
    QStringList fullScreen = keyBindingsToStringList(QKeySequence::FullScreen);
    QList<QStringList> flip = { { key(Qt::CTRL | Qt::Key_F) } };
#ifdef Q_OS_WIN
    fullScreen << key(Qt::ALT | Qt::Key_Return);
    // While Full Screen was missing from the list (qView from April 2026), its Alt+Return went to
    // Flip Vertical
    flip << QStringList({ key(Qt::CTRL | Qt::Key_F), key(Qt::ALT | Qt::Key_Return) });
#elif defined Q_OS_UNIX && !defined Q_OS_MACOS
    if (fullScreen.contains(key(Qt::CTRL | Qt::Key_F11)) && !fullScreen.contains(key(Qt::Key_F11)))
        fullScreen << key(Qt::Key_F11);
#endif

    QHash<QString, QList<QStringList>> defaults;
    defaults.insert("reloadfile", { refresh });
    defaults.insert("rename", { rename });
    defaults.insert("randomfile", { { key(Qt::Key_R) } });
    defaults.insert("rotateright", { { key(Qt::Key_Up) } });
    defaults.insert("rotateleft", { { key(Qt::Key_Down) } });
    defaults.insert("mirror", { { key(Qt::Key_F) } });
    defaults.insert("flip", flip);
    defaults.insert("fullscreen", { fullScreen });
    return defaults;
}

void ShortcutManager::forgetKeptFormerDefaults()
{
    QSettings settings;
    if (settings.value(defaultsVersionKey).toInt() >= defaultsVersion)
        return;

    const auto defaults = formerDefaults();
    settings.beginGroup("shortcuts");
    for (auto it = defaults.cbegin(); it != defaults.cend(); ++it) {
        if (!settings.contains(it.key()))
            continue;
        const QStringList saved = settings.value(it.key()).toStringList();
        // Cleared by the user ([] or [""]) stays cleared, also where an older default had no keys
        // (Full Screen has none in Qt's X11 scheme)
        if (saved.join(QString()).isEmpty())
            continue;
        if (it.value().contains(saved))
            settings.remove(it.key());
    }
    settings.endGroup();
    settings.setValue(defaultsVersionKey, defaultsVersion);
}

void ShortcutManager::updateShortcuts()
{
    QSettings settings;
    settings.beginGroup("shortcuts");

    // Set all shortcuts to the user-set shortcut or the default
    QStringList fixedShortcuts;
    QStringList userShortcuts;
    QList<bool> followsDefault;
    for (auto &shortcut : shortcutsList) {
        const bool saved = settings.contains(shortcut.name);
        shortcut.savedShortcuts =
                settings.value(shortcut.name, shortcut.defaultShortcuts).toStringList();
        if (shortcut.editable) {
            shortcut.shortcuts = shortcut.savedShortcuts;
            if (saved)
                userShortcuts << shortcut.savedShortcuts;
        } else {
            shortcut.shortcuts = shortcut.defaultShortcuts;
            fixedShortcuts << shortcut.shortcuts;
        }
        followsDefault << (shortcut.editable && !saved);
    }
    // A key the platform fixes for one item isn't another's while the app runs, even if saved for
    // it before it was fixed; the saved choice itself is left as it is. Nor does an item that
    // follows its default get a key the user saved for another (a new default can be a key the
    // user took before), so the user's choice keeps working.
    const QStringList &takenShortcuts = fixedShortcuts;
    const QStringList &chosenShortcuts = userShortcuts;
    for (int i = 0; i < shortcutsList.size(); ++i) {
        auto &shortcut = shortcutsList[i];
        if (shortcut.editable) {
            for (const QString &takenShortcut : takenShortcuts)
                shortcut.shortcuts.removeAll(takenShortcut);
        }
        if (followsDefault.at(i)) {
            for (const QString &chosenShortcut : chosenShortcuts) {
                if (!chosenShortcut.isEmpty())
                    shortcut.shortcuts.removeAll(chosenShortcut);
            }
        }
    }

    // Set all action shortcuts now that the shortcuts have changed
    const auto &actionManager = qvApp->getActionManager();
    for (const auto &shortcut : getShortcutsList()) {
        const auto actionList = actionManager.getAllInstancesOfAction(shortcut.name);

        for (const auto &action : actionList) {
            if (action)
                action->setShortcuts(stringListToKeySequenceList(shortcut.shortcuts));
        }
    }

    hideShortcuts();

    emit shortcutsUpdated();
}

void ShortcutManager::initializeShortcutsList()
{
    shortcutsList.append({ tr("Open"), "open", keyBindingsToStringList(QKeySequence::Open), {} });
    shortcutsList.append({ tr("Open URL"),
                           "openurl",
                           QStringList(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O).toString()),
                           {} });
    shortcutsList.append({ tr("Reload File"),
                           "reloadfile",
                           keyBindingsToStringList(QKeySequence::Refresh),
                           {} });
    // Ctrl+R (⌘R) rotates right, as in Preview, so Reload keeps the platform's other keys (F5 in
    // GNOME), and on macOS, where ⌘R was its only one, gets ⇧⌘R (the owner's choice, spec §6.10)
    shortcutsList.last().defaultShortcuts.removeAll(QKeySequence(Qt::CTRL | Qt::Key_R).toString());
#ifdef Q_OS_MACOS
    shortcutsList.last().defaultShortcuts
            << QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R).toString();
#endif
    shortcutsList.append({ tr("Open Containing Folder"), "opencontainingfolder", {}, {} });
    // Sets open containing folder action name to platform-appropriate alternative
#ifdef Q_OS_WIN
    shortcutsList.last().readableName = tr("Show in Explorer");
#elif defined Q_OS_MACOS
    shortcutsList.last().readableName = tr("Show in Finder");
#endif
    shortcutsList.append({ tr("Show File Info"),
                           "showfileinfo",
                           QStringList(QKeySequence(Qt::Key_I).toString()),
                           {} });
    // On the bar and in the context menu; no key unless the user gives it one
    shortcutsList.append({ tr("Share"), "share", {}, {} });
    shortcutsList.append(
            { tr("Restore from Trash"), "undo", keyBindingsToStringList(QKeySequence::Undo), {} });
#ifdef Q_OS_WIN
    shortcutsList.last().readableName = tr("Undo Delete");
#endif
    shortcutsList.append({ tr("Copy"), "copy", keyBindingsToStringList(QKeySequence::Copy), {} });
    shortcutsList.append(
            { tr("Paste"), "paste", keyBindingsToStringList(QKeySequence::Paste), {} });
    // cmd+enter for renaming, mac-style, and F2 (Ctrl+R rotates right)
    shortcutsList.append({ tr("Rename"),
                           "rename",
                           { QKeySequence(Qt::CTRL | Qt::Key_Return).toString(),
                             QKeySequence(Qt::Key_F2).toString() },
                           {} });
    // In the Edit menu and the photo's context menu; no key unless the user gives it one
    shortcutsList.append({ tr("Resize"), "resize", {}, {} });

    shortcutsList.append(
            { tr("Move to Trash"), "delete", keyBindingsToStringList(QKeySequence::Delete), {} });
    // cmd+backspace for deleting, mac-style
    shortcutsList.last().defaultShortcuts.prepend(
            QKeySequence(Qt::CTRL | Qt::Key_Backspace).toString());
#ifdef Q_OS_WIN
    shortcutsList.last().readableName = tr("Delete");
#endif
    shortcutsList.append({ tr("Delete Permanently"),
                           "deletepermanent",
                           QStringList(QKeySequence(Qt::SHIFT | Qt::Key_Delete).toString()),
                           {} });
#ifdef Q_OS_MACOS
    // cmd+option+backspace
    shortcutsList.last().defaultShortcuts.prepend(
            QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Backspace).toString());
#endif
    shortcutsList.append({ tr("First File"),
                           "firstfile",
                           QStringList(QKeySequence(Qt::Key_Home).toString()),
                           {} });
    shortcutsList.append({ tr("Previous File"),
                           "previousfile",
                           QStringList(QKeySequence(Qt::Key_Left).toString()),
                           {} });
    shortcutsList.append({ tr("Next File"),
                           "nextfile",
                           QStringList(QKeySequence(Qt::Key_Right).toString()),
                           {} });
    shortcutsList.append(
            { tr("Last File"), "lastfile", QStringList(QKeySequence(Qt::Key_End).toString()), {} });
    // In the Go menu only by default: a stray key shouldn't jump to another photo
    shortcutsList.append({ tr("Random File"), "randomfile", {}, {} });
    shortcutsList.append(
            { tr("Zoom In"), "zoomin", keyBindingsToStringList(QKeySequence::ZoomIn), {} });
    // Allow zooming with Ctrl + plus like a regular person (without holding shift)
    if (!shortcutsList.last().defaultShortcuts.contains(
                QKeySequence(Qt::CTRL | Qt::Key_Equal).toString()))
        shortcutsList.last().defaultShortcuts << QKeySequence(Qt::CTRL | Qt::Key_Equal).toString();

    shortcutsList.append(
            { tr("Zoom Out"), "zoomout", keyBindingsToStringList(QKeySequence::ZoomOut), {} });
    shortcutsList.append({ tr("Reset Zoom"),
                           "resetzoom",
                           QStringList(QKeySequence(Qt::CTRL | Qt::Key_0).toString()),
                           {} });
    shortcutsList.append({ tr("Original Size"),
                           "originalsize",
                           QStringList(QKeySequence(Qt::Key_O).toString()),
                           {} });
    // Rotating as in Preview, Cmd+R and Cmd+L (Ctrl elsewhere): the keys that change the photo all
    // have a modifier, and the flips have none by default, only the View menu (spec §6.10)
    shortcutsList.append({ tr("Rotate Right"),
                           "rotateright",
                           QStringList(QKeySequence(Qt::CTRL | Qt::Key_R).toString()),
                           {} });
    shortcutsList.append({ tr("Rotate Left"),
                           "rotateleft",
                           QStringList(QKeySequence(Qt::CTRL | Qt::Key_L).toString()),
                           {} });
    shortcutsList.append({ tr("Flip Horizontal"), "mirror", {}, {} });
    shortcutsList.append({ tr("Flip Vertical"), "flip", {}, {} });
    // F, and the platform's full screen keys (Ctrl+Cmd+F on macOS)
    shortcutsList.append({ tr("Full Screen"),
                           "fullscreen",
                           QStringList(QKeySequence(Qt::Key_F).toString())
                                   + keyBindingsToStringList(QKeySequence::FullScreen),
                           {} });
    // Fixes alt+enter only working with numpad enter when using qt's standard keybinds
#ifdef Q_OS_WIN
    shortcutsList.last().defaultShortcuts << QKeySequence(Qt::ALT | Qt::Key_Return).toString();
#elif defined Q_OS_UNIX & !defined Q_OS_MACOS
    // F11 is for some reason not there by default in GNOME
    if (shortcutsList.last().defaultShortcuts.contains(
                QKeySequence(Qt::CTRL | Qt::Key_F11).toString())
        && !shortcutsList.last().defaultShortcuts.contains(QKeySequence(Qt::Key_F11).toString())) {
        shortcutsList.last().defaultShortcuts << QKeySequence(Qt::Key_F11).toString();
    }
#endif
    shortcutsList.append({ tr("Save Frame As"),
                           "saveframeas",
                           keyBindingsToStringList(QKeySequence::Save),
                           {} });
    shortcutsList.append(
            { tr("Pause"), "pause", QStringList(QKeySequence(Qt::Key_P).toString()), {} });
    shortcutsList.append(
            { tr("Next Frame"), "nextframe", QStringList(QKeySequence(Qt::Key_N).toString()), {} });
    shortcutsList.append({ tr("Decrease Speed"),
                           "decreasespeed",
                           QStringList(QKeySequence(Qt::Key_BracketLeft).toString()),
                           {} });
    shortcutsList.append({ tr("Reset Speed"),
                           "resetspeed",
                           QStringList(QKeySequence(Qt::Key_Backslash).toString()),
                           {} });
    shortcutsList.append({ tr("Increase Speed"),
                           "increasespeed",
                           QStringList(QKeySequence(Qt::Key_BracketRight).toString()),
                           {} });
    shortcutsList.append({ tr("Toggle Slideshow"), "slideshow", {}, {} });
    shortcutsList.append(
            { tr("Settings"), "options", keyBindingsToStringList(QKeySequence::Preferences), {} });
    if (QOperatingSystemVersion::current()
        < QOperatingSystemVersion(QOperatingSystemVersion::MacOS, 13)) {
        shortcutsList.last().readableName = tr("Preferences");
    }
#ifdef Q_OS_MACOS
    // The application menu's standard Settings item: Qt's native menu gives it ⌘, (macOS's
    // QKeySequence::Preferences) whatever the action's shortcut is, with Qt's Cocoa platform
    // whether or not COCOA_LOADED. So it is fixed, and no other shortcut may take ⌘,.
    shortcutsList.last().defaultShortcuts =
            QStringList(QKeySequence(Qt::CTRL | Qt::Key_Comma).toString());
    shortcutsList.last().editable = false;
#endif
    // mac exclusive shortcuts
#ifdef Q_OS_MACOS
    shortcutsList.append(
            { tr("New Window"), "newwindow", keyBindingsToStringList(QKeySequence::New), {} });
    shortcutsList.append({ tr("Close Window"),
                           "closewindow",
                           QStringList(QKeySequence(Qt::CTRL | Qt::Key_W).toString()),
                           {} });
    shortcutsList.append({ tr("Close All"),
                           "closeallwindows",
                           QStringList(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_W).toString()),
                           {} });
#endif
    shortcutsList.append({ tr("Quit"), "quit", keyBindingsToStringList(QKeySequence::Quit), {} });
#ifndef Q_OS_MACOS
    shortcutsList.last().defaultShortcuts << QKeySequence(Qt::CTRL | Qt::Key_W).toString();
#endif
#ifdef Q_OS_WIN
    shortcutsList.last().readableName = tr("Exit");
#endif
}

void ShortcutManager::hideShortcuts()
{
    QMutableListIterator<SShortcut> i(shortcutsList);
    while (i.hasNext()) {
        if (hiddenShortcuts.contains(i.next().name)) {
            i.remove();
        }
    }
}

void ShortcutManager::setShortcutHidden(const QString &shortcut)
{
    hiddenShortcuts.append(shortcut);
    hideShortcuts();
}

void ShortcutManager::setShortcutsHidden(const QStringList &shortcuts)
{
    hiddenShortcuts.append(shortcuts);
    hideShortcuts();
}
