#include <QtTest>

#include "actionmanager.h"
#include "bomglyphs.h"
#include "qvapplication.h"
#ifdef COCOA_LOADED
#  include "qvcocoafunctions.h"
#endif

#include <QMenuBar>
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
    void menuOrderMatchesSpec();
    void wording();
    void gitHubItemOpensTheRepository();
    void lineIconsDraw();
    void nativeTitlesDropMnemonics();
    void renderShots();

private:
    // A menu's items by key, "-" for a separator
    static QStringList keysOf(const QMenu *menu);

    // Every menu of the menu bar and the context menu, with their submenus
    QList<QMenu *> allMenus() const;

    QMenuBar *menuBar = nullptr;
    // For its context menu; never shown
    MainWindow *window = nullptr;
};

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
    menuBar = qvApp->getActionManager().buildMenuBar();
    window = new MainWindow;
}

void MenuTests::cleanupTestCase()
{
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
            QVERIFY2(!ActionManager::menuSymbolName(key).isEmpty(), qPrintable(key));
            BomGlyph glyph;
            QVERIFY2(ActionManager::menuGlyph(key, glyph), qPrintable(key));
#ifndef Q_OS_MACOS
            // Windows and Linux show the line icon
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
        symbols << ActionManager::menuSymbolName(key);
    symbols << "eye.slash" << "rectangle.stack" << "macwindow.on.rectangle" << "power"
            << "minus.rectangle" << "plus.rectangle" << "info.circle" << "gearshape";
    const QStringList allSymbols = symbols;
    for (const QString &symbol : allSymbols)
        QVERIFY2(QVCocoaFunctions::hasSystemSymbol(symbol), qPrintable(symbol));
#endif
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

    // No menu item in Korean ends in "..." rather than "…"
    const auto menus = allMenus();
    for (const QMenu *menu : menus) {
        const auto actions = menu->actions();
        for (const QAction *action : actions) {
            if (action->isSeparator() || action->text().isEmpty())
                continue;
            const QString translated = ko("ActionManager", action);
            QVERIFY2(!translated.contains(QLatin1String("...")), qPrintable(translated));
        }
    }
}

void MenuTests::gitHubItemOpensTheRepository()
{
    // The About window's link
    QCOMPARE(ActionManager::repositoryUrl(),
             QUrl(QStringLiteral("https://github.com/" QV_GITHUB_REPO)));
    QVERIFY(ActionManager::repositoryUrl().isValid());
    QVERIFY(ActionManager::repositoryUrl().path().count(u'/') == 2);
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
    // A disabled item's icon is the disabled text colour
    const QIcon trash = glyphIcon(BomGlyph::Trash);
    QVERIFY(!trash.pixmap(QSize(16, 16), QIcon::Disabled).isNull());
}

void MenuTests::nativeTitlesDropMnemonics()
{
#ifdef COCOA_LOADED
    // How the native items are matched with their actions
    QCOMPARE(QVCocoaFunctions::nativeMenuTitle("Flip &Horizontal"), QString("Flip Horizontal"));
    QCOMPARE(QVCocoaFunctions::nativeMenuTitle("가로로 뒤집기(&H)"), QString("가로로 뒤집기"));
    QCOMPARE(QVCocoaFunctions::nativeMenuTitle("열기 (&O)…"), QString("열기…"));
    QCOMPARE(QVCocoaFunctions::nativeMenuTitle("Save Frame &As..."), QString("Save Frame As..."));
    QCOMPARE(QVCocoaFunctions::nativeMenuTitle("Copy && Paste"), QString("Copy & Paste"));
#else
    QSKIP("Native menu items are macOS only");
#endif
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
