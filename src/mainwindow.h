#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "qvimagecore.h"
#include "qvgraphicsview.h"
#include "openwith.h"
#include "bomrename.h"
#include "bomresizer.h"
#ifdef QV_BUILDING_TESTS
#  include "qvcocoafunctions.h"
#endif

#include <QMainWindow>
#include <QPointer>
#include <QShortcut>
#include <QNetworkAccessManager>
#include <QStack>

#include <functional>

class BomCantOpenView;
class BomControlBar;
class BomEmptyView;
class BomInfoPanel;
class BomRenameWindow;
class BomRotationSaver;
class BomToast;

namespace BomEdit {
class Window;
}

namespace Ui {
class MainWindow;
}

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    struct DeletedPaths
    {
        QString pathInTrash;
        QString previousPath;
        // Which item is at pathInTrash just after it went there (see trashItemIdentity in the
        // .cpp): only that item is put back. Never empty: without it there is no Undo.
        QString identity;

        bool operator==(const DeletedPaths &other) const
        {
            return pathInTrash == other.pathInTrash && previousPath == other.previousPath
                    && identity == other.identity;
        }
    };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void requestPopulateOpenWithMenu();

    void populateOpenWithMenu(const QList<OpenWith::OpenWithItem> openWithItems);

    void updateWindowTitle();

    void updateWindowFilePath();

    void setWindowSize();

    bool getIsPixmapLoaded() const;

    void setJustLaunchedWithImage(bool value);

    QScreen *screenContaining(const QRect &rect);

    void openRecent(int i);

    void openUrl(const QUrl &url);

    void pickUrl();

    void reloadFile();

    void openContainingFolder();

    // That file in the Finder (Explorer, the file manager)
    void showInFolder(const QString &path);

    void openWith(const OpenWith::OpenWithItem &exec);

    // The info panel on the right of the photo (spec §6.3), for this window until it closes: the
    // bar's Info, the File menu's item and its shortcut open and close it
    void toggleInfoPanel();
    void setInfoPanelOpen(bool open);
    bool isInfoPanelOpen() const;

    void askDeleteFile(bool permanent);

    void deleteFile(bool permanent);

    QString deleteFileLinuxFallback(const QString &path, bool putBack);

    // Edit > Undo: puts the newest deletion back from the Trash and shows it
    void undoDelete();

    // Puts this deletion back from the Trash and shows the photo again, if it is still waiting to
    // be undone and its item is still the one in the Trash (else it says it couldn't find it). The
    // note after a deletion undoes its own this way. It takes its own copy, as undoing takes the
    // entry off the stack before it opens the photo.
    void undoDeletion(DeletedPaths deletion);

    // The deletions Undo can still put back, the newest on top
    const QStack<DeletedPaths> &getDeletedFiles() const { return lastDeletedFiles; }

    void copy();

    void paste();

    // Rename… (spec §6.15): the photo showing, or its folder's photos, renamed by a rule
    void rename();

    // Renames as the changes say (BomRename::apply, which first checks them and the photos the
    // preview showed keeping their names, unchanged), shows the photo under its new name, and
    // offers Undo on a note, which puts every name back. What the Rename… window calls.
    BomRename::Result renamePhotos(const QList<BomRename::Change> &changes,
                                   const QList<BomRename::Change> &unchanged);
    // Puts the names back, all of them or none: changes are the renames done, each with the file
    // as it was seen at its new name, told apart by size and time where the renaming did so
    void undoRename(const QList<BomRename::Change> &changes, bool bySizeAndTime = false);

    // The note after renaming: "Renamed", or "Renamed %n Photos" for more than one
    static QString renamedText(int count);
    // Resize… (spec §6.15) for the photo showing, as a sheet on this window
    void openResizeWindow();

    // A Resize… or Rename… sheet is open on this window, or Resize…'s Undo is under way: until it
    // closes or ends, nothing else turns, moves or renames the window's photos and no other sheet
    // opens (spec §6.15). Their actions are disabled then and refuse if asked all the same (the
    // macOS menu bar sends its items to the last photo window used, sheet or not).
    bool isEditBusy() const;

    void zoomIn();

    void zoomOut();

    void resetZoom();

    void originalSize();

    void rotateRight();

    void rotateLeft();

    void mirror();

    void flip();

    void firstFile();

    void previousFile();

    void nextFile();

    void lastFile();

    void randomFile();

    void saveFrameAs();

    void pause();

    void nextFrame();

    void decreaseSpeed();

    void resetSpeed();

    void increaseSpeed();

    void toggleFullScreen();

    // Share: macOS's share menu pointing at anchorRect in anchor (the whole of the bar's Share
    // button by default), elsewhere the Open With menu above it
    void sharePhoto(QWidget *anchor = nullptr, const QRect &anchorRect = QRect());
    // The same for a file of its own (the info panel's photo)
    void shareFile(const QString &path, QWidget *anchor, const QRect &anchorRect = QRect());

    // A note over the photo, 10 above the bar (or in its place while it is hidden), with an action
    // such as "Undo" after it. A new note replaces the one showing.
    void showToast(const QString &text, const QString &actionText, std::function<void()> onAction,
                   int msec = 4000);

    // The note after moving a photo to the Trash (spec §6.8), and its action. The notes name the
    // Trash as the system does: the Recycle Bin on Windows (trashIsRecycleBin()); the words for
    // either are there on every system.
    static QString movedToTrashText();
    static QString movedToTrashText(bool recycleBin);
    static QString undoText();
    // The note when Undo finds another item, or none, where the photo went in the Trash
    static QString notInTrashText();
    static QString notInTrashText(bool recycleBin);
    static bool trashIsRecycleBin();

    // The notes after rotating a photo (spec §6.13): saved turned in its file ("Rotated · Undo"),
    // or turned on screen only, as its file can't keep it (macOS; elsewhere photos turn on screen
    // only and nothing is said)
    static QString rotatedText();
    static QString notSavedRotatedText();
    // The note when that Undo finds the photo changed since it was saved, and leaves it
    static QString notUndoneText();

    // Which item a "gio info" listing of a trash:/// item describes (Linux with a Qt older than
    // 5.15, which deletes through gio): its device and inode with its size and modification time,
    // or where the backend gives no device and inode, its size and modification time alone (the
    // name being the item asked about); empty without a size and time. Public for tests.
    static QString identityFromGioInfo(const QString &output);

    // Which file a version read by the image core is (on Windows: the volume, the file ID, 128 bits
    // where the system gives them, the size and the last write time), or empty for an unknown one.
    // Public for tests.
    static QString identityFromFileVersion(const QVImageCore::FileVersion &version);

#ifdef QV_BUILDING_TESTS
    // For tests: what moving a file to the Trash does instead, so no test reaches the real Trash
    // (with none set, nothing moves). Deleting then goes the macOS way on every platform: the photo
    // stays open while the file moves, and a location without a Trash offers to delete at once.
    using TrashFunction = std::function<QVCocoaFunctions::TrashResult(const QString &filePath)>;
    static void setTrashForTests(TrashFunction trash);
#endif

    // Whether the apps that open the photo showing are still being looked up (Open With, Share)
    bool isOpenWithLookupPending() const;

    int getTitlebarOverlap() const;

    // The user's own background colour, or else the theme's canvas
    QColor getBackgroundColor() const;

    const QVImageCore::FileDetails &getCurrentFileDetails() const
    {
        return graphicsView->getCurrentFileDetails();
    }

    // The file that Open With, Show in Finder and the like act on: the photo shown, or for a file
    // that couldn't be opened, the one its read tried (the path, or the file found by adding an
    // extension to it)
    QString getActionFilePath() const;

public slots:
    void openFile(const QString &fileName);

    void toggleSlideshow();

    void slideshowAction();

    void cancelSlideshow();

    void fileChanged();

    void disableActions();

protected:
    bool event(QEvent *event) override;

    bool eventFilter(QObject *watched, QEvent *event) override;

    void contextMenuEvent(QContextMenuEvent *event) override;

    void showEvent(QShowEvent *event) override;

    void closeEvent(QCloseEvent *event) override;

    void changeEvent(QEvent *event) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseDoubleClickEvent(QMouseEvent *event) override;

    void paintEvent(QPaintEvent *event) override;

    void fullscreenChanged();

protected slots:
    void settingsUpdated();
    void shortcutsUpdated();

private:
#ifdef QV_TEST_IDENTITY
    // Builds for manual testing only: Rename… posed for screenshots (BOM_TEST_OPEN=rename and the
    // BOM_TEST_RENAME_* variables), and the made-up result of a rename that couldn't put every
    // photo back
    void poseRename();
    BomRename::Result posedRecovery() const;
#endif

    void finishDelete(const QString &filePath, const QString &trashFilePath);

    // Opens Resize… or Rename… on this window; the window's actions follow it opening and closing
    void openEditSheet(BomEdit::Window *sheet);
    // A Resize… job's Undo (or Try Again), its photos' turns written first
    void undoResize(quint64 id);

    // "Moved to Trash · Undo" for this deletion, in place of any note showing
    void showDeletionNote(const DeletedPaths &deletion);

    // The photo showing was just turned on screen by quarterTurns clockwise: its file is to follow
    void saveTurn(int quarterTurns);
    // "Rotated · Undo" for a group of turns saved to the file at path
    void showRotationNote(const QString &path, quint64 group);
    // Turns of the photo at path couldn't be saved: while it shows, they stay on screen (also when
    // it is read again) and the note says so; nothing is said for a photo left already
    void showTurnsKeptOnScreen(const QString &path);
    // That note's Undo: the photo turns back on screen at once, and its file follows
    void undoRotation(const QString &path, quint64 group);

    // Shows the empty window's guide while there is no photo and none is loading
    void updateEmptyView();

    // Shows why the file couldn't be opened while it is the window's and no other is on its way
    void updateCantOpenView();
    // Centres that view in the photo area below the titlebar, above the bar
    void placeCantOpenView();

    // The apps that open a file, then "Other...", as a menu next to anchor (or the place in it):
    // Share's menu where there is no share menu, and Open in Another App's
    void showOpenWithMenu(const QString &path, QWidget *anchor, const QRect &anchorRect = QRect());

    // Places the bar in the photo area, the note above it and the "Loading…" pill above both
    void layoutOverlays();

    // The bar's "3 / 9": the place of the photo showing
    void updateBarPosition();

    // Tells the info panel about the photo showing (or the file that couldn't be opened)
    void updateInfoPanel();

    // The bar's Info: "on" while the panel is open where it has room, and usable where it has room
    void updateInfoButton();

    // The share menu's apps for its file, then "Other..."
    void fillShareMenu();

    // Where the share menu goes: next to its button (above it when there is room), wholly inside
    // the screen's available area and never over the button. Too big for every side, it keeps as
    // many apps as fit (shortened to the width) and "Other..." last.
    QRect placeShareMenu();
    // The available area of the screen the share menu's button is on (or nearest to)
    QRect shareMenuArea() const;
    // Leaves out apps from the end, and shortens their names, until the menu fits room
    void fitShareMenu(const QSize &room);

    void showErrorMessage(const QString &text, const QString &informativeText = {});

    // Renames the files, then lists the folder again and follows the photo showing to its new
    // name (or, after a failure that couldn't put it back, to wherever it was left)
    BomRename::Result renameFiles(const QList<BomRename::Change> &changes,
                                  const QList<BomRename::Change> &unchanged,
                                  bool bySizeAndTime = false);

    // Pause says Resume while the animation showing is paused (by the user), Pause otherwise
    void updatePauseActions();

    // After Resize…: the note with its Undo, the smaller photo shown in place of the original; and
    // after its Undo, the photos shown as they were again
    void resizeFinished(const BomResizer::Result &result);
    void resizeUndone(const BomResizer::UndoResult &result);

#if defined COCOA_LOADED || defined QV_BUILDING_TESTS
    void askDeleteImmediately(const QString &filePath, const QString &identity,
                              const QString &reason);
#endif

    Ui::MainWindow *ui;
    QVGraphicsView *graphicsView;

    BomEmptyView *emptyView;

    BomCantOpenView *cantOpenView = nullptr;

    BomControlBar *controlBar;

    BomToast *toast;

    BomInfoPanel *infoPanel;

    // The Rename… window while it is open
    QPointer<BomRenameWindow> renameWindow;
    // Writes the turns a photo is given into its file (spec §6.13)
    BomRotationSaver *rotationSaver;
    // The group of turns the note showing offers to undo, if it is one's
    QString noteRotationPath;
    quint64 noteRotationGroup = 0;

    // Where there is no share menu, Share shows the apps that open the photo: the last ones found
    // (and the file they are for, and the file a lookup is under way for), and the menu showing
    // them for a file
    QList<OpenWith::OpenWithItem> resolvedOpenWithItems;
    QString resolvedOpenWithPath;
    QString requestedOpenWithPath;
    QPointer<QMenu> shareMenu;
    QString shareMenuPath;
    // The button the share menu shows next to, on the screen
    QRect shareMenuAnchor;
    // A lookup of the apps that open the photo is under way
    bool openWithLookupRunning = false;

    bool layingOutOverlays = false;

    // The right-click menus (spec §6.12): on a photo, and on the empty window
    QMenu *contextMenu;
    QMenu *emptyContextMenu;
    // The photo menu's items for animated images, and the separator above them
    QList<QAction *> animationContextActions;
    // Where the last right-click menu opened, for Share from it
    QPoint contextMenuPoint;
    QMenu *virtualMenu;

    QTimer *slideshowTimer;

    QShortcut *escShortcut;

    QColor customBackgroundColor;

    bool justLaunchedWithImage;

    Qt::WindowStates storedWindowState;

    QNetworkAccessManager networkAccessManager;

    QStack<DeletedPaths> lastDeletedFiles;
    // The deletion the note showing offers to undo, if it is one's
    DeletedPaths noteDeletion;

    // Resize…'s work and its Undo
    BomResizer *resizer;

    QTimer *populateOpenWithTimer;
    QFutureWatcher<QList<OpenWith::OpenWithItem>> openWithFutureWatcher;

#ifdef COCOA_LOADED
    bool isObservingColorProfile = false;
#endif
};

#endif // MAINWINDOW_H
