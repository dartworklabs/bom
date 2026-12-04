#include "actionmanager.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"
#include "openwith.h"
#include "imageformats.h"

#include <QSettings>
#include <QMimeDatabase>
#include <QFileIconProvider>
#include <QDesktopServices>

#include <functional>

namespace {

struct MenuIcon
{
    const char *key;
    // SF Symbols in order of preference: the item shows the first this macOS has. The last is
    // there on the deployment target (macOS 12 with Qt 6.8; the Qt 5 build for older Macs shows
    // none below macOS 11, which has no symbols). MenuTests checks this against Apple's list.
    const char *symbols[2];
    BomGlyph glyph;
};

// Every item of the menu bar's menus and of the context menu has one (MenuTests checks)
const MenuIcon menuIcons[] = {
    // File
    { "newwindow", { "macwindow.badge.plus" }, BomGlyph::WindowPlus },
    { "open", { "folder" }, BomGlyph::Folder },
    { "openurl", { "link" }, BomGlyph::Link },
    { "recents", { "clock" }, BomGlyph::Clock },
    { "clearrecents", { "xmark.circle" }, BomGlyph::Close },
    { "openwith", { "arrow.up.forward.app" }, BomGlyph::OpenWith },
    { "openwithother", { "ellipsis.circle" }, BomGlyph::More },
    { "opencontainingfolder", { "finder", "folder" }, BomGlyph::FinderFolder },
    { "showfileinfo", { "info.circle" }, BomGlyph::Info },
    // The context menu's
    { "share", { "square.and.arrow.up" }, BomGlyph::Share },
    { "reloadfile", { "arrow.clockwise" }, BomGlyph::Reload },
    { "closewindow", { "xmark" }, BomGlyph::Close },
    { "closeallwindows", { "xmark" }, BomGlyph::Close },
    { "quit", { "power" }, BomGlyph::Power },
    // Edit
    { "undo", { "arrow.uturn.backward" }, BomGlyph::Undo },
    { "copy", { "doc.on.doc" }, BomGlyph::Copy },
    { "paste", { "doc.on.clipboard" }, BomGlyph::Paste },
    { "rename", { "pencil" }, BomGlyph::Pencil },
    { "resize", { "arrow.down.right.and.arrow.up.left" }, BomGlyph::Shrink },
    { "delete", { "trash" }, BomGlyph::Trash },
    { "deletepermanent", { "xmark.bin" }, BomGlyph::Trash },
    // View
    { "view", { "magnifyingglass" }, BomGlyph::Search },
    { "zoomin", { "plus.magnifyingglass" }, BomGlyph::ZoomIn },
    { "zoomout", { "minus.magnifyingglass" }, BomGlyph::ZoomOut },
    { "resetzoom", { "arrow.up.left.and.down.right.magnifyingglass" }, BomGlyph::ZoomFit },
    { "originalsize", { "1.magnifyingglass" }, BomGlyph::ZoomActual },
    { "rotateleft", { "rotate.left" }, BomGlyph::RotateLeft },
    { "rotateright", { "rotate.right" }, BomGlyph::Rotate },
    { "mirror",
      { "arrow.left.and.right.righttriangle.left.righttriangle.right" },
      BomGlyph::FlipHorizontal },
    { "flip", { "arrow.up.and.down.righttriangle.up.righttriangle.down" }, BomGlyph::FlipVertical },
    { "fullscreen", { "arrow.up.left.and.arrow.down.right" }, BomGlyph::FullScreen },
    // Go
    { "firstfile", { "backward.end" }, BomGlyph::First },
    { "previousfile", { "chevron.left" }, BomGlyph::Previous },
    { "nextfile", { "chevron.right" }, BomGlyph::Next },
    { "lastfile", { "forward.end" }, BomGlyph::Last },
    { "randomfile", { "shuffle" }, BomGlyph::Shuffle },
    // Tools
    { "tools", { "wrench.and.screwdriver" }, BomGlyph::Sliders },
    { "slideshow", { "play.rectangle" }, BomGlyph::Slideshow },
    { "pause", { "pause" }, BomGlyph::Pause },
    { "nextframe", { "forward.frame" }, BomGlyph::NextFrame },
    { "decreasespeed", { "tortoise" }, BomGlyph::Slower },
    { "resetspeed", { "speedometer" }, BomGlyph::ResetSpeed },
    { "increasespeed", { "hare" }, BomGlyph::Faster },
    { "saveframeas", { "square.and.arrow.down" }, BomGlyph::Save },
    { "options", { "gearshape" }, BomGlyph::Gear },
    // Help
    { "help", { "questionmark.circle" }, BomGlyph::Question },
    { "about", { "info.circle" }, BomGlyph::Info },
    { "github", { "globe" }, BomGlyph::Globe },
};

const MenuIcon *findMenuIcon(const QString &key)
{
    for (const MenuIcon &entry : menuIcons) {
        if (key == QLatin1String(entry.key))
            return &entry;
    }
    return nullptr;
}

// What puts the SF Symbols on a menu's native items: QVCocoaFunctions::setMenuSymbols on macOS,
// nothing elsewhere (Windows and Linux menus show the actions' own icons)
std::function<void(QMenu *)> &menuSymbolApplier()
{
#ifdef COCOA_LOADED
    static std::function<void(QMenu *)> applier = [](QMenu *menu) {
        QVCocoaFunctions::setMenuSymbols(menu);
    };
#else
    static std::function<void(QMenu *)> applier;
#endif
    return applier;
}

void applyMenuSymbols(QMenu *menu)
{
    if (const auto &apply = menuSymbolApplier())
        apply(menu);
}

// After an action of an open menu changes: once for any number of changes before the event loop
// runs again, and after Qt has updated the native items for them (a change reaches the menu, which
// updates its item, before the action tells its own listeners). A closed menu gets them as it
// opens.
void applyMenuSymbolsLater(QMenu *menu)
{
    if (!menu->property("bomSymbolsOpen").toBool() || menu->property("bomSymbolsPending").toBool())
        return;
    menu->setProperty("bomSymbolsPending", true);
    QMetaObject::invokeMethod(
            menu,
            [menu] {
                menu->setProperty("bomSymbolsPending", false);
                if (menu->property("bomSymbolsOpen").toBool())
                    applyMenuSymbols(menu);
            },
            Qt::QueuedConnection);
}

} // namespace

#include <utility>

ActionManager::ActionManager(QObject *parent) : QObject(parent)
{
    isSaveRecentsEnabled = true;
    recentsListMaxLength = 10;
    openWithMaxLength = 10;

    // Connect to settings signal
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &ActionManager::settingsUpdated);
    settingsUpdated();

    initializeActionLibrary();

    recentsSaveTimer = new QTimer(this);
    recentsSaveTimer->setSingleShot(true);
    recentsSaveTimer->setInterval(500);
    connect(recentsSaveTimer, &QTimer::timeout, this, &ActionManager::saveRecentsList);

    loadRecentsList();

#ifdef COCOA_LOADED
    windowMenu = new QMenu(tr("Window"));
    //: The Window menu's item in the macOS menu bar, in the words macOS uses for it
    const QString minimizeText = tr("Minimize");
    //: The Window menu's item in the macOS menu bar, in the words macOS uses for it
    const QString zoomText = tr("Zoom");
    QVCocoaFunctions::setWindowMenu(windowMenu, minimizeText, zoomText);
#endif
}

ActionManager::~ActionManager()
{
    qDeleteAll(actionLibrary);
}

void ActionManager::settingsUpdated()
{
    isSaveRecentsEnabled = qvApp->getSettingsManager().getBool("saverecents");

    auto const recentsMenus = menuCloneLibrary.values("recents");
    for (const auto &recentsMenu : recentsMenus) {
        recentsMenu->menuAction()->setVisible(isSaveRecentsEnabled);
    }
    if (!isSaveRecentsEnabled)
        clearRecentsList();
}

QAction *ActionManager::addCloneOfAction(QWidget *parent, const QString &key)
{
    if (auto action = getAction(key)) {
        auto newAction = new QAction(parent);
        newAction->setIcon(action->icon());
        newAction->setData(action->data());
        newAction->setText(action->text());
        newAction->setMenuRole(action->menuRole());
        newAction->setEnabled(action->isEnabled());
        newAction->setShortcuts(action->shortcuts());
        newAction->setVisible(action->isVisible());
        actionCloneLibrary.insert(key, newAction);
        parent->addAction(newAction);
        return newAction;
    }

    return nullptr;
}

QAction *ActionManager::getAction(const QString &key) const
{
    if (auto action = actionLibrary.value(key))
        return action;

    return nullptr;
}

QList<QAction *> ActionManager::getAllInstancesOfAction(const QString &key) const
{
    QList<QAction *> listOfActions = getAllClonesOfAction(key);

    if (auto mainAction = getAction(key))
        listOfActions.append(mainAction);

    return listOfActions;
}

QList<QAction *> ActionManager::getAllClonesOfAction(const QString &key) const
{
    return actionCloneLibrary.values(key);
}

QList<QAction *> ActionManager::getAllClonesOfAction(const QString &key, QWidget *parent) const
{
    QList<QAction *> listOfChildActions;
    const auto &actions = getAllClonesOfAction(key);
    for (const auto &action : actions) {
        if (hasAncestor(action, parent)) {
            listOfChildActions.append(action);
        }
    };
    return listOfChildActions;
}

QList<QMenu *> ActionManager::getAllClonesOfMenu(const QString &key) const
{
    return menuCloneLibrary.values(key);
}

QList<QMenu *> ActionManager::getAllClonesOfMenu(const QString &key, QWidget *parent) const
{
    QList<QMenu *> listOfChildMenus;
    const auto &menus = getAllClonesOfMenu(key);
    for (const auto &menu : menus) {
        if (hasAncestor(menu->menuAction(), parent)) {
            listOfChildMenus.append(menu);
        }
    };
    return listOfChildMenus;
}

void ActionManager::untrackClonedActions(const QList<QAction *> &actions)
{
    for (const auto &action : actions) {
        if (auto menu = action->menu()) {
            QString key = action->data().toString();
            if (key.length() != 0)
                menuCloneLibrary.remove(key, menu);
        } else {
            // An action with no key (such as the share menu's copies) was never tracked
            const QStringList data = action->data().toStringList();
            if (!data.isEmpty())
                actionCloneLibrary.remove(data.first(), action);
        }
    }
}

void ActionManager::untrackClonedActions(const QMenu *menu)
{
    untrackClonedActions(getAllNestedActions(menu->actions()));
}

void ActionManager::untrackClonedActions(const QMenuBar *menuBar)
{
    untrackClonedActions(getAllNestedActions(menuBar->actions()));
}

void ActionManager::hideAllInstancesOfAction(const QString &key)
{
    auto actions = getAllInstancesOfAction(key);
    for (auto &action : actions) {
        action->setVisible(false);
    }
}

// Qt reads a PNG as it makes a menu bar, the style's icon for the button that shows the menus that
// don't fit, and before Qt 6.9 that loads every image format plugin (see
// ImageFormats::QtReadsWithoutPlugins). On macOS the first menu bar, the app's, which QVApplication
// makes before any window and before anything else uses plugins, is made with the plugin paths
// empty, so no plugin loads at startup. macOS's style keeps the icon in Qt's pixmap cache, so later
// menu bars read nothing while it stays there; Qt trims unused entries from that cache when the
// app is idle, and the menu bar made after that loads every plugin. Later menu bars leave the paths
// alone, since a window can be made while other work looks up plugins. Other platforms' styles
// read the icon again for each menu bar, so the first window loads the plugins anyway.
static QMenuBar *newMenuBar(QWidget *parent)
{
#ifdef Q_OS_MACOS
    static bool isFirst = true;
    if (std::exchange(isFirst, false)) {
        const ImageFormats::QtReadsWithoutPlugins withoutPlugins;
        return new QMenuBar(parent);
    }
#endif
    return new QMenuBar(parent);
}

QMenuBar *ActionManager::buildMenuBar(QWidget *parent)
{
    // Global menubar
    auto *menuBar = newMenuBar(parent);

    // Beginning of file menu
    auto *fileMenu = new QMenu(tr("&File"), menuBar);

#ifdef Q_OS_MACOS
    addCloneOfAction(fileMenu, "newwindow");
    fileMenu->addSeparator();
#endif
    addCloneOfAction(fileMenu, "open");
    addCloneOfAction(fileMenu, "openurl");
    fileMenu->addMenu(buildRecentsMenu(true, fileMenu));
    fileMenu->addSeparator();
    fileMenu->addMenu(buildOpenWithMenu(fileMenu));
    addCloneOfAction(fileMenu, "opencontainingfolder");
    addCloneOfAction(fileMenu, "showfileinfo");
    fileMenu->addSeparator();
    addCloneOfAction(fileMenu, "reloadfile");
#ifdef Q_OS_MACOS
    fileMenu->addSeparator();
    addCloneOfAction(fileMenu, "closewindow");
    addCloneOfAction(fileMenu, "closeallwindows");
#endif
#ifdef COCOA_LOADED
    QVCocoaFunctions::setAlternate(fileMenu, fileMenu->actions().length() - 1);
#endif
    fileMenu->addSeparator();
    addCloneOfAction(fileMenu, "quit");

    menuBar->addMenu(fileMenu);
    // End of file menu

    // Beginning of edit menu
    auto *editMenu = new QMenu(tr("&Edit"), menuBar);

    addCloneOfAction(editMenu, "undo");
    editMenu->addSeparator();
    addCloneOfAction(editMenu, "copy");
    addCloneOfAction(editMenu, "paste");
    addCloneOfAction(editMenu, "rename");
    addCloneOfAction(editMenu, "resize");
    editMenu->addSeparator();
    addCloneOfAction(editMenu, "delete");
    addCloneOfAction(editMenu, "deletepermanent");
#ifdef COCOA_LOADED
    QVCocoaFunctions::setAlternate(editMenu, editMenu->actions().length() - 1);
#endif

    menuBar->addMenu(editMenu);
    // End of edit menu

    // Beginning of view menu
    menuBar->addMenu(buildViewMenu(false, menuBar));
    // End of view menu

    // Beginning of go menu
    auto *goMenu = new QMenu(tr("&Go"), menuBar);

    addCloneOfAction(goMenu, "firstfile");
    addCloneOfAction(goMenu, "previousfile");
    addCloneOfAction(goMenu, "nextfile");
    addCloneOfAction(goMenu, "lastfile");
    addCloneOfAction(goMenu, "randomfile");

    menuBar->addMenu(goMenu);
    // End of go menu

    // Beginning of tools menu
    menuBar->addMenu(buildToolsMenu(false, menuBar));
    // End of tools menu

    // Beginning of window menu
#ifdef COCOA_LOADED
    menuBar->addMenu(windowMenu);
#endif
    // End of window menu

    // Beginning of help menu
    menuBar->addMenu(buildHelpMenu(false, menuBar));
    // End of help menu

    const auto menuActions = menuBar->actions();
    for (const QAction *menuAction : menuActions) {
        if (QMenu *menu = menuAction->menu())
            keepMenuSymbols(menu);
    }
#ifdef COCOA_LOADED
    // The application menu's and the Window menu's own items too
    QVCocoaFunctions::watchStandardMenuSymbols();
#endif

    return menuBar;
}

QMenu *ActionManager::buildViewMenu(bool addIcon, QWidget *parent)
{
    auto *viewMenu = new QMenu(tr("&View"), parent);
    viewMenu->menuAction()->setData("view");
    if (addIcon)
        viewMenu->setIcon(submenuIcon("view", QIcon::fromTheme("zoom-fit-best")));

    addCloneOfAction(viewMenu, "zoomin");
    addCloneOfAction(viewMenu, "zoomout");
    addCloneOfAction(viewMenu, "resetzoom");
    addCloneOfAction(viewMenu, "originalsize");
    viewMenu->addSeparator();
    addCloneOfAction(viewMenu, "rotateleft");
    addCloneOfAction(viewMenu, "rotateright");
    viewMenu->addSeparator();
    addCloneOfAction(viewMenu, "mirror");
    addCloneOfAction(viewMenu, "flip");
    viewMenu->addSeparator();
    addCloneOfAction(viewMenu, "fullscreen");

    menuCloneLibrary.insert(viewMenu->menuAction()->data().toString(), viewMenu);
    return viewMenu;
}

QMenu *ActionManager::buildToolsMenu(bool addIcon, QWidget *parent)
{
    auto *toolsMenu = new QMenu(tr("&Tools"), parent);
    toolsMenu->menuAction()->setData("tools");
    if (addIcon) {
        toolsMenu->setIcon(submenuIcon(
                "tools", QIcon::fromTheme("configure", QIcon::fromTheme("preferences-other"))));
    }

    // The slideshow first, then what only animated images use
    addCloneOfAction(toolsMenu, "slideshow");
    toolsMenu->addSeparator();
    addCloneOfAction(toolsMenu, "pause");
    addCloneOfAction(toolsMenu, "nextframe");
    toolsMenu->addSeparator();
    addCloneOfAction(toolsMenu, "decreasespeed");
    addCloneOfAction(toolsMenu, "resetspeed");
    addCloneOfAction(toolsMenu, "increasespeed");
    toolsMenu->addSeparator();
    addCloneOfAction(toolsMenu, "saveframeas");
    toolsMenu->addSeparator();
    // The menu bar's copy is the macOS application menu's settings item, by role, as translated
    // words ("설정…") don't start with "Setting" the way Qt's guess needs. A context menu keeps
    // its copy where it is.
    auto *settingsAction = addCloneOfAction(toolsMenu, "options");
    if (settingsAction && qobject_cast<QMenuBar *>(parent))
        settingsAction->setMenuRole(QAction::PreferencesRole);

    menuCloneLibrary.insert(toolsMenu->menuAction()->data().toString(), toolsMenu);
    return toolsMenu;
}

QMenu *ActionManager::buildHelpMenu(bool addIcon, QWidget *parent)
{
    auto *helpMenu = new QMenu(tr("&Help"), parent);
    helpMenu->menuAction()->setData("help");
    if (addIcon)
        helpMenu->setIcon(submenuIcon("help", QIcon::fromTheme("help-about")));

    addCloneOfAction(helpMenu, "about");
    helpMenu->addSeparator();
    addCloneOfAction(helpMenu, "github");

    menuCloneLibrary.insert(helpMenu->menuAction()->data().toString(), helpMenu);
    return helpMenu;
}

QMenu *ActionManager::buildRecentsMenu(bool includeClearAction, QWidget *parent)
{
    auto *recentsMenu = new QMenu(tr("Open &Recent"), parent);
    recentsMenu->menuAction()->setData("recents");
    recentsMenu->setIcon(submenuIcon("recents", QIcon::fromTheme("document-open-recent")));

    connect(recentsMenu, &QMenu::aboutToShow, this, [this] { this->loadRecentsList(); });

    for (int i = 0; i < recentsListMaxLength; i++) {
        auto action = new QAction(tr("Empty"), recentsMenu);
        action->setVisible(false);
        action->setIconVisibleInMenu(true);
        action->setData("recent" + QString::number(i));

        recentsMenu->addAction(action);
        actionCloneLibrary.insert(action->data().toStringList().first(), action);
    }

    if (includeClearAction) {
        recentsMenu->addSeparator();
        addCloneOfAction(recentsMenu, "clearrecents");
    }

    menuCloneLibrary.insert(recentsMenu->menuAction()->data().toString(), recentsMenu);
    updateRecentsMenu();
    // update settings whenever recent menu is created so it can possibly be hidden
    settingsUpdated();
    return recentsMenu;
}

void ActionManager::loadRecentsList()
{
    // Prevents weird bugs when opening the recent menu while the save timer is still running
    if (recentsSaveTimer->isActive())
        return;

    QSettings settings;
    settings.beginGroup("recents");

    QVariantList variantListRecents = settings.value("recentFiles").toList();
    recentsList = variantListToRecentsList(variantListRecents);

    auditRecentsList();
}

void ActionManager::saveRecentsList()
{
    auditRecentsList();

    QSettings settings;
    settings.beginGroup("recents");

    auto variantList = recentsListToVariantList(recentsList);

    settings.setValue("recentFiles", variantList);
}

void ActionManager::addFileToRecentsList(const QFileInfo &file)
{
    recentsList.prepend({ file.fileName(), file.filePath() });
    auditRecentsList();
    recentsSaveTimer->start();
}

void ActionManager::auditRecentsList()
{
    // This function should be called whenever there is a change to recentsList,
    // and take care not to call any functions that call it.
    if (!isSaveRecentsEnabled) {
        recentsList.clear();
    }

    // Keep the first entry of each file that still exists. Only move on after keeping one, so an
    // entry that slides into the place of a removed one is checked too.
    int i = 0;
    while (i < recentsList.length()) {
        const SRecent recent = recentsList.at(i);
        if (!QFileInfo::exists(recent.filePath)) {
            recentsList.removeAt(i);
            continue;
        }
        for (int later = recentsList.length() - 1; later > i; --later) {
            if (recentsList.at(later) == recent)
                recentsList.removeAt(later);
        }
        ++i;
    }

    while (recentsList.size() > recentsListMaxLength) {
        recentsList.removeLast();
    }

    updateRecentsMenu();
}

void ActionManager::clearRecentsList()
{
    recentsList.clear();
    saveRecentsList();
}

void ActionManager::updateRecentsMenu()
{
    for (int i = 0; i < recentsListMaxLength; i++) {
        const auto values = actionCloneLibrary.values("recent" + QString::number(i));
        for (const auto &action : values) {
            // If we are within the bounds of the recent list
            if (i < recentsList.length()) {
                auto recent = recentsList.value(i);

                action->setVisible(true);
                action->setIconVisibleInMenu(
                        false); // Hide icon temporarily to speed up updates in certain cases
                action->setText(recent.fileName);

#if defined Q_OS_UNIX && !defined Q_OS_MACOS
                // set icons for linux users
                QMimeDatabase mimedb;
                QMimeType type = mimedb.mimeTypeForFile(recent.filePath);
                action->setIcon(QIcon::fromTheme(type.iconName(),
                                                 QIcon::fromTheme(type.genericIconName())));
#else
                // set icons for mac/windows users
                QFileInfo fileInfo(recent.filePath);
                QFileIconProvider provider;
                QIcon icon = provider.icon(fileInfo);
#  ifdef Q_OS_MACOS
                // Workaround for native menu slowness; also required so no full-size native icon
                // ever reaches a menu item (see getCacheableMenuIcon)
                const QString cacheKey = !fileInfo.suffix().isEmpty()
                        ? "filetype:" + fileInfo.suffix()
                        : "filepath:" + recent.filePath;
                icon = getCacheableMenuIcon(cacheKey, icon);
#  endif
                action->setIcon(icon);
#endif
                action->setIconVisibleInMenu(true);
            } else {
                action->setVisible(false);
            }
        }
    }
    emit recentsMenuUpdated();
}

QMenu *ActionManager::buildOpenWithMenu(QWidget *parent)
{
    auto *openWithMenu = new QMenu(tr("Open With"), parent);
    openWithMenu->menuAction()->setData("openwith");
    openWithMenu->setIcon(submenuIcon("openwith", QIcon::fromTheme("system-run")));
    openWithMenu->setDisabled(true);

    for (int i = 0; i < openWithMaxLength; i++) {

        auto action = new QAction(tr("Empty"), openWithMenu);
        action->setVisible(false);
        action->setIconVisibleInMenu(true);
        action->setData(QVariantList({ "openwith" + QString::number(i), "" }));

        openWithMenu->addAction(action);
        actionCloneLibrary.insert(action->data().toStringList().first(), action);
        // Some madness that will show or hide separator if an item marked as default is in the
        // first position
        if (i == 0) {
            connect(action, &QAction::changed, action, [action, openWithMenu] {
                // If this menu item is default
                if (action->data().toList().at(1).value<OpenWith::OpenWithItem>().isDefault) {
                    if (!openWithMenu->actions().at(1)->isSeparator())
                        openWithMenu->insertSeparator(openWithMenu->actions().at(1));
                } else {
                    if (openWithMenu->actions().at(1)->isSeparator())
                        openWithMenu->removeAction(openWithMenu->actions().at(1));
                }
            });
        }
    }

    openWithMenu->addSeparator();
    addCloneOfAction(openWithMenu, "openwithother");

    menuCloneLibrary.insert(openWithMenu->menuAction()->data().toString(), openWithMenu);
    return openWithMenu;
}

void ActionManager::actionTriggered(QAction *triggeredAction)
{
    auto key = triggeredAction->data().toStringList().first();

    // For some actions, do not look for a relevant window
    QStringList windowlessActions = { "newwindow", "quit", "clearrecents", "open", "github" };
#ifdef Q_OS_MACOS
    windowlessActions << "about" << "options";
#endif
    for (const auto &actionName : qAsConst(windowlessActions)) {
        if (key == actionName) {
            actionTriggered(triggeredAction, nullptr);
            return;
        }
    }

    // If some actions are triggered without an explicit window, we want
    // to give them a window without an image open
    bool shouldBeEmpty = false;
    if (key.startsWith("recent") || key == "openurl")
        shouldBeEmpty = true;

    if (auto *window = qvApp->getMainWindow(shouldBeEmpty))
        actionTriggered(triggeredAction, window);
}

void ActionManager::actionTriggered(QAction *triggeredAction, MainWindow *relevantWindow)
{
    // Conditions that will work with a nullptr window passed
    auto key = triggeredAction->data().toStringList().first();

    if (key == "quit") {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        // Workaround to allow for a graceful exit (e.g. fire window close events)
        // since QCoreApplication::quit can't accomplish this prior to Qt 6
        qGuiApp->postEvent(qGuiApp, new QEvent(QEvent::Quit));
#else
        QCoreApplication::quit();
#endif
    } else if (key == "newwindow") {
        qvApp->newWindow();
    } else if (key == "open") {
        qvApp->pickFile(relevantWindow);
    } else if (key == "open") {
        qvApp->pickFile(relevantWindow);
    } else if (key == "closewindow") {
        auto *active = QApplication::activeWindow();
#ifdef COCOA_LOADED
        QVCocoaFunctions::closeWindow(active->windowHandle());
#endif
        active->close();
    } else if (key == "closeallwindows") {
        const auto topLevelWindows = QApplication::topLevelWindows();
        for (auto *window : topLevelWindows) {
#ifdef COCOA_LOADED
            QVCocoaFunctions::closeWindow(window);
#endif
            window->close();
        }
    } else if (key == "options") {
        qvApp->openSettingsWindow(relevantWindow);
    } else if (key == "about") {
        qvApp->openAboutDialog(relevantWindow);
    } else if (key == "clearrecents") {
        qvApp->getActionManager().clearRecentsList();
    } else if (key == "github") {
        QDesktopServices::openUrl(repositoryUrl());
    }

    // The great filter
    if (!relevantWindow)
        return;

    // Conditions that require a valid window pointer
    if (key.startsWith("recent")) {
        QChar finalChar = key.at(key.length() - 1);
        relevantWindow->openRecent(finalChar.digitValue());
    } else if (key == "openwithother") {
        OpenWith::showOpenWithDialog(relevantWindow);
    } else if (key.startsWith("openwith")) {
        const auto &openWithItem =
                triggeredAction->data().toList().at(1).value<OpenWith::OpenWithItem>();
        relevantWindow->openWith(openWithItem);
    } else if (key == "openurl") {
        relevantWindow->pickUrl();
    } else if (key == "reloadfile") {
        relevantWindow->reloadFile();
    } else if (key == "opencontainingfolder") {
        relevantWindow->openContainingFolder();
    } else if (key == "showfileinfo") {
        relevantWindow->toggleInfoPanel();
    } else if (key == "share") {
        relevantWindow->sharePhoto();
    } else if (key == "delete") {
        relevantWindow->askDeleteFile(false);
    } else if (key == "deletepermanent") {
        relevantWindow->askDeleteFile(true);
    } else if (key == "undo") {
        relevantWindow->undoDelete();
    } else if (key == "copy") {
        relevantWindow->copy();
    } else if (key == "paste") {
        relevantWindow->paste();
    } else if (key == "rename") {
        relevantWindow->rename();
    } else if (key == "resize") {
        relevantWindow->openResizeWindow();
    } else if (key == "zoomin") {
        relevantWindow->zoomIn();
    } else if (key == "zoomout") {
        relevantWindow->zoomOut();
    } else if (key == "resetzoom") {
        relevantWindow->resetZoom();
    } else if (key == "originalsize") {
        relevantWindow->originalSize();
    } else if (key == "rotateright") {
        relevantWindow->rotateRight();
    } else if (key == "rotateleft") {
        relevantWindow->rotateLeft();
    } else if (key == "mirror") {
        relevantWindow->mirror();
    } else if (key == "flip") {
        relevantWindow->flip();
    } else if (key == "fullscreen") {
        relevantWindow->toggleFullScreen();
    } else if (key == "firstfile") {
        relevantWindow->firstFile();
    } else if (key == "previousfile") {
        relevantWindow->previousFile();
    } else if (key == "nextfile") {
        relevantWindow->nextFile();
    } else if (key == "lastfile") {
        relevantWindow->lastFile();
    } else if (key == "randomfile") {
        relevantWindow->randomFile();
    } else if (key == "saveframeas") {
        relevantWindow->saveFrameAs();
    } else if (key == "pause") {
        relevantWindow->pause();
    } else if (key == "nextframe") {
        relevantWindow->nextFrame();
    } else if (key == "decreasespeed") {
        relevantWindow->decreaseSpeed();
    } else if (key == "resetspeed") {
        relevantWindow->resetSpeed();
    } else if (key == "increasespeed") {
        relevantWindow->increaseSpeed();
    } else if (key == "slideshow") {
        relevantWindow->toggleSlideshow();
    }
}

void ActionManager::initializeActionLibrary()
{
    auto *quitAction = new QAction(QIcon::fromTheme("application-exit"), tr("&Quit"));
    actionLibrary.insert("quit", quitAction);
#ifdef Q_OS_WIN
    //: The quit action is called "Exit" on windows
    quitAction->setText(tr("Exit"));
#endif

    auto *newWindowAction = new QAction(QIcon::fromTheme("window-new"), tr("New Window"));
    actionLibrary.insert("newwindow", newWindowAction);

    auto *openAction = new QAction(QIcon::fromTheme("document-open"), tr("&Open..."));
    actionLibrary.insert("open", openAction);

    auto *openUrlAction =
            new QAction(QIcon::fromTheme("document-open-remote", QIcon::fromTheme("folder-remote")),
                        tr("Open &URL..."));
    actionLibrary.insert("openurl", openUrlAction);

    auto *reloadFileAction = new QAction(QIcon::fromTheme("view-refresh"), tr("Re&load File"));
    reloadFileAction->setData({ "disable" });
    actionLibrary.insert("reloadfile", reloadFileAction);

    auto *closeWindowAction = new QAction(QIcon::fromTheme("window-close"), tr("Close Window"));
    actionLibrary.insert("closewindow", closeWindowAction);

    //: Close all windows, that is
    auto *closeAllWindowsAction = new QAction(QIcon::fromTheme("window-close"), tr("Close All"));
    actionLibrary.insert("closeallwindows", closeAllWindowsAction);

    auto *openContainingFolderAction =
            new QAction(QIcon::fromTheme("document-open"), tr("Open Containing &Folder"));
#ifdef Q_OS_WIN
    //: Open containing folder on windows
    openContainingFolderAction->setText(tr("Show in E&xplorer"));
#elif defined Q_OS_MACOS
    //: Open containing folder on macOS
    openContainingFolderAction->setText(tr("Show in &Finder"));
#endif
    openContainingFolderAction->setData({ "disable" });
    actionLibrary.insert("opencontainingfolder", openContainingFolderAction);

    auto *showFileInfoAction =
            new QAction(QIcon::fromTheme("document-properties"), tr("Show File &Info"));
    showFileInfoAction->setData({ "disable" });
    actionLibrary.insert("showfileinfo", showFileInfoAction);

    // macOS's share menu for the photo; elsewhere the apps that open it, as the bar's Share
    auto *shareAction = new QAction(QIcon::fromTheme("document-send"), tr("&Share..."));
    shareAction->setData({ "disable" });
    actionLibrary.insert("share", shareAction);

    auto *deleteAction = new QAction(QIcon::fromTheme("edit-delete"), tr("&Move to Trash"));
#ifdef Q_OS_WIN
    deleteAction->setText(tr("&Delete"));
#endif
    deleteAction->setData({ "disable" });
    actionLibrary.insert("delete", deleteAction);

    auto *deletePermanentAction =
            new QAction(QIcon::fromTheme("edit-delete"), tr("Delete Permanently"));
    deletePermanentAction->setData({ "disable" });
    actionLibrary.insert("deletepermanent", deletePermanentAction);

    auto *undoAction = new QAction(QIcon::fromTheme("edit-undo"), tr("&Restore from Trash"));
#ifdef Q_OS_WIN
    undoAction->setText(tr("&Undo Delete"));
#endif
    undoAction->setData({ "undodisable" });
    actionLibrary.insert("undo", undoAction);

    auto *copyAction = new QAction(QIcon::fromTheme("edit-copy"), tr("&Copy"));
    copyAction->setData({ "disable" });
    actionLibrary.insert("copy", copyAction);

    auto *pasteAction = new QAction(QIcon::fromTheme("edit-paste"), tr("&Paste"));
    actionLibrary.insert("paste", pasteAction);

    auto *renameAction =
            new QAction(QIcon::fromTheme("edit-rename", QIcon::fromTheme("document-properties")),
                        tr("R&ename..."));
    renameAction->setData({ "disable" });
    actionLibrary.insert("rename", renameAction);

    // Makes the photo, or its folder's, smaller (spec §6.15); no key unless the user gives it one
    auto *resizeAction = new QAction(QIcon::fromTheme("transform-scale"), tr("Re&size..."));
    resizeAction->setData({ "disable" });
    actionLibrary.insert("resize", resizeAction);

    auto *zoomInAction = new QAction(QIcon::fromTheme("zoom-in"), tr("Zoom &In"));
    zoomInAction->setData({ "disable" });
    actionLibrary.insert("zoomin", zoomInAction);

    auto *zoomOutAction = new QAction(QIcon::fromTheme("zoom-out"), tr("Zoom &Out"));
    zoomOutAction->setData({ "disable" });
    actionLibrary.insert("zoomout", zoomOutAction);

    auto *resetZoomAction = new QAction(QIcon::fromTheme("zoom-fit-best"), tr("Reset &Zoom"));
    resetZoomAction->setData({ "disable" });
    actionLibrary.insert("resetzoom", resetZoomAction);

    auto *originalSizeAction = new QAction(QIcon::fromTheme("zoom-original"), tr("Ori&ginal Size"));
    originalSizeAction->setData({ "disable" });
    actionLibrary.insert("originalsize", originalSizeAction);

    auto *rotateRightAction =
            new QAction(QIcon::fromTheme("object-rotate-right"), tr("Rotate &Right"));
    rotateRightAction->setData({ "disable" });
    actionLibrary.insert("rotateright", rotateRightAction);

    auto *rotateLeftAction =
            new QAction(QIcon::fromTheme("object-rotate-left"), tr("Rotate &Left"));
    rotateLeftAction->setData({ "disable" });
    actionLibrary.insert("rotateleft", rotateLeftAction);

    auto *mirrorAction =
            new QAction(QIcon::fromTheme("object-flip-horizontal"), tr("Flip &Horizontal"));
    mirrorAction->setData({ "disable" });
    actionLibrary.insert("mirror", mirrorAction);

    auto *flipAction = new QAction(QIcon::fromTheme("object-flip-vertical"), tr("Flip &Vertical"));
    flipAction->setData({ "disable" });
    actionLibrary.insert("flip", flipAction);

    auto *toggleTitlebarAction = new QAction(tr("Hide Title&bar"));
    toggleTitlebarAction->setData({ "windowdisable" });
    actionLibrary.insert("toggletitlebar", toggleTitlebarAction);

    auto *fullScreenAction =
            new QAction(QIcon::fromTheme("view-fullscreen"), tr("Enter F&ull Screen"));
    fullScreenAction->setMenuRole(QAction::NoRole);
    fullScreenAction->setData({ "windowdisable" });
    actionLibrary.insert("fullscreen", fullScreenAction);

    auto *firstFileAction = new QAction(QIcon::fromTheme("go-first"), tr("&First File"));
    firstFileAction->setData({ "folderdisable" });
    actionLibrary.insert("firstfile", firstFileAction);

    auto *previousFileAction = new QAction(QIcon::fromTheme("go-previous"), tr("Previous Fi&le"));
    previousFileAction->setData({ "folderdisable" });
    actionLibrary.insert("previousfile", previousFileAction);

    auto *nextFileAction = new QAction(QIcon::fromTheme("go-next"), tr("&Next File"));
    nextFileAction->setData({ "folderdisable" });
    actionLibrary.insert("nextfile", nextFileAction);

    auto *lastFileAction = new QAction(QIcon::fromTheme("go-last"), tr("Las&t File"));
    lastFileAction->setData({ "folderdisable" });
    actionLibrary.insert("lastfile", lastFileAction);

    auto *randomFileAction =
            new QAction(QIcon::fromTheme("media-playlist-shuffle"), tr("Rando&m File"));
    randomFileAction->setData({ "folderdisable" });
    actionLibrary.insert("randomfile", randomFileAction);

    auto *saveFrameAsAction =
            new QAction(QIcon::fromTheme("document-save-as"), tr("Save Frame &As..."));
    saveFrameAsAction->setData({ "gifdisable" });
    actionLibrary.insert("saveframeas", saveFrameAsAction);

    auto *pauseAction = new QAction(QIcon::fromTheme("media-playback-pause"), tr("Pa&use"));
    pauseAction->setData({ "gifdisable" });
    actionLibrary.insert("pause", pauseAction);

    auto *nextFrameAction = new QAction(QIcon::fromTheme("media-skip-forward"), tr("&Next Frame"));
    nextFrameAction->setData({ "gifdisable" });
    actionLibrary.insert("nextframe", nextFrameAction);

    auto *decreaseSpeedAction =
            new QAction(QIcon::fromTheme("media-seek-backward"), tr("&Decrease Speed"));
    decreaseSpeedAction->setData({ "gifdisable" });
    actionLibrary.insert("decreasespeed", decreaseSpeedAction);

    auto *resetSpeedAction =
            new QAction(QIcon::fromTheme("media-playback-start"), tr("&Reset Speed"));
    resetSpeedAction->setData({ "gifdisable" });
    actionLibrary.insert("resetspeed", resetSpeedAction);

    auto *increaseSpeedAction =
            new QAction(QIcon::fromTheme("media-skip-forward"), tr("&Increase Speed"));
    increaseSpeedAction->setData({ "gifdisable" });
    actionLibrary.insert("increasespeed", increaseSpeedAction);

    auto *slideshowAction =
            new QAction(QIcon::fromTheme("media-playback-start"), tr("Start S&lideshow"));
    slideshowAction->setData({ "disable" });
    actionLibrary.insert("slideshow", slideshowAction);

    //: This is for the options dialog on windows
    auto *optionsAction = new QAction(
            QIcon::fromTheme("configure", QIcon::fromTheme("preferences-other")), tr("&Settings"));
#ifdef Q_OS_MACOS
    if (QOperatingSystemVersion::current()
        < QOperatingSystemVersion(QOperatingSystemVersion::MacOS, 13)) {
        //: This is for the options dialog on older mac versions
        optionsAction->setText(tr("Preference&s..."));
    } else {
        optionsAction->setText(tr("Setting&s..."));
    }
#endif
    actionLibrary.insert("options", optionsAction);

    auto *aboutAction = new QAction(QIcon::fromTheme("help-about"), tr("&About"));
#ifdef Q_OS_MACOS
    //: This is for the about dialog on mac
    aboutAction->setText(tr("&About Bom"));
#endif
    actionLibrary.insert("about", aboutAction);

    auto *gitHubAction = new QAction(tr("Bom on &GitHub"));
    actionLibrary.insert("github", gitHubAction);

    //: This is for clearing the recents menu
    auto *clearRecentsAction = new QAction(QIcon::fromTheme("edit-delete"), tr("Clear &Menu"));
    actionLibrary.insert("clearrecents", clearRecentsAction);

    //: Open with other program for unix non-mac
    auto *openWithOtherAction =
            new QAction(QIcon::fromTheme("system-run"), tr("Other Application..."));
#ifdef Q_OS_WIN
    //: Open with other program for windows
    openWithOtherAction->setText(tr("Choose another app"));
#elif defined Q_OS_MACOS
    //: Open with other program for macos
    openWithOtherAction->setText(tr("Other..."));
#endif
    actionLibrary.insert("openwithother", openWithOtherAction);

    // Set data values and disable actions
    const auto keys = actionLibrary.keys();
    for (const auto &key : keys) {
        auto *value = actionLibrary.value(key);
        auto data = value->data().toStringList();
        data.prepend(key);
        value->setData(data);

        if (data.last().contains("disable"))
            value->setEnabled(false);

#ifndef Q_OS_MACOS
        // Bom's glyphs rather than the desktop theme's icons (macOS menus get SF Symbols natively)
        BomGlyph glyph;
        if (menuGlyph(key, glyph))
            value->setIcon(glyphIcon(glyph));
#endif
    }
}

QIcon ActionManager::submenuIcon(const QString &key, const QIcon &themeIcon)
{
#ifndef Q_OS_MACOS
    BomGlyph glyph;
    if (menuGlyph(key, glyph))
        return glyphIcon(glyph);
#else
    Q_UNUSED(key)
#endif
    return themeIcon;
}

QString ActionManager::actionKey(const QAction *action)
{
    const QStringList data = action->data().toStringList();
    return data.isEmpty() ? QString() : data.constFirst();
}

QStringList ActionManager::menuSymbolNames(const QString &key)
{
    QStringList names;
    if (const MenuIcon *entry = findMenuIcon(key)) {
        for (const char *symbol : entry->symbols) {
            if (symbol)
                names << QString::fromLatin1(symbol);
        }
    }
    return names;
}

QVector<QStringList> ActionManager::nativeMenuSymbols(const QList<QAction *> &actions,
                                                      const QVector<MenuSymbols::Entry> &items)
{
    QVector<MenuSymbols::Entry> described;
    described.reserve(actions.size());
    for (const QAction *action : actions)
        described << MenuSymbols::describe(action);
    const QVector<int> matches = MenuSymbols::match(described, items);
    QVector<QStringList> symbols(items.size());
    for (int item = 0; item < items.size(); ++item) {
        if (matches.at(item) >= 0)
            symbols[item] = menuSymbolNames(actionKey(actions.at(matches.at(item))));
    }
    return symbols;
}

void ActionManager::keepMenuSymbols(QMenu *menu, bool applyNow)
{
    if (!menu || !menuSymbolApplier())
        return;
    // Once for each menu: the Window menu is in every window's menu bar
    if (!menu->property("bomSymbolsKept").toBool()) {
        menu->setProperty("bomSymbolsKept", true);
        // Qt clears a native item's image whenever it updates the item (its text, its state): again
        // as the menu opens, and after an action of it changes while it is open
        connect(menu, &QMenu::aboutToShow, menu, [menu] {
            menu->setProperty("bomSymbolsOpen", true);
            applyMenuSymbols(menu);
        });
        connect(menu, &QMenu::aboutToHide, menu,
                [menu] { menu->setProperty("bomSymbolsOpen", false); });
        const auto actions = menu->actions();
        for (QAction *action : actions) {
            if (!action->isSeparator() && !menuSymbolNames(actionKey(action)).isEmpty())
                connect(action, &QAction::changed, menu, [menu] { applyMenuSymbolsLater(menu); });
        }
    }
    if (applyNow)
        applyMenuSymbols(menu);
    const auto actions = menu->actions();
    for (const QAction *action : actions) {
        if (action->menu())
            keepMenuSymbols(action->menu(), applyNow);
    }
}

std::function<void(QMenu *)>
ActionManager::setMenuSymbolApplier(const std::function<void(QMenu *)> &applier)
{
    std::function<void(QMenu *)> previous = menuSymbolApplier();
    menuSymbolApplier() = applier;
    return previous;
}

bool ActionManager::menuGlyph(const QString &key, BomGlyph &glyph)
{
    const MenuIcon *entry = findMenuIcon(key);
    if (!entry)
        return false;
    glyph = entry->glyph;
    return true;
}

QUrl ActionManager::repositoryUrl()
{
    return QUrl(QStringLiteral("https://github.com/" QV_GITHUB_REPO));
}

QIcon ActionManager::getCacheableMenuIcon(const QString &cacheKey, const QIcon &icon)
{
    static QMutex mutex;
    static QCache<QString, QIcon> cache;
    QMutexLocker locker(&mutex);
    QIcon *cacheEntry = cache.take(cacheKey);
    if (cacheEntry == nullptr) {
        cacheEntry = new QIcon();
        // Depending on the source icon's implementation (e.g. if it's backed by a file engine), it
        // may not allow pixmap caching, so get a pixmap of each size once and copy it to a generic
        // QIcon.
        //
        // Only materialize the sizes a menu actually renders (16 pt; 32 px covers retina). Native
        // file/app icons carry reps up to 1024×1024, and QCocoaMenuItem materializes every size of
        // the QIcon into the NSMenuItem's NSImage (~8 MB per item at full size). Combined with
        // Qt's QCocoaMenuItem<->QCocoaNSMenuItem reference cycle, which keeps each closed window's
        // native menu tree alive (Qt 6.11 still), full-size icons accumulate without bound —
        // gigabytes of footprint after a week of opening and closing windows.
        for (const int iconSize : { 16, 32 })
            cacheEntry->addPixmap(icon.pixmap(iconSize, iconSize));
    }
    QIcon cacheableIcon = *cacheEntry;
    cache.insert(cacheKey, cacheEntry);
    return cacheableIcon;
}

bool ActionManager::hasAncestor(QObject *object, QObject *ancestor)
{
    while (object) {
        if (object == ancestor)
            return true;
        object = object->parent();
    }
    return false;
}
