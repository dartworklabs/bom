#ifndef QVCOCOAFUNCTIONS_H
#define QVCOCOAFUNCTIONS_H

#include "openwith.h"
#include "photometadata.h"
#include "photorotation.h"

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

    // The Window menu, with Minimize and Zoom in the words given (AppKit adds the rest)
    static void setWindowMenu(QMenu *menu, const QString &minimizeText, const QString &zoomText);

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

    // Turning a photo in its file (spec §6.13, in qvcocoaorientation.mm, which needs no window).
    // A photo's bytes with its orientation turned by quarterTurns clockwise as it shows, or set to
    // orientation when that is 1–8, copied by ImageIO without touching the pixels or anything else
    // (CGImageDestinationCopyImageSource), and read back to check. Only for JPEG, HEIC/HEIF and
    // TIFF holding one image; otherwise, or when ImageIO fails, empty with why in error (and
    // unsupported set for a kind of file it can't do). The data unchanged when the orientation
    // already is the one asked for. previous and now get the orientation before and after.
    static QByteArray reorientImageData(const QByteArray &data, int quarterTurns, int orientation,
                                        int *previous, int *now, QString *error, bool *unsupported);

    // Turns the file at path so, if it is still the file expected (its version, and its change time
    // too unless expected doesn't ask: an Undo asks) and the person may change it: the turned copy
    // goes to a new file beside it, is read back and checked, and then takes the file's place in
    // one step if the file is still the version read (NSFileManager's replace, which keeps its
    // permissions, creation date, Finder tags and other extended attributes). Its modification
    // date is the new one, so sync clients see the change (owner, 2026-12-04). A path that is a
    // symbolic link turns the file it leads to, and only while it still leads there. The version
    // and change time returned are those of the file this save put there, checked to be the copy
    // itself with exactly the bytes checked: what an Undo may write to (unknown, matching nothing,
    // when the file there right after isn't that). On any failure the new file goes (or later,
    // when it can't be removed now) and the file stays as it was. It can wait on a cloud or network
    // volume, so it is for a worker thread.
    static PhotoRotation::SaveResult saveOrientation(const QString &path,
                                                     const PhotoRotation::FileIdentity &expected,
                                                     int quarterTurns, int orientation);

#ifdef QV_BUILDING_TESTS
    // For tests: called with the file and its turned copy just before the copy would take the
    // file's place; returning false stops there, as a failure. Tests change the file meanwhile, or
    // end the process there.
    using BeforeReplace = std::function<bool(const QString &path, const QString &copyPath)>;
    static void setBeforeReplaceForTests(BeforeReplace beforeReplace);
    // Called with the file just after the turned copy took its place, before it is told apart
    // from anything that arrived there since; tests put another file there meanwhile
    using AfterReplace = std::function<void(const QString &path)>;
    static void setAfterReplaceForTests(AfterReplace afterReplace);
#endif
};

#endif // QVCOCOAFUNCTIONS_H
