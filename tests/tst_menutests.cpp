#include <QtTest>

#include "actionmanager.h"
#include "bomglyphs.h"
#include "menusymbols.h"
#include "qvapplication.h"
#ifdef COCOA_LOADED
#  include "qvcocoafunctions.h"
#endif

#include <QDesktopServices>
#include <QMenuBar>

#include <functional>
#include <QPainter>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QTranslator>

// The menus (spec §6.16, the owner's candidate A of 2026-12-03): an icon beside every item (SF
// Symbols on macOS, Bom's line icons elsewhere), and the proposed order and wording
class MenuTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void everyMenuItemHasAnIcon();
    void symbolsHaveAFallbackOnTheDeploymentTarget();
    void menuOrderMatchesSpec();
    void wording();
    void gitHubItemOpensTheRepository();
    void lineIconsDraw();
    void glyphColoursFollowTheRow();
    void nativeTitles();
    void nativeItemsPairWithTheirActions();
    void symbolsGoOnlyToTheirItems();
    void symbolsComeBackAfterChanges();
    void systemImagesStay();
    void renderShots();

private:
    // A menu's items by key, "-" for a separator
    static QStringList keysOf(const QMenu *menu);

    // Every menu of the menu bar and the context menu, with their submenus
    QList<QMenu *> allMenus() const;

    QMenuBar *menuBar = nullptr;
    // For its context menu; never shown
    MainWindow *window = nullptr;

    // The menus keepMenuSymbols asked to put SF Symbols on, in order, and the applier it had
    QList<QMenu *> applied;
    std::function<void(QMenu *)> previousApplier;
};

// Takes the URLs the GitHub item opens, instead of a browser
class UrlCatcher : public QObject
{
    Q_OBJECT

public:
    QList<QUrl> urls;

public slots:
    void open(const QUrl &url) { urls << url; }
};

// A native item as Qt makes one for an action (MenuSymbols::Entry)
static MenuSymbols::Entry item(const QString &title, bool visible = true)
{
    MenuSymbols::Entry entry;
    entry.title = title;
    entry.visible = visible;
    return entry;
}

static MenuSymbols::Entry separator()
{
    MenuSymbols::Entry entry;
    entry.separator = true;
    return entry;
}

// The native items Qt makes for a menu's actions, less any whose index is in skipped (moved to the
// application menu)
static QVector<MenuSymbols::Entry> nativeItemsOf(const QMenu *menu, const QList<int> &skipped = {})
{
    QVector<MenuSymbols::Entry> items;
    const auto actions = menu->actions();
    for (int i = 0; i < actions.size(); ++i) {
        if (!skipped.contains(i))
            items << MenuSymbols::describe(actions.at(i));
    }
    return items;
}

QStringList MenuTests::keysOf(const QMenu *menu)
{
    QStringList keys;
    const auto actions = menu->actions();
    for (const QAction *action : actions)
        keys << (action->isSeparator() ? QStringLiteral("-") : ActionManager::actionKey(action));
    return keys;
}

QList<QMenu *> MenuTests::allMenus() const
{
    QList<QMenu *> menus;
    QList<QMenu *> pending;
    const auto barActions = menuBar->actions();
    for (const QAction *action : barActions) {
        if (action->menu())
            pending << action->menu();
    }
    pending << window->findChild<QMenu *>("contextMenu");
    while (!pending.isEmpty()) {
        QMenu *menu = pending.takeFirst();
        if (!menu)
            continue;
        menus << menu;
        const auto actions = menu->actions();
        for (const QAction *action : actions) {
            if (action->menu())
                pending << action->menu();
        }
    }
    return menus;
}

void MenuTests::initTestCase()
{
    QVERIFY(!QSettings().fileName().contains("Library/Preferences"));
    // Watch what would go to AppKit, on any platform
    previousApplier = ActionManager::setMenuSymbolApplier([this](QMenu *menu) { applied << menu; });
    menuBar = qvApp->getActionManager().buildMenuBar();
    window = new MainWindow;
}

void MenuTests::cleanupTestCase()
{
    ActionManager::setMenuSymbolApplier(previousApplier);
    auto &actionManager = qvApp->getActionManager();
    actionManager.untrackClonedActions(menuBar);
    delete menuBar;
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    delete window;
}

void MenuTests::everyMenuItemHasAnIcon()
{
    // Every item of the menu bar's menus and of the context menu, and every submenu, has an SF
    // Symbol and a line icon; only the recent files and the apps under Open With, which show their
    // own icons, have none. An action added to a menu without one fails here.
    static const QRegularExpression ownIcon(QStringLiteral("^(recent|openwith)\\d+$"));
    QStringList checked;
    const auto menus = allMenus();
    QVERIFY(menus.count() >= 10);
    for (const QMenu *menu : menus) {
        const auto actions = menu->actions();
        for (const QAction *action : actions) {
            if (action->isSeparator())
                continue;
            const QString key = ActionManager::actionKey(action);
            if (ownIcon.match(key).hasMatch())
                continue;
            QVERIFY2(!key.isEmpty(), qPrintable(action->text()));
            QVERIFY2(!ActionManager::menuSymbolNames(key).isEmpty(), qPrintable(key));
            BomGlyph glyph;
            QVERIFY2(ActionManager::menuGlyph(key, glyph), qPrintable(key));
#ifndef Q_OS_MACOS
            // Windows and Linux show the line icon, unless the style shows no icons in menus
            // (Adwaita, GNOME's convention), which Bom keeps to
            if (!QCoreApplication::testAttribute(Qt::AA_DontShowIconsInMenus))
                QVERIFY2(!action->icon().isNull(), qPrintable(key));
#endif
            checked << key;
        }
    }
    for (const char *key : { "open", "recents", "openwith", "mirror", "flip", "slideshow", "github",
                             "view", "tools", "help", "clearrecents", "openwithother" })
        QVERIFY2(checked.contains(QLatin1String(key)), key);

#ifdef COCOA_LOADED
    // This macOS has every symbol, and those of AppKit's own items
    QStringList symbols;
    const QStringList checkedKeys = checked;
    for (const QString &key : checkedKeys)
        symbols << ActionManager::menuSymbolNames(key).constLast();
    symbols << "eye.slash" << "rectangle.stack" << "macwindow.on.rectangle" << "power"
            << "minus.rectangle" << "plus.rectangle" << "info.circle" << "gearshape";
    const QStringList allSymbols = symbols;
    for (const QString &symbol : allSymbols)
        QVERIFY2(QVCocoaFunctions::hasSystemSymbol(symbol), qPrintable(symbol));
#endif
}

void MenuTests::symbolsHaveAFallbackOnTheDeploymentTarget()
{
    // The macOS each symbol arrived in, from Apple's CoreGlyphs name_availability.plist
    // (macOS 26.1): these are there on macOS 12, the deployment target with Qt 6.8 (Info.plist's
    // LSMinimumSystemVersion), and on 11
    const QStringList onTarget = {
        "1.magnifyingglass",
        "arrow.clockwise",
        "arrow.left.and.right.righttriangle.left.righttriangle.right",
        "arrow.up.and.down.righttriangle.up.righttriangle.down",
        "arrow.up.forward.app",
        "arrow.up.left.and.arrow.down.right",
        "arrow.up.left.and.down.right.magnifyingglass",
        "arrow.uturn.backward",
        "backward.end",
        "chevron.left",
        "chevron.right",
        "clock",
        "doc.on.clipboard",
        "doc.on.doc",
        "ellipsis.circle",
        "folder",
        "forward.end",
        "forward.frame",
        "gearshape",
        "globe",
        "hare",
        "info.circle",
        "link",
        "macwindow.badge.plus",
        "magnifyingglass",
        "minus.magnifyingglass",
        "pause",
        "pencil",
        "play.rectangle",
        "plus.magnifyingglass",
        "power",
        "questionmark.circle",
        "rotate.left",
        "rotate.right",
        "shuffle",
        "speedometer",
        "square.and.arrow.down",
        "tortoise",
        "trash",
        "wrench.and.screwdriver",
        "xmark",
        "xmark.bin",
        "xmark.circle",
    };
    // and these came later, so each needs one of the above after it
    const QStringList newer = { "finder" };

    const auto &library = qvApp->getActionManager().getActionLibrary();
    QStringList keys = library.keys();
    keys << "recents" << "openwith" << "view" << "tools" << "help";
    const QStringList allKeys = keys;
    for (const QString &key : allKeys) {
        const QStringList names = ActionManager::menuSymbolNames(key);
        if (names.isEmpty())
            continue;
        bool available = false;
        for (const QString &name : names) {
            // A new symbol has to be looked up and put in one of the lists
            QVERIFY2(onTarget.contains(name) || newer.contains(name), qPrintable(name));
            available = available || onTarget.contains(name);
        }
        QVERIFY2(available, qPrintable(key));
    }
    // Show in Finder: Finder's own symbol from macOS 26, a folder before it
    QCOMPARE(ActionManager::menuSymbolNames("opencontainingfolder"),
             QStringList({ "finder", "folder" }));
}

void MenuTests::menuOrderMatchesSpec()
{
    QStringList titles;
    QHash<QString, QStringList> keysByMenu;
    const auto barActions = menuBar->actions();
    for (const QAction *action : barActions) {
        if (!action->menu())
            continue;
        titles << action->text();
        keysByMenu.insert(action->text(), keysOf(action->menu()));
    }
    QStringList expectedTitles = { "&File", "&Edit", "&View", "&Go", "&Tools" };
#ifdef COCOA_LOADED
    expectedTitles << "Window";
#endif
    expectedTitles << "&Help";
    QCOMPARE(titles, expectedTitles);

    // File: Show Info beside Show in Finder, Reload in a group of its own
#ifdef Q_OS_MACOS
    const QStringList file = { "newwindow",
                               "-",
                               "open",
                               "openurl",
                               "recents",
                               "-",
                               "openwith",
                               "opencontainingfolder",
                               "showfileinfo",
                               "-",
                               "reloadfile",
                               "-",
                               "closewindow",
                               "closeallwindows",
                               "-",
                               "quit" };
#else
    const QStringList file = {
        "open",         "openurl", "recents",    "-", "openwith", "opencontainingfolder",
        "showfileinfo", "-",       "reloadfile", "-", "quit"
    };
#endif
    QCOMPARE(keysByMenu.value("&File"), file);
    QCOMPARE(keysByMenu.value("&Edit"),
             QStringList(
                     { "undo", "-", "copy", "paste", "rename", "-", "delete", "deletepermanent" }));
    // View: left before right
    QCOMPARE(keysByMenu.value("&View"),
             QStringList({ "zoomin", "zoomout", "resetzoom", "originalsize", "-", "rotateleft",
                           "rotateright", "-", "mirror", "flip", "-", "fullscreen" }));
    QCOMPARE(keysByMenu.value("&Go"),
             QStringList({ "firstfile", "previousfile", "nextfile", "lastfile", "randomfile" }));
    // Tools: the slideshow first
    QCOMPARE(keysByMenu.value("&Tools"),
             QStringList({ "slideshow", "-", "pause", "nextframe", "-", "decreasespeed",
                           "resetspeed", "increasespeed", "-", "saveframeas", "-", "options" }));
    QCOMPARE(keysByMenu.value("&Help"), QStringList({ "about", "-", "github" }));

    // The context menu's Tools and View submenus are the same
    const QMenu *contextMenu = window->findChild<QMenu *>("contextMenu");
    QVERIFY(contextMenu);
    const auto contextActions = contextMenu->actions();
    for (const QAction *action : contextActions) {
        const QString key = ActionManager::actionKey(action);
        if (key == QLatin1String("tools"))
            QCOMPARE(keysOf(action->menu()), keysByMenu.value("&Tools"));
        else if (key == QLatin1String("view"))
            QCOMPARE(keysOf(action->menu()), keysByMenu.value("&View"));
    }
}

void MenuTests::wording()
{
    // English: the flips as Preview names them
    auto &actionManager = qvApp->getActionManager();
    QCOMPARE(actionManager.getAction("mirror")->text(), QString("Flip &Horizontal"));
    QCOMPARE(actionManager.getAction("flip")->text(), QString("Flip &Vertical"));
    QCOMPARE(actionManager.getAction("github")->text(), QString("Bom on &GitHub"));

    // Korean, from the catalog
    QTranslator korean;
    QString catalog;
#ifdef KO_CATALOG_QM
    catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    if (catalog.isEmpty() || !korean.load(catalog))
        QSKIP("No Korean catalog");
    const auto ko = [&korean](const char *context, const QAction *action) {
        return korean.translate(context, action->text().toUtf8().constData());
    };
    const QHash<QString, QString> expected = {
        { "zoomin", "확대(&I)" },
        { "zoomout", "축소(&O)" },
        { "resetzoom", "화면에 맞추기(&Z)" },
        { "originalsize", "실제 크기(&G)" },
        { "rotateleft", "왼쪽으로 돌리기(&L)" },
        { "rotateright", "오른쪽으로 돌리기(&R)" },
        { "mirror", "가로로 뒤집기(&H)" },
        { "flip", "세로로 뒤집기(&V)" },
        { "firstfile", "처음 사진(&F)" },
        { "previousfile", "이전 사진(&L)" },
        { "nextfile", "다음 사진(&N)" },
        { "lastfile", "마지막 사진(&T)" },
        { "randomfile", "무작위 사진(&M)" },
        { "github", "GitHub에서 Bom 보기(&G)" },
    };
    for (auto it = expected.cbegin(); it != expected.cend(); ++it)
        QCOMPARE(ko("ActionManager", actionManager.getAction(it.key())), it.value());

    // Korean ends its menu items with "…", not "...": each one, as the catalog has it
    const QHash<QString, QString> ellipses = {
        { "&Open...", "열기(&O)…" },
        { "Open &URL...", "URL 열기(&U)…" },
        { "R&ename...", "이름 바꾸기(&E)…" },
        { "Save Frame &As...", "프레임 저장(&A)…" },
        { "Setting&s...", "설정…" },
        { "Preference&s...", "환경설정(&S)…" },
        { "Other Application...", "다른 응용 프로그램…" },
        { "Other...", "기타…" },
    };
    for (auto it = ellipses.cbegin(); it != ellipses.cend(); ++it) {
        QCOMPARE(korean.translate("ActionManager", it.key().toUtf8().constData()), it.value());
    }
    // and every item of these menus that has one in English is among them
    const auto menus = allMenus();
    for (const QMenu *menu : menus) {
        const auto actions = menu->actions();
        for (const QAction *action : actions) {
            if (action->text().contains(QLatin1String("...")))
                QVERIFY2(ellipses.contains(action->text()), qPrintable(action->text()));
        }
    }
}

void MenuTests::gitHubItemOpensTheRepository()
{
    // The About window's link
    QCOMPARE(ActionManager::repositoryUrl(),
             QUrl(QStringLiteral("https://github.com/" QV_GITHUB_REPO)));

    // Choosing the item in a window's menu bar opens it (here into a catcher, not a browser)
    UrlCatcher catcher;
    QDesktopServices::setUrlHandler(QStringLiteral("https"), &catcher, "open");
    QAction *gitHub = nullptr;
    const auto actions = window->menuBar()->actions().constLast()->menu()->actions();
    for (QAction *action : actions) {
        if (ActionManager::actionKey(action) == QLatin1String("github"))
            gitHub = action;
    }
    QVERIFY(gitHub);
    gitHub->trigger();
    QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
    QCOMPARE(catcher.urls, QList<QUrl>({ ActionManager::repositoryUrl() }));
}

void MenuTests::lineIconsDraw()
{
    // Every line icon a menu uses draws something, at menu size and on a 2x screen
    const auto menus = allMenus();
    for (const QMenu *menu : menus) {
        const auto actions = menu->actions();
        for (const QAction *action : actions) {
            BomGlyph glyph;
            if (!ActionManager::menuGlyph(ActionManager::actionKey(action), glyph))
                continue;
            for (const qreal ratio : { 1.0, 2.0 }) {
                QImage image(QSize(16, 16) * ratio, QImage::Format_ARGB32_Premultiplied);
                image.setDevicePixelRatio(ratio);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                glyphIcon(glyph).paint(&painter, QRect(0, 0, 16, 16));
                painter.end();
                int inked = 0;
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 0; x < image.width(); ++x)
                        inked += qAlpha(image.pixel(x, y)) > 0 ? 1 : 0;
                }
                QVERIFY2(inked > 0, qPrintable(ActionManager::actionKey(action)));
            }
        }
    }
}

void MenuTests::glyphColoursFollowTheRow()
{
    // A menu glyph takes the text colour of its row: plain, highlighted (Fusion and Windows ask
    // for Active, others for Selected) and disabled
    const QPalette original = QGuiApplication::palette();
    QPalette palette = original;
    palette.setColor(QPalette::Active, QPalette::WindowText, QColor(255, 0, 0));
    palette.setColor(QPalette::Inactive, QPalette::WindowText, QColor(255, 0, 0));
    palette.setColor(QPalette::Active, QPalette::HighlightedText, QColor(0, 255, 0));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0, 0, 255));
    QGuiApplication::setPalette(palette);

    const auto inkOf = [](QIcon::Mode mode) {
        const QImage image = glyphIcon(BomGlyph::Trash).pixmap(QSize(32, 32), mode).toImage();
        // The most opaque pixel's colour
        QColor ink;
        int alpha = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor colour = image.pixelColor(x, y);
                if (colour.alpha() > alpha) {
                    alpha = colour.alpha();
                    ink = colour;
                }
            }
        }
        ink.setAlpha(255);
        return ink;
    };
    const QColor normal = inkOf(QIcon::Normal);
    const QColor active = inkOf(QIcon::Active);
    const QColor selected = inkOf(QIcon::Selected);
    const QColor disabled = inkOf(QIcon::Disabled);
    QGuiApplication::setPalette(original);

    QCOMPARE(normal, QColor(255, 0, 0));
    QCOMPARE(active, QColor(0, 255, 0));
    QCOMPARE(selected, QColor(0, 255, 0));
    QCOMPARE(disabled, QColor(0, 0, 255));
}

void MenuTests::nativeTitles()
{
    // The title Qt gives an action's native item, as pairing compares it
    QCOMPARE(MenuSymbols::nativeTitle("Flip &Horizontal"), QString("Flip Horizontal"));
    QCOMPARE(MenuSymbols::nativeTitle("가로로 뒤집기(&H)"), QString("가로로 뒤집기"));
    QCOMPARE(MenuSymbols::nativeTitle("열기 (&O)…"), QString("열기…"));
    QCOMPARE(MenuSymbols::nativeTitle(QString::fromUtf8("開く（&O）…")), QString("開く…"));
    QCOMPARE(MenuSymbols::nativeTitle("Save Frame &As..."), QString("Save Frame As..."));
    QCOMPARE(MenuSymbols::nativeTitle("Copy && Paste"), QString("Copy & Paste"));
    QCOMPARE(MenuSymbols::nativeTitle("Open\tCtrl+O"), QString("Open"));
}

void MenuTests::nativeItemsPairWithTheirActions()
{
    using MenuSymbols::match;
    QVector<MenuSymbols::Entry> actions = { item("Open..."), item("Open URL..."),
                                            item("Open Recent"), separator(),
                                            item("Show in Finder") };

    // Every item for its own action, separators too
    QCOMPARE(match(actions, actions), QVector<int>({ 0, 1, 2, 3, 4 }));

    // Items Qt moved to the application menu leave a gap; AppKit's own items pair with nothing
    actions = { item("About Bom"), separator(), item("Bom on GitHub") };
    QCOMPARE(match(actions, { separator(), item("Bom on GitHub") }), QVector<int>({ 1, 2 }));
    QCOMPARE(match({}, { item("Minimize"), item("Zoom") }), QVector<int>({ -1, -1 }));

    // Open With: an app called "Other..." and the chooser after it each get their own action,
    // hidden rows included
    actions = { item("Other..."),     item("Preview"), item("Empty", false),
                item("Empty", false), separator(),     item("Other...") };
    QCOMPARE(match(actions, actions), QVector<int>({ 0, 1, 2, 3, 4, 5 }));
    // ... and with that app's row hidden, the chooser's item still isn't the app's
    actions[0].visible = false;
    QCOMPARE(match(actions, actions), QVector<int>({ 0, 1, 2, 3, 4, 5 }));
    QCOMPARE(match(actions, { separator(), item("Other...") }), QVector<int>({ 4, 5 }));

    // A separator Qt hides (collapsed) is still the separator
    actions = { item("Undo"), separator(), separator(), item("Copy") };
    MenuSymbols::Entry collapsed = separator();
    collapsed.visible = false;
    QCOMPARE(match(actions, { item("Undo"), separator(), collapsed, item("Copy") }),
             QVector<int>({ 0, 1, 2, 3 }));

    // Qt 5 leaves a full-width "（O）" in the title, Qt 6 takes it out: either pairs
    const MenuSymbols::Entry open =
            item(MenuSymbols::nativeTitle(QString::fromUtf8("開く（&O）…")));
    QCOMPARE(match({ open }, { item(QString::fromUtf8("開く（O）…")) }), QVector<int>({ 0 }));
    QCOMPARE(match({ open }, { item(QString::fromUtf8("開く…")) }), QVector<int>({ 0 }));

    // A shortcut of several strokes follows the title in the native item
    QCOMPARE(match({ item("Save") }, { item("Save (⌘K, ⌘S)") }), QVector<int>({ 0 }));
    // A title that isn't the action's pairs with nothing
    QCOMPARE(match({ item("Copy") }, { item("Copy Link") }), QVector<int>({ -1 }));
}

void MenuTests::symbolsGoOnlyToTheirItems()
{
    auto &actionManager = qvApp->getActionManager();

    // Open With, with an app called "Other...": the apps keep their own icons, the chooser has
    // its symbol
    QMenu *openWith = actionManager.buildOpenWithMenu(window);
    const auto rows = openWith->actions();
    rows.at(0)->setText(QStringLiteral("Other..."));
    rows.at(0)->setVisible(true);
    rows.at(1)->setText(QStringLiteral("Preview"));
    rows.at(1)->setVisible(true);
    QVector<MenuSymbols::Entry> items = nativeItemsOf(openWith);
    QVector<QStringList> symbols = ActionManager::nativeMenuSymbols(rows, items);
    QCOMPARE(symbols.size(), rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const QString key = ActionManager::actionKey(rows.at(i));
        if (key == QLatin1String("openwithother"))
            QCOMPARE(symbols.at(i), QStringList("ellipsis.circle"));
        else
            QVERIFY2(symbols.at(i).isEmpty(), qPrintable(key));
    }

    // Help on macOS: About is in the application menu, so the first native item is GitHub's
    QMenu *help = actionManager.buildHelpMenu(false, window);
    items = nativeItemsOf(help, { 0 });
    symbols = ActionManager::nativeMenuSymbols(help->actions(), items);
    QCOMPARE(symbols, QVector<QStringList>({ {}, { "globe" } }));

    // The File menu as Qt makes it, every item with its own symbol, hidden ones too
    QMenu *file = menuBar->actions().constFirst()->menu();
    symbols = ActionManager::nativeMenuSymbols(file->actions(), nativeItemsOf(file));
    const auto fileActions = file->actions();
    for (int i = 0; i < fileActions.size(); ++i) {
        QCOMPARE(symbols.at(i),
                 ActionManager::menuSymbolNames(ActionManager::actionKey(fileActions.at(i))));
    }
}

void MenuTests::symbolsComeBackAfterChanges()
{
    // The menus' symbols went on as they were built (the context menu's wait for it to pop up)
    QCoreApplication::processEvents();
    QMenu *view = nullptr;
    const auto barActions = menuBar->actions();
    for (const QAction *action : barActions) {
        if (ActionManager::actionKey(action) == QLatin1String("view"))
            view = action->menu();
    }
    QVERIFY(view);
    QVERIFY(applied.contains(view));
    QMenu *contextMenu = window->findChild<QMenu *>("contextMenu");
    QVERIFY(!applied.contains(contextMenu));

    // Again as a menu opens: the menu bar's, the context menu's and a submenu of it
    QMenu *contextTools = nullptr;
    const auto contextActions = contextMenu->actions();
    for (const QAction *action : contextActions) {
        if (ActionManager::actionKey(action) == QLatin1String("tools"))
            contextTools = action->menu();
    }
    QVERIFY(contextTools);
    for (QMenu *menu : { view, contextMenu, contextTools }) {
        applied.clear();
        emit menu->aboutToShow();
        QCOMPARE(applied, QList<QMenu *>({ menu }));
    }

    // After its actions change while it is open (Qt clears the images then): once, after Qt has
    // dealt with them. A closed menu waits until it opens.
    const auto viewActions = view->actions();
    const auto toggleAll = [&viewActions] {
        for (QAction *action : viewActions) {
            if (!action->isSeparator())
                action->setEnabled(!action->isEnabled());
        }
    };
    emit view->aboutToShow();
    applied.clear();
    toggleAll();
    QVERIFY(applied.isEmpty());
    QCoreApplication::processEvents();
    QCOMPARE(applied, QList<QMenu *>({ view }));
    emit view->aboutToHide();
    applied.clear();
    toggleAll();
    QCoreApplication::processEvents();
    QVERIFY(applied.isEmpty());

    // A renamed action (Pause becomes Resume) keeps its symbol on its renamed item
    QMenu *tools = nullptr;
    for (const QAction *action : barActions) {
        if (ActionManager::actionKey(action) == QLatin1String("tools"))
            tools = action->menu();
    }
    QAction *pause = nullptr;
    const auto toolsActions = tools->actions();
    for (QAction *action : toolsActions) {
        if (ActionManager::actionKey(action) == QLatin1String("pause"))
            pause = action;
    }
    QVERIFY(pause);
    const QString pauseText = pause->text();
    emit tools->aboutToShow();
    applied.clear();
    pause->setText(QStringLiteral("Res&ume"));
    QCoreApplication::processEvents();
    QCOMPARE(applied, QList<QMenu *>({ tools }));
    emit tools->aboutToHide();
    const int pauseIndex = toolsActions.indexOf(pause);
    QCOMPARE(ActionManager::nativeMenuSymbols(toolsActions, nativeItemsOf(tools)).at(pauseIndex),
             QStringList("pause"));
    pause->setText(pauseText);
    QCoreApplication::processEvents();

    // Set up once for each menu (the Window menu is in every menu bar)
    ActionManager::keepMenuSymbols(view);
    ActionManager::keepMenuSymbols(view);
    applied.clear();
    emit view->aboutToShow();
    QCOMPARE(applied, QList<QMenu *>({ view }));
}

void MenuTests::systemImagesStay()
{
    using MenuSymbols::ImageOwner;
    using MenuSymbols::Versions;
    const Versions tahoe26 = { 26, 26 };
    const Versions tahoeOldSdk = { 26, 15 };
    const Versions sequoia = { 15, 26 };
    const auto decide = [](const QString &selector, bool hasImage, ImageOwner owner,
                           const Versions &versions) {
        const bool writes = MenuSymbols::writesSymbol(selector, hasImage, owner, versions);
        return qMakePair(writes, owner);
    };

    // Bom's own item (Qt's dispatching selector), no image: Bom's symbol, again after Qt clears it
    QCOMPARE(decide("itemFired:", false, ImageOwner::Unknown, tahoe26),
             qMakePair(true, ImageOwner::Bom));
    QCOMPARE(decide("itemFired:", false, ImageOwner::Bom, tahoe26),
             qMakePair(true, ImageOwner::Bom));
    // and also with Bom's symbol on it from before
    QCOMPARE(decide("itemFired:", true, ImageOwner::Bom, tahoe26),
             qMakePair(true, ImageOwner::Bom));

    // An item with an image before Bom's first write keeps it, then and on every later pass
    QCOMPARE(decide("itemFired:", true, ImageOwner::Unknown, sequoia),
             qMakePair(false, ImageOwner::System));
    QCOMPARE(decide("itemFired:", false, ImageOwner::System, sequoia),
             qMakePair(false, ImageOwner::System));

    // A standard command: AppKit's image on macOS 26 with its SDK, even before it appears...
    for (const char *selector :
         { "hide:", "hideOtherApplications:", "unhideAllApplications:", "terminate:",
           "performMiniaturize:", "performZoom:", "arrangeInFront:", "toggleFullScreen:", "copy:",
           "paste:", "orderFrontStandardAboutPanel:", "orderFrontPreferencesPanel:",
           "orderFrontCharacterPalette:", "startDictation:" }) {
        QCOMPARE(decide(selector, false, ImageOwner::Unknown, tahoe26),
                 qMakePair(false, ImageOwner::Bom));
        // (macOS 26 hands AppKit's image out through NSMenuItem.image)
        QCOMPARE(decide(selector, true, ImageOwner::Unknown, tahoe26),
                 qMakePair(false, ImageOwner::Bom));
        // ... and Bom's fallback on older systems, or with an older SDK even where macOS 26 hands
        // its image out
        QCOMPARE(decide(selector, false, ImageOwner::Unknown, sequoia),
                 qMakePair(true, ImageOwner::Bom));
        QCOMPARE(decide(selector, true, ImageOwner::Unknown, tahoeOldSdk),
                 qMakePair(true, ImageOwner::Bom));
    }
    // Quit before and after Qt pairs it with Bom's action (terminate:, then Qt's selector, which
    // AppKit has no image for)
    ImageOwner quit = ImageOwner::Unknown;
    QVERIFY(!MenuSymbols::writesSymbol("terminate:", true, quit, tahoe26));
    QVERIFY(MenuSymbols::writesSymbol("qt_itemFired:", false, quit, tahoe26));
    QVERIFY(MenuSymbols::writesSymbol("qt_itemFired:", true, quit, tahoe26));

    // Not for Services (it has no action), a window's row or Qt's selector
    QCOMPARE(MenuSymbols::appKitDrawsImage(QString(), tahoe26), false);
    QCOMPARE(MenuSymbols::appKitDrawsImage("makeKeyAndOrderFront:", tahoe26), false);
    QCOMPARE(MenuSymbols::appKitDrawsImage("qt_itemFired:", tahoe26), false);
}

void MenuTests::renderShots()
{
    // For looking at the Windows and Linux menus: BOM_RENDER_DIR=<dir>
    const QString outDir = qEnvironmentVariable("BOM_RENDER_DIR");
    if (outDir.isEmpty())
        QSKIP("Set BOM_RENDER_DIR to render the menus");
    QVERIFY(QDir().mkpath(outDir));
    const bool hidden = QCoreApplication::testAttribute(Qt::AA_DontShowIconsInMenus);
    QCoreApplication::setAttribute(Qt::AA_DontShowIconsInMenus, false);
    const auto barActions = menuBar->actions();
    for (const QAction *barAction : barActions) {
        if (!barAction->menu())
            continue;
        // A copy with the line icons, as Windows and Linux build it
        QMenu menu;
        const auto actions = barAction->menu()->actions();
        for (const QAction *action : actions) {
            if (action->isSeparator()) {
                menu.addSeparator();
                continue;
            }
            BomGlyph glyph = BomGlyph::Info;
            const bool hasGlyph = ActionManager::menuGlyph(ActionManager::actionKey(action), glyph);
            QAction *copy = menu.addAction(hasGlyph ? glyphIcon(glyph) : QIcon(), action->text());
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
        const QString name = QString(barAction->text()).remove(u'&').toLower();
        QVERIFY(image.save(QStringLiteral("%1/menu-lineicons-%2.png").arg(outDir, name)));
    }
    QCoreApplication::setAttribute(Qt::AA_DontShowIconsInMenus, hidden);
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
    MenuTests menuTests;
    return QTest::qExec(&menuTests, argc, argv);
}

#include "tst_menutests.moc"
