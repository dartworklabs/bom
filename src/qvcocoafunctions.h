#ifndef QVCOCOAFUNCTIONS_H
#define QVCOCOAFUNCTIONS_H

#include "openwith.h"
#include "photometadata.h"

#include <QWindow>
#include <QMenu>

#include <functional>

class QWidget;

class QVCocoaFunctions
{
public:
    static void showMenu(QMenu *menu, const QPoint &point, QWindow *window);

    static void setUserDefaults();

    static void setFullSizeContentView(QWindow *window, const bool enable);

    // Hides the titlebar's text and background, leaving only the window controls
    static void setTitlebarHidden(bool isHidden, QWindow *window);

    // 0 follows the system's appearance, 1 is always light (Aqua), 2 always dark (Dark Aqua)
    static void setAppAppearance(int mode);

    // Whether the app looks dark right now, with setAppAppearance's choice applied
    static bool isEffectiveAppearanceDark();

    static int getObscuredHeight(QWindow *window);

    static int getTitlebarHeight(QWindow *window);

    static bool startSystemMove(QWidget *widget);

    static void performWindowDrag(QWidget *widget);

    static void closeWindow(QWindow *window);

    static void setWindowMenu(QMenu *menu);

    static void setAlternate(QMenu *menu, int index);

    // Puts each item's SF Symbol (ActionManager::nativeMenuSymbols) on the menu's native items, and
    // on its submenus' too if recursive. Qt clears an item's image whenever it updates the item, so
    // ActionManager::keepMenuSymbols calls it again. Needs macOS 11; nothing before.
    static void setMenuSymbols(QMenu *menu, bool recursive = false);

    // SF Symbols for the items AppKit and Qt put in the application and Window menus (About,
    // Settings, Hide, Quit, Minimize…), now and each time the menu bar is used
    static void watchStandardMenuSymbols();

    // Whether this macOS has an SF Symbol of that name
    static bool hasSystemSymbol(const QString &name);

    static void setDockRecents(const QStringList &recentPathsList);

    static QList<OpenWith::OpenWithItem> getOpenWithItems(const QString &filePath);

    struct TrashResult
    {
        bool success = false;
        QString pathInTrash;
        // The location has no Trash (e.g. a Synology Drive folder or some network volumes).
        bool trashUnsupported = false;
        // The file can't be changed at all, so deleting it immediately would fail too.
        bool permissionDenied = false;
        QString errorDescription;
    };

    static TrashResult moveToTrash(const QString &filePath);

    // Shows macOS's share menu for the file, pointing at anchor (in window's coordinates, e.g. a
    // button's rect in the button)
    static void showSharePicker(const QString &path, QWidget *window, const QRect &anchor);

    static QByteArray getIccProfileForWindow(const QWindow *window);

    // Calls callback when the color profile of the display showing the window changes, until the
    // window is destroyed
    static void observeColorProfileChanges(QWindow *window, const std::function<void()> &callback);

    // The info panel's (spec §6.3, in qvcocoaphotoinfo.mm). What the photo's metadata says: when
    // it was taken, the camera and where. Reads the file's properties with ImageIO, no pixels and
    // nothing cached. It can wait while a cloud drive downloads the file, so it is for a worker
    // thread, never the GUI's.
    static PhotoMetadata readPhotoMetadata(const QString &path);

    // A date and time as the language writes them, long date and short time ("December 2, 2026
    // at 7:39 PM"; "2026년 12월 2일 오후 7:39"): the clock time the QDateTime holds, in its own
    // zone or offset, whatever this Mac's time zone and region
    static QString formatDateTime(const QDateTime &dateTime, const QString &language);

    // Looks up the name of the place at a point (its city and country, in the language) and calls
    // done with it on the GUI thread, or with nothing when there is none or the lookup fails.
    // MapKit on macOS 26 and later, Core Location before; both are loaded on first use. Returns
    // what cancels the request (on the GUI thread; done may still come after it, with nothing).
    static std::function<void()> reverseGeocode(double latitude, double longitude,
                                                const QString &language,
                                                const std::function<void(const QString &)> &done);
};

#endif // QVCOCOAFUNCTIONS_H
