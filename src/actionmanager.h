#ifndef MENUBUILDER_H
#define MENUBUILDER_H

#include "bomglyphs.h"
#include "mainwindow.h"
#include "menusymbols.h"

#include <QMenuBar>
#include <QMultiHash>
#include <QUrl>

#include <functional>

class ActionManager : public QObject
{
    Q_OBJECT
public:
    struct SRecent
    {
        QString fileName;
        QString filePath;

        bool operator==(const SRecent other) const
        {
            return (fileName == other.fileName && filePath == other.filePath);
        }

        operator QString() const { return "SRecent(" + fileName + ", " + filePath + ")"; }
    };

    static QList<QAction *> getAllNestedActions(const QList<QAction *> &givenActionList)
    {
        QList<QAction *> totalActionList;
        for (const auto &action : givenActionList) {
            if (action->isSeparator())
                continue;

            if (action->menu())
                totalActionList.append(getAllNestedActions(action->menu()->actions()));

            totalActionList << action;
        }
        return totalActionList;
    }

    static QList<QAction *> getAllActionsOfType(const QList<QAction *> &givenActionList,
                                                const QString &type)
    {
        QList<QAction *> allActionsOfType;

        const auto allNestedActions = getAllNestedActions(givenActionList);
        for (const auto &action : allNestedActions) {
            if (action->data() == type)
                allActionsOfType << action;
        }

        return allActionsOfType;
    }

    static QVariantList recentsListToVariantList(const QList<SRecent> &recentsList)
    {
        QVariantList variantList;
        for (const auto &recent : recentsList) {
            QStringList stringList = { recent.fileName, recent.filePath };
            variantList.append(QVariant(stringList));
        }
        return variantList;
    }

    static QList<SRecent> variantListToRecentsList(const QVariantList &variantList)
    {
        QList<SRecent> recentsList;
        for (const auto &variant : variantList) {
            auto stringList = variant.toStringList();
            recentsList.append({ stringList.value(0), stringList.value(1) });
        }
        return recentsList;
    }

    explicit ActionManager(QObject *parent = nullptr);
    ~ActionManager() override;

    void settingsUpdated();

    QAction *addCloneOfAction(QWidget *parent, const QString &key);

    QAction *getAction(const QString &key) const;

    QList<QAction *> getAllInstancesOfAction(const QString &key) const;

    QList<QAction *> getAllClonesOfAction(const QString &key) const;

    QList<QAction *> getAllClonesOfAction(const QString &key, QWidget *parent) const;

    QList<QMenu *> getAllClonesOfMenu(const QString &key) const;

    QList<QMenu *> getAllClonesOfMenu(const QString &key, QWidget *parent) const;

    void untrackClonedActions(const QList<QAction *> &actions);

    void untrackClonedActions(const QMenu *menu);

    void untrackClonedActions(const QMenuBar *menuBar);

    void hideAllInstancesOfAction(const QString &key);

    QMenuBar *buildMenuBar(QWidget *parent = nullptr);

    QMenu *buildViewMenu(bool addIcon = true, QWidget *parent = nullptr);

    QMenu *buildToolsMenu(bool addIcon = true, QWidget *parent = nullptr);

    QMenu *buildHelpMenu(bool addIcon = true, QWidget *parent = nullptr);

    QMenu *buildRecentsMenu(bool includeClearAction = true, QWidget *parent = nullptr);

    void loadRecentsList();

    void saveRecentsList();

    void addFileToRecentsList(const QFileInfo &file);

    void auditRecentsList();

    void clearRecentsList();

    void updateRecentsMenu();

    QMenu *buildOpenWithMenu(QWidget *parent = nullptr);

    static void actionTriggered(QAction *triggeredAction);

    static void actionTriggered(QAction *triggeredAction, MainWindow *relevantWindow);

    static QIcon getCacheableMenuIcon(const QString &cacheKey, const QIcon &icon);

    // An action's key, the first string of its data ("open"); a submenu's own action has the
    // submenu's key ("recents")
    static QString actionKey(const QAction *action);

    // What a menu item of an action or submenu shows beside its words: an SF Symbol on macOS (as
    // macOS 26's own apps; the first of the names this macOS has), a Bom glyph on Windows and
    // Linux. Empty, or false, for keys that have none (the recent files and the apps under Open
    // With show their own icons).
    static QStringList menuSymbolNames(const QString &key);
    static bool menuGlyph(const QString &key, BomGlyph &glyph);

    // The SF Symbols for a menu's native items, given the menu's actions: for each item, the
    // names its action has, or none for an item no action of the menu made or whose action can't
    // be told (see MenuSymbols::match)
    static QVector<QStringList> nativeMenuSymbols(const QList<QAction *> &actions,
                                                  const QVector<MenuSymbols::Entry> &items);

    // Keeps the SF Symbols on a menu's native items and its submenus': puts them on now unless
    // applyNow is false (a context menu puts them on as it pops up), as the menus open, and after
    // their actions change. Each menu is set up once. Nothing outside macOS.
    static void keepMenuSymbols(QMenu *menu, bool applyNow = true);

    // What keepMenuSymbols calls to put them on (tests watch it; an empty function turns it off).
    // Returns the one it replaces.
    static std::function<void(QMenu *)>
    setMenuSymbolApplier(const std::function<void(QMenu *)> &applier);

    // The repository the Help menu's "Bom on GitHub" opens, the one the About window links to
    static QUrl repositoryUrl();

    const QList<SRecent> &getRecentsList() const { return recentsList; }

    const QHash<QString, QAction *> &getActionLibrary() const { return actionLibrary; }

    int getRecentsListMaxLength() const { return recentsListMaxLength; };
    int getOpenWithMaxLength() const { return openWithMaxLength; };

signals:
    void recentsMenuUpdated();

protected:
    void initializeActionLibrary();

    // A submenu's icon in a context menu: Bom's line icon, or the theme's on macOS
    static QIcon submenuIcon(const QString &key, const QIcon &themeIcon);

    static bool hasAncestor(QObject *object, QObject *ancestor);

private:
    QHash<QString, QAction *> actionLibrary;

    QMultiHash<QString, QAction *> actionCloneLibrary;

    QMultiHash<QString, QMenu *> menuCloneLibrary;

    QMenu *windowMenu;

    QList<SRecent> recentsList;

    QTimer *recentsSaveTimer;

    // Settings
    bool isSaveRecentsEnabled;
    int recentsListMaxLength;
    int openWithMaxLength;
};

#endif // MENUBUILDER_H
