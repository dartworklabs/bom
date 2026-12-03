#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "qvimagecore.h"
#include "qvgraphicsview.h"
#include "openwith.h"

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
class BomToast;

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

    void undoDelete();

    void copy();

    void paste();

    void rename();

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
    void finishDelete(const QString &filePath, const QString &trashFilePath);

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

    // Pause says Resume while the animation showing is paused (by the user), Pause otherwise
    void updatePauseActions();

#ifdef COCOA_LOADED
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

    QTimer *populateOpenWithTimer;
    QFutureWatcher<QList<OpenWith::OpenWithItem>> openWithFutureWatcher;

#ifdef COCOA_LOADED
    bool isObservingColorProfile = false;
#endif
};

#endif // MAINWINDOW_H
