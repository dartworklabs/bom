#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "bomcantopenview.h"
#include "bomcontrolbar.h"
#include "bomeditcontrols.h"
#include "bomemptyview.h"
#include "bominfopanel.h"
#include "bomrenamewindow.h"
#include "bomrotationsaver.h"
#include "bomtheme.h"
#include "bomtoast.h"
#include "menusymbols.h"
#include "bomresizewindow.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"

#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QGraphicsPixmapItem>
#include <QPixmap>
#include <QClipboard>
#include <QCoreApplication>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QDesktopServices>
#include <QContextMenuEvent>
#include <QMovie>
#include <QImageWriter>
#include <QSettings>
#include <QStyle>
#include <QIcon>
#include <QMimeDatabase>
#include <QScreen>
#include <QCursor>
#include <QInputDialog>
#include <QProgressDialog>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QMenu>
#include <QWindow>
#include <QPointer>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QTemporaryFile>
#include <QDir>
#include <QHash>
#include <QLocale>

#ifdef QV_TEST_IDENTITY
#  include "bomeditcontrols.h"
#  include <QLineEdit>
#  include <QTimer>
#  include <QToolTip>
#  include <cerrno>
#  include <limits>
#  include <memory>

namespace {

// Builds for manual testing only (QV_TEST_IDENTITY): the photo window posed for screenshots of the
// real app, from environment variables read once, when the app opens its first window:
//   BOM_TEST_BAR=pinned           the bar up, and it never hides by itself
//   BOM_TEST_BAR_HOVER=<button>   previous, next, rotate, share, delete or info: that button drawn
//                                 under the mouse, with its tooltip (and the bar pinned)
//   BOM_TEST_TOAST=text|action    a note with a do-nothing action, until another replaces it
//   BOM_TEST_ROTATE_NOTE=saved    the note after a rotation saved to the file, "Rotated · Undo"
//                                 (its Undo does nothing); =unsaved, the note for a file that
//                                 can't keep it. In the app's language, until another replaces it
//   BOM_TEST_LOADING=1            the "Loading..." pill
//   BOM_TEST_PANEL=open           the info panel open
// They take effect once the first photo shows. Other builds don't have them. And, for the first
// window only:
//   BOM_TEST_CONTEXT_MENU=photo   the right-click menu at the window's centre, half a second after
//                                 the first photo shows
//   BOM_TEST_CONTEXT_MENU=empty   the empty window's right-click menu there, a second after the
//                                 window opens, if it is still empty
//   BOM_TEST_OPEN=rename          the Rename… window on the photo the app opened with, half a
//                                 second after that photo shows, and in it:
//   BOM_TEST_RENAME_SCOPE=folder  the folder's photos
//   BOM_TEST_RENAME_RULE=<n>      the rule popup at item n, from 0: date taken and number, date
//                                 taken, words and number, date taken and original name
//   BOM_TEST_RENAME_TEXT=<text>   the words, where the rule has them
//   BOM_TEST_RENAME_ACCEPT=1      its main button pressed a second and a half after the window has
//                                 read its photos: real renames, so only on copies
//   BOM_TEST_RENAME_RESULT=recovery  instead, once it has read its photos, what the window shows
//                                 after a rename that couldn't put every photo back, from made-up
//                                 lines (one of them Location unknown, more than the list shows at
//                                 once); nothing is renamed. It opens the window by itself.
//   BOM_TEST_OPEN=resize          the Resize… sheet on the photo the app opened with, half a second
//                                 after it shows
//   BOM_TEST_RESIZE_SCOPE=folder  the sheet on "All N in Folder"
//   BOM_TEST_RESIZE_SAVE=replace  the sheet with Replace the Original chosen
//   BOM_TEST_RESIZE_ACCEPT=1      the sheet's main button pressed a second and a half after it
//                                 opens (once it has read its photos): real files change, so only
//                                 ever on copies
//   BOM_TEST_RESIZE_RESULT=recovery
//                                 instead of the sheet, what a real run shows after an Undo that
//                                 couldn't put everything back (its note and message, with a posed
//                                 sample of places and reasons): no file is read or moved
struct TestPose
{
    bool pinned = false;
    int hover = -1;
    QString toastText;
    QString toastAction;
    QString rotateNote;
    bool loading = false;
    bool panelOpen = false;
    QString contextMenu;
    bool rename = false;
    bool renameFolder = false;
    int renameRule = -1;
    QString renameText;
    bool renameAccept = false;
    bool renameRecovery = false;
    bool openResize = false;
    bool resizeFolder = false;
    bool resizeReplace = false;
    bool resizeAccept = false;
    bool resizeRecovery = false;

    bool isSet() const
    {
        return pinned || hover >= 0 || !toastText.isEmpty() || !rotateNote.isEmpty() || loading
                || panelOpen;
    }
};

const TestPose &testPose()
{
    static const TestPose pose = []() {
        TestPose read;
        read.pinned = qEnvironmentVariable("BOM_TEST_BAR") == QLatin1String("pinned");
        // In BomControlBar::Button's order
        const QStringList buttons = { "previous", "next", "rotate", "share", "delete", "info" };
        read.hover = static_cast<int>(buttons.indexOf(qEnvironmentVariable("BOM_TEST_BAR_HOVER")));
        const QString toast = qEnvironmentVariable("BOM_TEST_TOAST");
        const auto separator = toast.indexOf(QLatin1Char('|'));
        read.toastText = separator < 0 ? toast : toast.left(separator);
        read.toastAction = separator < 0 ? QString() : toast.mid(separator + 1);
        const QString rotateNote = qEnvironmentVariable("BOM_TEST_ROTATE_NOTE");
        if (rotateNote == QLatin1String("saved") || rotateNote == QLatin1String("unsaved"))
            read.rotateNote = rotateNote;
        read.loading = qEnvironmentVariable("BOM_TEST_LOADING") == QLatin1String("1");
        read.panelOpen = qEnvironmentVariable("BOM_TEST_PANEL") == QLatin1String("open");
        read.contextMenu = qEnvironmentVariable("BOM_TEST_CONTEXT_MENU");
        read.renameRecovery =
                qEnvironmentVariable("BOM_TEST_RENAME_RESULT") == QLatin1String("recovery");
        read.rename = qEnvironmentVariable("BOM_TEST_OPEN") == QLatin1String("rename")
                || read.renameRecovery;
        read.renameFolder =
                qEnvironmentVariable("BOM_TEST_RENAME_SCOPE") == QLatin1String("folder");
        bool isNumber = false;
        const int rule = qEnvironmentVariable("BOM_TEST_RENAME_RULE").toInt(&isNumber);
        read.renameRule =
                isNumber && rule >= 0 && rule <= int(BomRename::Preset::DateName) ? rule : -1;
        read.renameText = qEnvironmentVariable("BOM_TEST_RENAME_TEXT");
        read.renameAccept = qEnvironmentVariable("BOM_TEST_RENAME_ACCEPT") == QLatin1String("1");
        read.openResize = qEnvironmentVariable("BOM_TEST_OPEN") == QLatin1String("resize");
        read.resizeFolder =
                qEnvironmentVariable("BOM_TEST_RESIZE_SCOPE") == QLatin1String("folder");
        read.resizeReplace =
                qEnvironmentVariable("BOM_TEST_RESIZE_SAVE") == QLatin1String("replace");
        read.resizeAccept = qEnvironmentVariable("BOM_TEST_RESIZE_ACCEPT") == QLatin1String("1");
        read.resizeRecovery =
                qEnvironmentVariable("BOM_TEST_RESIZE_RESULT") == QLatin1String("recovery");
        return read;
    }();
    return pose;
}

} // namespace
#endif

#ifdef Q_OS_UNIX
#  include <sys/stat.h>
#endif

// Linux with a Qt older than 5.15 (no QFile::moveToTrash) deletes through gio, whose Trash items
// are trash:/// URIs, not paths
#if QT_VERSION < QT_VERSION_CHECK(5, 15, 0) && defined Q_OS_UNIX && !defined Q_OS_MACOS
#  define BOM_GIO_TRASH
#endif

// Which file is at this path: changes when the entry is replaced or rewritten, e.g. by a sync
// client, or when another file takes its place, even one of the same size and modification time;
// empty when nothing is there or it can't be told. On macOS and Linux the device and inode from
// lstat (which sees the directory entry itself, even a symbolic link, as deleting does), on
// Windows the volume and the file's ID as the image core reads them (the 128-bit ID where the
// system has it, which ReFS needs), each with the size and the modification time.
static QString fileIdentity(const QString &path)
{
#ifdef Q_OS_UNIX
    struct stat st;
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
        return {};
#  ifdef Q_OS_DARWIN
    const struct timespec &modified = st.st_mtimespec;
#  else
    const struct timespec &modified = st.st_mtim;
#  endif
    return QStringLiteral("%1:%2:%3:%4.%5")
            .arg(st.st_dev)
            .arg(st.st_ino)
            .arg(st.st_size)
            .arg(modified.tv_sec)
            .arg(modified.tv_nsec);
#elif defined Q_OS_WIN
    // The image core's reading: GetFileInformationByHandleEx(FileIdInfo) for the volume and the
    // full 128-bit ID where the system has it, else GetFileInformationByHandle's 64-bit index, on
    // the extended-length path (beyond MAX_PATH too). It follows a link to its target and knows no
    // folder; a photo the Trash holds is a file.
    return MainWindow::identityFromFileVersion(QVImageCore::getFileVersion(path));
#else
    // No file identity to ask for: the name (the path itself), size and modification time, which
    // another file of that name could share
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink())
        return {};
    return QStringLiteral("%1:%2").arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
#endif
}

QString MainWindow::identityFromFileVersion(const QVImageCore::FileVersion &version)
{
    // Unknown (missing, a folder, unreadable) or changed while read: no identity
    if (version.size < 0)
        return {};
    return QStringLiteral("%1:%2.%3:%4:%5")
            .arg(version.device)
            .arg(version.inodeHigh)
            .arg(version.inode)
            .arg(version.size)
            .arg(version.modified);
}

QString MainWindow::identityFromGioInfo(const QString &output)
{
    // "  standard::size: 1234" and so on, under "attributes:"
    QHash<QString, QString> values;
    const auto lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        const auto separator = trimmed.indexOf(QLatin1String(": "));
        if (separator > 0)
            values.insert(trimmed.left(separator), trimmed.mid(separator + 2));
    }
    const QString size = values.value(QStringLiteral("standard::size"));
    const QString modified = values.value(QStringLiteral("time::modified"));
    if (size.isEmpty() || modified.isEmpty())
        return {};
    const QString time = modified + QLatin1Char('.')
            + values.value(QStringLiteral("time::modified-usec"), QStringLiteral("0"));
    const QString device = values.value(QStringLiteral("unix::device"));
    const QString inode = values.value(QStringLiteral("unix::inode"));
    if (device.isEmpty() || inode.isEmpty()) {
        // A Trash backend that doesn't say which file it is: the name (the URI asked about), size
        // and modification time, which another file of that name could share
        return QStringLiteral("%1:%2").arg(size, time);
    }
    return QStringLiteral("%1:%2:%3:%4").arg(device, inode, size, time);
}

// Which item is at this place in the Trash (see fileIdentity), or empty if there is none or it
// can't be told. gio's trash:/// items are asked of gio.
static QString trashItemIdentity(const QString &pathInTrash)
{
#ifdef BOM_GIO_TRASH
    if (pathInTrash.startsWith(QLatin1String("trash:"))) {
        QProcess process;
        process.start(QStringLiteral("gio"),
                      { QStringLiteral("info"), QStringLiteral("-a"),
                        QStringLiteral("standard::size,time::modified,time::modified-usec,"
                                       "unix::device,unix::inode"),
                        pathInTrash });
        if (!process.waitForFinished() || process.exitStatus() != QProcess::NormalExit
            || process.exitCode() != 0)
            return {};
        return MainWindow::identityFromGioInfo(QString::fromUtf8(process.readAllStandardOutput()));
    }
#endif
    return fileIdentity(pathInTrash);
}

#if defined COCOA_LOADED || defined QV_BUILDING_TESTS
#  ifdef QV_BUILDING_TESTS
// What tests have moving to the Trash do (MainWindow::setTrashForTests)
static MainWindow::TrashFunction &trashForTests()
{
    static MainWindow::TrashFunction trash;
    return trash;
}

void MainWindow::setTrashForTests(TrashFunction trash)
{
    trashForTests() = std::move(trash);
}
#  endif

// Moves the file to the Trash the macOS way: it may stay open meanwhile, and the result tells a
// location without a Trash (e.g. a Synology Drive folder) from other failures. Builds of the tests
// use their stand-in, and without one move nothing: they never reach the real Trash.
static QVCocoaFunctions::TrashResult moveFileToTrash(const QString &filePath)
{
#  ifdef QV_BUILDING_TESTS
    if (const MainWindow::TrashFunction &trash = trashForTests())
        return trash(filePath);
    QVCocoaFunctions::TrashResult refused;
    refused.errorDescription = QStringLiteral("Tests have no Trash");
    return refused;
#  else
    return QVCocoaFunctions::moveToTrash(filePath);
#  endif
}
#endif

// Resize…'s Replace the Original puts originals in the Trash as deleting does: the macOS way (and
// the tests' stand-in), else Qt's, which can't tell a location without a Trash from other failures
static QVCocoaFunctions::TrashResult moveFileToTrashForResize(const QString &filePath)
{
#if defined COCOA_LOADED || defined QV_BUILDING_TESTS
    return moveFileToTrash(filePath);
#else
    QVCocoaFunctions::TrashResult result;
#  if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    QFile file(filePath);
    result.success = file.moveToTrash();
    if (result.success)
        result.pathInTrash = file.fileName();
    else
        result.errorDescription = file.errorString();
#  else
    result.trashUnsupported = true;
#  endif
    return result;
#endif
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_OpaquePaintEvent);

#if defined COCOA_LOADED && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Allow the titlebar to overlap widgets with full size content view
    setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
    centralWidget()->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
#endif

    // Initialize variables
    justLaunchedWithImage = false;
    storedWindowState = Qt::WindowNoState;

    // Initialize graphicsviewkDefaultBufferAlignment
    graphicsView = new QVGraphicsView(this);
    centralWidget()->layout()->addWidget(graphicsView);

    // What the window shows while it has no photo: drop one, open one or pick a recent one. Clicks
    // and drops on it, outside its two buttons, reach the graphics view as on the canvas.
    emptyView = new BomEmptyView(graphicsView);
    emptyView->setCanvas(graphicsView->viewport());
    connect(emptyView, &BomEmptyView::openRequested, this,
            [this]() { QVApplication::pickFile(this); });
    connect(emptyView, &BomEmptyView::recentRequested, this, &MainWindow::openFile);
    connect(emptyView, &BomEmptyView::mimeDataDropped, this, [this](const QMimeData *mimeData) {
        graphicsView->loadMimeData(mimeData);
        updateEmptyView();
    });
    // The graphics view says nothing about a drop until the image is there
    graphicsView->viewport()->installEventFilter(this);

    // What the window shows when the file can't be opened (spec §6.11), under the bar like the
    // guide. Its blank parts are canvas; its pills open the file elsewhere or show where it is.
    cantOpenView = new BomCantOpenView(graphicsView);
    connect(cantOpenView, &BomCantOpenView::openWithRequested, this, [this]() {
        // Only for a file that is still the one it was: one gone or changed since says so instead
        updateCantOpenView();
        if (cantOpenView->isVisible() && cantOpenView->openWithButton()->isVisible())
            showOpenWithMenu(getActionFilePath(), cantOpenView->openWithButton());
    });
    connect(cantOpenView, &BomCantOpenView::reloadRequested, this, &MainWindow::reloadFile);
    connect(cantOpenView, &BomCantOpenView::revealRequested, this,
            &MainWindow::openContainingFolder);
    connect(cantOpenView, &BomCantOpenView::mimeDataDropped, this,
            [this](const QMimeData *mimeData) {
                graphicsView->loadMimeData(mimeData);
                updateEmptyView();
            });

    // Hide fullscreen label by default
    ui->fullscreenLabel->hide();

    // Connect graphicsview signals
    connect(graphicsView, &QVGraphicsView::fileChanged, this, &MainWindow::fileChanged);
    connect(graphicsView, &QVGraphicsView::updatedLoadedPixmapItem, this,
            &MainWindow::setWindowSize);
    connect(graphicsView, &QVGraphicsView::cancelSlideshow, this, &MainWindow::cancelSlideshow);

    // Initialize escape shortcut
    escShortcut = new QShortcut(Qt::Key_Escape, this);
    connect(escShortcut, &QShortcut::activated, this, [this]() {
        if (windowState().testFlag(Qt::WindowFullScreen))
            toggleFullScreen();
    });

    // Enable drag&dropping
    setAcceptDrops(true);

    // The bar over the photo (spec §6.2), and the notes above it
    controlBar = new BomControlBar(graphicsView);
    controlBar->setCanvas(graphicsView->viewport());
    connect(controlBar, &BomControlBar::previousRequested, this, &MainWindow::previousFile);
    connect(controlBar, &BomControlBar::nextRequested, this, &MainWindow::nextFile);
    connect(controlBar, &BomControlBar::rotateRequested, this, &MainWindow::rotateRight);
    connect(controlBar, &BomControlBar::shareRequested, this, [this]() { sharePhoto(); });
    connect(controlBar, &BomControlBar::deleteRequested, this, [this]() { askDeleteFile(false); });
    connect(controlBar, &BomControlBar::infoToggled, this, &MainWindow::setInfoPanelOpen);
    connect(controlBar, &BomControlBar::mimeDataDropped, this, [this](const QMimeData *mimeData) {
        graphicsView->loadMimeData(mimeData);
        updateEmptyView();
    });
    connect(controlBar, &BomControlBar::placementChanged, this, &MainWindow::layoutOverlays);

    toast = new BomToast(graphicsView);
    connect(toast, &BomToast::placementChanged, this, &MainWindow::layoutOverlays);

    // Turns saved to the photo's file (spec §6.13) on macOS; elsewhere they stay on screen only.
    // A write that changed the file leaves the photo on screen as it is, now as that file.
    rotationSaver = new BomRotationSaver(this);
    connect(rotationSaver, &BomRotationSaver::fileWritten, this,
            [this](const QString &path, int quarterTurns, const QVImageCore::FileVersion &version) {
                graphicsView->fileTurned(path, quarterTurns, version);
                // Its size in the panel swaps with a quarter turn
                if (quarterTurns != 0)
                    updateInfoPanel();
            });
    connect(rotationSaver, &BomRotationSaver::rotationSaved, this, &MainWindow::showRotationNote);
    connect(rotationSaver, &BomRotationSaver::rotationNotSaved, this,
            [this](const QString &path) { showTurnsKeptOnScreen(path); });
    connect(rotationSaver, &BomRotationSaver::undoNotSaved, this,
            [this](const QString &path, quint64, PhotoRotation::SaveResult::Status status) {
                if (status == PhotoRotation::SaveResult::Status::Changed)
                    showToast(notUndoneText(), QString(), {});
                else
                    showTurnsKeptOnScreen(path);
            });

    // The info panel on the right, over everything else there (spec §6.3). While it shows, the
    // photo keeps clear of it, and the bar centres in what is left.
    infoPanel = new BomInfoPanel(graphicsView);
    connect(infoPanel, &BomInfoPanel::shownChanged, this, [this](bool shown) {
        // Leaving with the keyboard focus on one of its buttons: the keys go back to the photo
        if (!shown && infoPanel->isAncestorOf(QApplication::focusWidget()))
            graphicsView->setFocus(Qt::OtherFocusReason);
        graphicsView->setContentInsets(shown ? QMargins(0, 0, BomInfoPanel::Width, 0) : QMargins());
        layoutOverlays();
    });
    connect(infoPanel, &BomInfoPanel::closeRequested, this, [this]() { setInfoPanelOpen(false); });
    // Its buttons act on the photo it shows, not on whatever is on the canvas
    connect(infoPanel, &BomInfoPanel::showInFolderRequested, this, &MainWindow::showInFolder);
    connect(infoPanel, &BomInfoPanel::shareRequested, this,
            [this](const QString &path, QWidget *anchor) { shareFile(path, anchor); });
    connect(infoPanel, &BomInfoPanel::showInMapsRequested, this,
            [](const QUrl &url) { QDesktopServices::openUrl(url); });

    connect(graphicsView, &QVGraphicsView::contentRectChanged, this, &MainWindow::layoutOverlays);
    // A load starting or the file navigation moving on: the guide and the bar follow at once
    connect(graphicsView, &QVGraphicsView::navigationTargetChanged, this, [this]() {
        updateEmptyView();
        updateBarPosition();
        // Turns of a photo left behind are written now, without their pause
        rotationSaver->flushOthers(graphicsView->getNavigationTargetPath());
    });

    // Timer for slideshow
    slideshowTimer = new QTimer(this);
    connect(slideshowTimer, &QTimer::timeout, this, &MainWindow::slideshowAction);

    // The right-click menus (spec §6.12): what a person does with the photo showing, or, on the
    // empty window, opening one. Opening, the View, Tools and Help menus are in the menu bar only.
    auto &actionManager = qvApp->getActionManager();

    contextMenu = new QMenu(this);
    contextMenu->setObjectName("contextMenu");

    actionManager.addCloneOfAction(contextMenu, "share");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "rotateleft");
    actionManager.addCloneOfAction(contextMenu, "rotateright");
    // Resize…, after the rotations (spec §6.15)
    actionManager.addCloneOfAction(contextMenu, "resize");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "rename");
    actionManager.addCloneOfAction(contextMenu, "copy");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "opencontainingfolder");
    contextMenu->addMenu(actionManager.buildOpenWithMenu(contextMenu));
    actionManager.addCloneOfAction(contextMenu, "showfileinfo");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "delete");
    // Below, for an animated image only (disableActions shows them)
    animationContextActions << contextMenu->addSeparator()
                            << actionManager.addCloneOfAction(contextMenu, "pause")
                            << actionManager.addCloneOfAction(contextMenu, "nextframe");

    connect(contextMenu, &QMenu::triggered, this, [this](QAction *triggeredAction) {
        // Share from here points at where the menu opened, once the menu has gone
        if (ActionManager::actionKey(triggeredAction) == QLatin1String("share")) {
            QMetaObject::invokeMethod(
                    this, [this]() { sharePhoto(this, QRect(contextMenuPoint, QSize(1, 1))); },
                    Qt::QueuedConnection);
            return;
        }
        ActionManager::actionTriggered(triggeredAction, this);
    });
    // Its SF Symbols on macOS, also in its submenus as they open; they go on as it pops up
    ActionManager::keepMenuSymbols(contextMenu, false);

    // Resize… (spec §6.15): its originals go to the Trash as deleting sends them
    resizer = new BomResizer(this);
    resizer->setTrash(&moveFileToTrashForResize);
    connect(resizer, &BomResizer::finished, this, &MainWindow::resizeFinished);
    connect(resizer, &BomResizer::undone, this, &MainWindow::resizeUndone);

    emptyContextMenu = new QMenu(this);
    emptyContextMenu->setObjectName("emptyContextMenu");
    // Open, in the words of the empty window's button
    if (QAction *openAction = actionManager.addCloneOfAction(emptyContextMenu, "open"))
        openAction->setText(tr("Open &Photo..."));
    emptyContextMenu->addMenu(actionManager.buildRecentsMenu(true, emptyContextMenu));
    connect(emptyContextMenu, &QMenu::triggered, this, [this](QAction *triggeredAction) {
        ActionManager::actionTriggered(triggeredAction, this);
    });
    ActionManager::keepMenuSymbols(emptyContextMenu, false);

    // Initialize menubar
    setMenuBar(actionManager.buildMenuBar(this));
    // Stop actions conflicting with the window's actions
    const auto menubarActions = ActionManager::getAllNestedActions(menuBar()->actions());
    for (auto action : menubarActions) {
        action->setShortcutContext(Qt::WidgetShortcut);
    }
    connect(menuBar(), &QMenuBar::triggered, this, [this](QAction *triggeredAction) {
        ActionManager::actionTriggered(triggeredAction, this);
    });

    // Add all actions to this window so keyboard shortcuts are always triggered
    // using virtual menu to hold them so i can connect to the triggered signal
    virtualMenu = new QMenu(this);
    const auto &actionKeys = actionManager.getActionLibrary().keys();
    for (const QString &key : actionKeys) {
        actionManager.addCloneOfAction(virtualMenu, key);
    }
    addActions(virtualMenu->actions());
    connect(virtualMenu, &QMenu::triggered, this, [this](QAction *triggeredAction) {
        ActionManager::actionTriggered(triggeredAction, this);
    });

    // Enable actions related to having a window
    disableActions();

    // Connect functions to application components
    connect(&qvApp->getShortcutManager(), &ShortcutManager::shortcutsUpdated, this,
            &MainWindow::shortcutsUpdated);
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &MainWindow::settingsUpdated);
    // Repaint the canvas in the other palette. The titlebar follows the app's appearance by itself.
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
            QOverload<>::of(&MainWindow::update));
    settingsUpdated();
    shortcutsUpdated();

    // Timer for delayed-load Open With menu
    populateOpenWithTimer = new QTimer(this);
    populateOpenWithTimer->setSingleShot(true);
    populateOpenWithTimer->setInterval(250);
    connect(populateOpenWithTimer, &QTimer::timeout, this,
            &MainWindow::requestPopulateOpenWithMenu);

    // Connection for open with menu population futurewatcher
    connect(&openWithFutureWatcher, &QFutureWatcher<QList<OpenWith::OpenWithItem>>::finished, this,
            [this]() {
                openWithLookupRunning = false;
                populateOpenWithMenu(openWithFutureWatcher.result());
            });

    // Load window geometry
    QSettings settings;
    restoreGeometry(settings.value("geometry").toByteArray());

    layoutOverlays();

#ifdef QV_TEST_IDENTITY
    // Posed for screenshots (see testPose), once the first photo shows
    if (testPose().isSet()) {
        const auto posed = std::make_shared<bool>(false);
        connect(graphicsView, &QVGraphicsView::fileChanged, this, [this, posed]() {
            if (*posed || !getCurrentFileDetails().isPixmapLoaded)
                return;
            *posed = true;
            QTimer::singleShot(300, this, [this]() {
                const TestPose &pose = testPose();
                if (pose.pinned || pose.hover >= 0) {
                    const int never = std::numeric_limits<int>::max();
                    controlBar->setTimings(never, never, BomControlBar::FadeMsec);
                    controlBar->reveal();
                }
                if (!pose.toastText.isEmpty())
                    showToast(pose.toastText, pose.toastAction, []() {}, 0);
                if (pose.rotateNote == QLatin1String("saved"))
                    showToast(rotatedText(), undoText(), []() {}, 0);
                else if (pose.rotateNote == QLatin1String("unsaved"))
                    showToast(notSavedRotatedText(), QString(), {}, 0);
                if (pose.loading) {
                    if (auto *indicator = graphicsView->findChild<QVLoadingIndicator *>())
                        indicator->setLoading(true);
                }
                if (pose.panelOpen)
                    setInfoPanelOpen(true);
                if (pose.hover >= 0) {
                    const auto button = static_cast<BomControlBar::Button>(pose.hover);
                    controlBar->setButtonHovered(button, true);
                    QAbstractButton *widget = controlBar->button(button);
                    // Below the button once the bar has faded in, for ten minutes
                    QTimer::singleShot(BomControlBar::FadeMsec + 100, widget, [widget]() {
                        QToolTip::showText(
                                widget->mapToGlobal(QPoint(widget->width() / 2, widget->height())),
                                widget->toolTip(), widget, QRect(), 10 * 60 * 1000);
                    });
                }
            });
        });
    }

    // The right-click menu at the window's centre, as a right click there opens it (see testPose),
    // in the first window
    static bool contextMenuPosed = false;
    const QString contextMenuPose = testPose().contextMenu;
    if (!contextMenuPosed
        && (contextMenuPose == QLatin1String("photo")
            || contextMenuPose == QLatin1String("empty"))) {
        contextMenuPosed = true;
        const auto popUp = [this]() {
            const QPoint centre = rect().center();
            QContextMenuEvent event(QContextMenuEvent::Mouse, centre, mapToGlobal(centre));
            contextMenuEvent(&event);
        };
        if (contextMenuPose == QLatin1String("photo")) {
            const auto popped = std::make_shared<bool>(false);
            connect(graphicsView, &QVGraphicsView::fileChanged, this, [this, popped, popUp]() {
                if (*popped || !getCurrentFileDetails().isPixmapLoaded)
                    return;
                *popped = true;
                QTimer::singleShot(500, this, popUp);
            });
        } else {
            QTimer::singleShot(1000, this, [this, popUp]() {
                if (isVisible() && !emptyView->isHidden())
                    popUp();
            });
        }
    }

    // Rename… on the photo the app opened with (see testPose), in the first window
    static bool renamePosed = false;
    if (!renamePosed && testPose().rename) {
        renamePosed = true;
        const auto opened = std::make_shared<bool>(false);
        connect(graphicsView, &QVGraphicsView::fileChanged, this, [this, opened]() {
            if (*opened || !getCurrentFileDetails().isPixmapLoaded)
                return;
            *opened = true;
            QTimer::singleShot(500, this, [this]() { poseRename(); });
        });
    }

    // Resize… (see testPose), in the first window, half a second after its first photo shows: the
    // sheet as chosen, or instead what an Undo that couldn't put everything back shows
    static bool resizePosed = false;
    if (!resizePosed && (testPose().openResize || testPose().resizeRecovery)) {
        resizePosed = true;
        const auto shown = std::make_shared<bool>(false);
        connect(graphicsView, &QVGraphicsView::fileChanged, this, [this, shown]() {
            if (*shown || !getCurrentFileDetails().isPixmapLoaded)
                return;
            *shown = true;
            QTimer::singleShot(500, this, [this]() {
                const TestPose &pose = testPose();
                if (pose.resizeRecovery) {
                    // As a real run answers: no file is read or moved
                    const QVImageCore::FileDetails &details = getCurrentFileDetails();
                    QStringList folder;
                    for (const auto &file : details.folderFileInfoList)
                        folder << file.absoluteFilePath;
                    resizeUndone(
                            BomResizer::posedUndoLeft(details.fileInfo.absoluteFilePath(), folder));
                    return;
                }
                openResizeWindow();
                auto *sheet = findChild<BomResizeWindow *>(QString(), Qt::FindDirectChildrenOnly);
                if (!sheet)
                    return;
                if (pose.resizeFolder)
                    sheet->setFolderMode(true);
                if (pose.resizeReplace)
                    sheet->setReplaceOriginal(true);
                if (pose.resizeAccept) {
                    // A second and a half on, as soon as it has read its photos
                    auto *press = new QTimer(sheet);
                    press->setInterval(200);
                    connect(press, &QTimer::timeout, sheet, [sheet, press]() {
                        if (!sheet->isReady() || !sheet->mainButton()->isEnabled())
                            return;
                        press->stop();
                        sheet->mainButton()->click();
                    });
                    QTimer::singleShot(1500, press, [press]() { press->start(); });
                }
            });
        });
    }
#endif
}

#ifdef QV_TEST_IDENTITY
void MainWindow::poseRename()
{
    const TestPose &pose = testPose();
    rename();
    QPointer<BomRenameWindow> window = findChild<BomRenameWindow *>();
    if (!window)
        return;
    if (pose.renameFolder)
        window->setFolderScope(true);
    if (pose.renameRule >= 0)
        window->choosePreset(static_cast<BomRename::Preset>(pose.renameRule));
    if (!pose.renameText.isEmpty() && window->rule().usesWords()) {
        if (auto *field = window->findChild<BomEdit::TextField *>(QStringLiteral("words")))
            field->edit()->setText(pose.renameText);
    }
    if (!pose.renameAccept && !pose.renameRecovery)
        return;
    // Once the window has read its photos (their dates, which file each is)
    auto *waiting = new QTimer(window);
    waiting->setInterval(100);
    connect(waiting, &QTimer::timeout, window, [this, window, waiting]() {
        if (!window || window->isReading() || window->preview().pending)
            return;
        waiting->stop();
        waiting->deleteLater();
        if (testPose().renameRecovery) {
            window->showFailureForTests(posedRecovery());
            return;
        }
        QTimer::singleShot(1500, window, [window]() {
            if (auto *button = window->findChild<QPushButton *>(QStringLiteral("renameButton")))
                button->click();
        });
    });
    waiting->start();
}

BomRename::Result MainWindow::posedRecovery() const
{
    // A rename that failed and couldn't put twelve photos back (more than the list shows at
    // once): the folder's other photos, as the photos they'd be, each left where a real failure
    // can leave one — under its new name, "name 2", a hidden temporary name, or nowhere that can
    // be told. Made-up names fill in where the folder has fewer.
    const QString shown = getCurrentFileDetails().fileInfo.absoluteFilePath();
    const QDir folder = getCurrentFileDetails().fileInfo.absoluteDir();
    QStringList originals;
    const auto &files = getCurrentFileDetails().folderFileInfoList;
    for (const auto &file : files) {
        if (originals.size() < 12 && !QVImageCore::isSameFilePath(file.absoluteFilePath, shown))
            originals << file.absoluteFilePath;
    }
    for (int i = int(originals.size()); i < 12; ++i)
        originals << folder.filePath(QStringLiteral("IMG_%1.jpg").arg(4301 + i));
    BomRename::Result result;
    result.incomplete = true;
    result.path = originals.first();
    result.error = qt_error_string(EIO);
    for (int i = 0; i < int(originals.size()); ++i) {
        const QFileInfo original(originals.at(i));
        const QString suffix =
                original.suffix().isEmpty() ? QString() : QLatin1Char('.') + original.suffix();
        BomRename::Result::Left left;
        left.original = original.absoluteFilePath();
        switch (i % 4) {
        case 0:
            left.now = folder.filePath(
                    QStringLiteral("2026-11-28_%1").arg(i + 1, 3, 10, QLatin1Char('0')) + suffix);
            left.error = qt_error_string(EIO);
            break;
        case 1:
            left.now = folder.filePath(original.completeBaseName() + QStringLiteral(" 2") + suffix);
            left.error = qt_error_string(EEXIST);
            break;
        case 2:
            left.now = folder.filePath(QStringLiteral(".bom-rename-3f9a12c4-%1").arg(i) + suffix);
            left.error = qt_error_string(EPERM);
            break;
        default:
            // Once: where it is can't be told
            if (i == 3)
                left.error = BomRename::changedWhileRenamingText();
            else {
                left.now = folder.filePath(original.completeBaseName() + QStringLiteral(" 3")
                                           + suffix);
                left.error = qt_error_string(EEXIST);
            }
            break;
        }
        result.left << left;
    }
    return result;
}
#endif

MainWindow::~MainWindow()
{
    delete ui;
}

bool MainWindow::event(QEvent *event)
{
    if (event->type() == QEvent::WindowActivate) {
        qvApp->addToLastActiveWindows(this);
        // Back from somewhere the file may have been mended, moved or deleted: say so
        if (cantOpenView && cantOpenView->isVisible())
            updateCantOpenView();
    }
    return QMainWindow::event(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    // A photo dropped on the canvas starts loading during the drop; look again once it has
    if (event->type() == QEvent::Drop && watched == graphicsView->viewport())
        QTimer::singleShot(0, this, &MainWindow::updateEmptyView);
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::contextMenuEvent(QContextMenuEvent *event)
{
    QMainWindow::contextMenuEvent(event);

    // The empty window's menu while its guide shows, else the photo's (also while one loads or
    // when it couldn't be opened)
    QMenu *menu = emptyView->isHidden() ? contextMenu : emptyContextMenu;
    contextMenuPoint = event->pos();
    // Pause or Resume, as the animation is now
    updatePauseActions();

    // Show native menu on macOS with cocoa framework loaded
#ifdef COCOA_LOADED
    // On regular context menu, recents submenu updates right before it is shown.
    // The native cocoa menu does not update elements until the entire menu is reopened, so we
    // update first
    if (menu == emptyContextMenu)
        qvApp->getActionManager().loadRecentsList();
    QVCocoaFunctions::showMenu(menu, event->pos(), windowHandle());
#else
    menu->popup(event->globalPos());
#endif
}

void MainWindow::showEvent(QShowEvent *event)
{
#ifdef COCOA_LOADED
    // Enable full size content view. With some Qt versions, this can break its restoreGeometry
    // functionality even if we enable this after. Presumably restoreGeometry saves data for
    // further processing after the window is shown, hence the timer here to queue this on the
    // event loop and run after that processing happens.
    QTimer::singleShot(0, this, [this]() {
        QVCocoaFunctions::setFullSizeContentView(windowHandle(), true);
        // The constructor may have run before the native window existed, so apply this again
        QVCocoaFunctions::setTitlebarHidden(
                qvApp->getSettingsManager().getBool(SettingsManager::Setting::HideTitlebar),
                windowHandle());
        // The titlebar now lies over the top of the content
        updateEmptyView();
    });
#endif

#ifdef COCOA_LOADED
    // Convert the image again when the window moves to a display with another color profile
    if (QWindow *window = windowHandle()) {
        connect(window, &QWindow::screenChanged, graphicsView, &QVGraphicsView::handleDisplayChange,
                Qt::UniqueConnection);
        if (!isObservingColorProfile) {
            QPointer<QVGraphicsView> view = graphicsView;
            QVCocoaFunctions::observeColorProfileChanges(window, [view]() {
                if (view)
                    view->handleDisplayChange();
            });
            isObservingColorProfile = true;
        }
    }
    // The window can show up on another display than the one the image was converted for
    graphicsView->handleDisplayChange();
#endif

    if (!menuBar()->sizeHint().isEmpty()) {
        ui->fullscreenLabel->setMargin(0);
        ui->fullscreenLabel->setMinimumHeight(menuBar()->sizeHint().height());
    }

    QMainWindow::showEvent(event);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
#ifdef COCOA_LOADED
    // Full size content view can confuse saveGeometry, making it think the window is taller than
    // it really is, so the restored window ends up taller. Turn it off before saving geometry.
    QVCocoaFunctions::setFullSizeContentView(windowHandle(), false);
#endif

    QSettings settings;
    settings.setValue("geometry", saveGeometry());

    // Turns still waiting go into their files before the window goes
    rotationSaver->settleAll();

    qvApp->deleteFromLastActiveWindows(this);
    qvApp->getActionManager().untrackClonedActions(contextMenu);
    qvApp->getActionManager().untrackClonedActions(emptyContextMenu);
    qvApp->getActionManager().untrackClonedActions(menuBar());
    qvApp->getActionManager().untrackClonedActions(virtualMenu);

    QMainWindow::closeEvent(event);
}

void MainWindow::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::WindowStateChange) {
        const auto *changeEvent = static_cast<QWindowStateChangeEvent *>(event);
        if (windowState().testFlag(Qt::WindowFullScreen)
            != changeEvent->oldState().testFlag(Qt::WindowFullScreen))
            fullscreenChanged();
    }

    QMainWindow::changeEvent(event);
}

void MainWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MouseButton::BackButton)
        previousFile();
    else if (event->button() == Qt::MouseButton::ForwardButton)
        nextFile();
    else if (event->button() == Qt::MouseButton::MiddleButton)
        resetZoom();

    QMainWindow::mousePressEvent(event);
}

void MainWindow::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MouseButton::LeftButton)
        toggleFullScreen();
    QMainWindow::mouseDoubleClickEvent(event);
}

void MainWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    QPainter painter(this);

    const QColor backgroundColor = getBackgroundColor();

    // Find the top of the viewport to account for the menu bar if it's inside the window
    // and/or the label that displays titlebar text in full screen mode.
    const int viewportY = graphicsView->mapTo(this, QPoint()).y();

    // Erase the area above the viewport, i.e. fill it with the painter's default color.
    const QRect headerRect = QRect(0, 0, width(), viewportY);
    if (headerRect.isValid()) {
        painter.eraseRect(headerRect);
    }

    // Fill the viewport with the background color.
    const QRect viewportRect = rect().adjusted(0, viewportY, 0, 0);
    if (viewportRect.isValid()) {
        painter.fillRect(viewportRect, backgroundColor);
    }

    // A file that can't be opened says so in cantOpenView, over this
    QMainWindow::paintEvent(event);
}

void MainWindow::fullscreenChanged()
{
    const bool isFullscreen = windowState().testFlag(Qt::WindowFullScreen);
    const auto fullscreenActions =
            qvApp->getActionManager().getAllClonesOfAction("fullscreen", this);
    for (const auto &fullscreenAction : fullscreenActions) {
        fullscreenAction->setText(isFullscreen ? tr("Exit F&ull Screen")
                                               : tr("Enter F&ull Screen"));
        fullscreenAction->setIcon(isFullscreen ? QIcon::fromTheme("view-restore")
                                               : QIcon::fromTheme("view-fullscreen"));
    }
    ui->fullscreenLabel->setVisible(
            isFullscreen
            && qvApp->getSettingsManager().getBool(SettingsManager::Setting::FullScreenDetails));
    updateEmptyView();
}

void MainWindow::openFile(const QString &fileName)
{
    graphicsView->loadFile(fileName);
    cancelSlideshow();
    updateEmptyView();
}

void MainWindow::settingsUpdated()
{
    auto &settingsManager = qvApp->getSettingsManager();

    updateWindowTitle();

    // Cache custom background color since we read it in paintEvent. The old default #212121
    // counts as no choice, so those users get the theme's canvas; a colour the user picked stays.
    const QColor bgColor(settingsManager.getString(SettingsManager::Setting::BgColor));
    const QColor defaultBgColor(settingsManager.getString(SettingsManager::Setting::BgColor, true));
    customBackgroundColor = settingsManager.getBool(SettingsManager::Setting::BgColorEnabled)
                    && bgColor.isValid() && bgColor != defaultBgColor
            ? bgColor
            : QColor();
    // The empty window's words take the palette that reads on the user's colour, and so do the
    // words of a file that can't be opened
    emptyView->setBackgroundColor(customBackgroundColor);
    cantOpenView->setBackgroundColor(customBackgroundColor);

    // menubarenabled
    bool menuBarEnabled = settingsManager.getBool(SettingsManager::Setting::MenuBarEnabled);
#ifdef Q_OS_MACOS
    // Menu bar is effectively always enabled on macOS
    menuBarEnabled = true;
#endif
    menuBar()->setVisible(menuBarEnabled);

#ifdef COCOA_LOADED
    // hidetitlebar (the app's light or dark appearance is set in QVApplication)
    QVCocoaFunctions::setTitlebarHidden(
            settingsManager.getBool(SettingsManager::Setting::HideTitlebar), windowHandle());
    // quitonlastwindow
    qvApp->setQuitOnLastWindowClosed(
            settingsManager.getBool(SettingsManager::Setting::QuitOnLastWindow));
#endif

    // slideshow timer
    slideshowTimer->setInterval(static_cast<int>(
            settingsManager.getDouble(SettingsManager::Setting::SlideshowTimer) * 1000));

    ui->fullscreenLabel->setVisible(
            settingsManager.getBool(SettingsManager::Setting::FullScreenDetails)
            && windowState().testFlag(Qt::WindowFullScreen));

    setWindowSize();

    // hidetitlebar changes how much of the content the titlebar covers
    updateEmptyView();

    // repaint in case background color changed
    update();
}

void MainWindow::shortcutsUpdated()
{
    // If esc is not used in a shortcut, let it exit fullscreen
    escShortcut->setKey(Qt::Key_Escape);

    const auto &actionLibrary = qvApp->getActionManager().getActionLibrary();
    for (const auto &action : actionLibrary) {
        if (action->shortcuts().contains(QKeySequence(Qt::Key_Escape))) {
            escShortcut->setKey({});
            break;
        }
    }

    if (const QAction *openAction = qvApp->getActionManager().getAction("open"))
        emptyView->setOpenShortcut(openAction->shortcut());

    // The bar's tooltips name the shortcuts of the actions its buttons stand for
    const struct
    {
        BomControlBar::Button button;
        const char *action;
    } barActions[] = { { BomControlBar::Button::Previous, "previousfile" },
                       { BomControlBar::Button::Next, "nextfile" },
                       { BomControlBar::Button::Rotate, "rotateright" },
                       { BomControlBar::Button::Share, "share" },
                       { BomControlBar::Button::Delete, "delete" },
                       { BomControlBar::Button::Info, "showfileinfo" } };
    for (const auto &barAction : barActions) {
        if (const QAction *action = qvApp->getActionManager().getAction(barAction.action))
            controlBar->setShortcut(barAction.button, action->shortcut());
    }
    // The same shortcut closes the info panel
    if (const QAction *infoAction = qvApp->getActionManager().getAction("showfileinfo"))
        infoPanel->setCloseShortcut(infoAction->shortcut());
}

void MainWindow::openRecent(int i)
{
    auto recentsList = qvApp->getActionManager().getRecentsList();
    graphicsView->loadFile(recentsList.value(i).filePath);
    cancelSlideshow();
    updateEmptyView();
}

void MainWindow::fileChanged()
{
    populateOpenWithTimer->start();
    disableActions();

    // Turns of the photo that showed before are written now, without their pause; and turned
    // copies this run couldn't remove when their save failed get another try (nothing else of a
    // folder is ever removed)
    rotationSaver->flushOthers(getCurrentFileDetails().fileInfo.absoluteFilePath());
    rotationSaver->retryCopyRemovals();

    updateInfoPanel();
    // The share menu was for the photo that was showing
    if (shareMenu)
        shareMenu->close();
    updateWindowTitle();
    updateWindowFilePath();
    updateEmptyView();
    updateBarPosition();

    // repaint to handle error message
    update();
}

void MainWindow::updateEmptyView()
{
    // Nothing shown and nothing on the way: not while a file loads, nor when it couldn't be opened
    const auto &fileDetails = getCurrentFileDetails();
    const bool isEmpty = !fileDetails.isLoadRequested && !fileDetails.isPixmapLoaded
            && !fileDetails.errorData.hasError;

    // On macOS the titlebar can lie over the top of the graphics view. Only ask a window that has
    // its native window: asking a closing one would create it again.
    const QWindow *window = windowHandle();
    const int titlebarOverlap = window && window->handle() ? getTitlebarOverlap() : 0;
    const int topInset = qMax(0, titlebarOverlap - graphicsView->mapTo(this, QPoint()).y());
    emptyView->setTopInset(topInset);
    emptyView->setVisible(isEmpty);
    infoPanel->setTopInset(topInset);
    // Nothing to tell about in an empty window
    updateInfoPanel();

    // The bar is for a photo, one on its way or one that couldn't be opened
    controlBar->setAvailable(!isEmpty);

    updateCantOpenView();
}

void MainWindow::updateCantOpenView()
{
    // The file the window has couldn't be opened, and the window isn't on its way to another: a
    // file still loading (a cloud file still downloading, say) shows the "Loading…" pill instead
    const auto &fileDetails = getCurrentFileDetails();
    const bool cantOpen = fileDetails.errorData.hasError && !graphicsView->isLoading();
    if (cantOpen) {
        // Why: what the read found, unless the file it tried is gone or another one now
        const QString filePath = getActionFilePath();
        cantOpenView->setReason(BomCantOpenView::reasonFor(fileDetails.errorData,
                                                           QVImageCore::isFileGone(filePath),
                                                           QVImageCore::getFileVersion(filePath)));
        // Show in Finder and Reload File in the platform's words, as the File menu has them
        auto &actionManager = qvApp->getActionManager();
        if (const QAction *reveal = actionManager.getAction("opencontainingfolder"))
            cantOpenView->setRevealText(MenuSymbols::nativeTitle(reveal->text()));
        if (const QAction *reload = actionManager.getAction("reloadfile"))
            cantOpenView->setReloadText(MenuSymbols::nativeTitle(reload->text()));
    }
    cantOpenView->setVisible(cantOpen);
    placeCantOpenView();
}

void MainWindow::placeCantOpenView()
{
    // The photo area the bar centres in (narrowed by the info panel), less what the titlebar
    // covers at its top, and above the bar wherever the bar can show
    QRect area = graphicsView->contentRect();
    const QWindow *window = windowHandle();
    const int titlebarOverlap = window && window->handle() ? getTitlebarOverlap() : 0;
    const int covered = qMax(0, titlebarOverlap - graphicsView->mapTo(this, QPoint()).y());
    area.setTop(qMin(qMax(area.top(), covered), area.top() + area.height()));
    const int clearAbove = controlBar->layoutMode() == BomControlBar::Layout::Hidden
            ? area.top() + area.height()
            : controlBar->barRect().top();
    cantOpenView->setPlacement(area, clearAbove);
}

void MainWindow::layoutOverlays()
{
    // Placing one thing can move another (the bar and the note say when they change), so one pass
    // at a time
    if (layingOutOverlays)
        return;

    // The info panel down the right of the view, as tall as it (spec §6.3), where the view has
    // room for it beside a photo area that still holds the bar, and for its title and close button
    // below the titlebar. Without room it leaves the screen (open or not) and the bar's Info shows
    // off; it comes back when there is room again. Before the pass below: the photo's insets
    // follow it, and lay everything out again.
    const QRect viewport = graphicsView->viewport()->geometry();
    const int panelWidth = qMin<int>(BomInfoPanel::Width, viewport.width());
    infoPanel->setGeometry(viewport.left() + viewport.width() - panelWidth, viewport.top(),
                           panelWidth, viewport.height());
    const bool panelRoom = viewport.width() >= BomInfoPanel::MinimumViewWidth
            && viewport.height() >= infoPanel->topInset() + BomInfoPanel::MinimumHeight;
    if (panelRoom != infoPanel->hasRoom()) {
        infoPanel->setHasRoom(panelRoom);
        updateInfoButton();
    }

    layingOutOverlays = true;

    // The bar centred in the photo area, 20 above its bottom (spec §6.2), and 10 apart above it
    // the note, then the "Loading..." pill. Nothing covers another, or the bar at any point of its
    // fade: while the bar shows at all they stack above it; once it is hidden the note takes its
    // place and the pill goes above the note, or without one where #20 put it, 24 above the
    // bottom. Everything keeps 8 from the area's top. In a photo area too short for all of it,
    // things wait out of sight rather than overlap, in this order: the pill (which goes round, with
    // the spinner alone, where its words are too wide, and out of sight where even that is), then
    // the note while the bar shows (it takes the bar's place once the bar hides; where even that
    // doesn't fit, it waits until it does or its time is up). Each comes back when there is room.
    const int stackGap = 10;
    const QRect area = graphicsView->contentRect();
    controlBar->setArea(area);
    const QRect bar = controlBar->barRect();
    const int highest = area.top() + BomControlBar::TopMargin;
    const int lowest = area.top() + area.height();
    const bool barShows = !controlBar->isHidden();
    // Where the next thing up has its bottom edge, while something is below it
    bool stacking = barShows;
    int stackBottom = bar.top() - stackGap;

    toast->setMaximumNoteWidth(area.width() - 2 * BomControlBar::SideMargin);
    if (toast->isPresent()) {
        const int height = toast->height();
        const int bottom =
                barShows ? stackBottom : bar.top() + (BomControlBar::Height + height) / 2;
        const bool fits = toast->fitsWidth() && bottom - height >= highest && bottom <= lowest;
        toast->setHeldBack(!fits);
        if (fits) {
            toast->move(area.left() + (area.width() - toast->width()) / 2, bottom - height);
            stacking = true;
            stackBottom = bottom - height - stackGap;
        }
    }

    const int loadingBottom = stacking ? stackBottom : lowest - QVLoadingIndicator::BOTTOM_MARGIN;
    graphicsView->setLoadingIndicatorPlacement(
            loadingBottom, loadingBottom - QVLoadingIndicator::PILL_HEIGHT < highest);

    // Why the file couldn't be opened, in the same area, above where the bar shows
    placeCantOpenView();

    layingOutOverlays = false;
}

void MainWindow::updateBarPosition()
{
    // The photo on the screen, which the bar's buttons act on. While the next one loads it keeps
    // this one's place, and moves when the new photo shows (Previous and Next count from the file
    // on its way all the same).
    const auto &fileDetails = getCurrentFileDetails();
    const int index =
            fileDetails.fileInfo.filePath().isEmpty() ? -1 : fileDetails.loadedIndexInFolder;
    controlBar->setPosition(index, static_cast<int>(fileDetails.folderFileInfoList.size()));
}

void MainWindow::disableActions()
{
    const auto &actionLibrary = qvApp->getActionManager().getActionLibrary();
    for (const auto &action : actionLibrary) {
        const auto &data = action->data().toStringList();
        const auto &clonesOfAction =
                qvApp->getActionManager().getAllClonesOfAction(data.first(), this);

        // Enable this window's actions when a file is loaded
        if (data.last().contains("disable")) {
            for (const auto &clone : clonesOfAction) {
                const auto &cloneData = clone->data().toStringList();
                if (cloneData.last() == "disable") {
                    clone->setEnabled(getCurrentFileDetails().isPixmapLoaded);
                } else if (cloneData.last() == "gifdisable") {
                    clone->setEnabled(getCurrentFileDetails().isMovieLoaded);
                } else if (cloneData.last() == "undodisable") {
                    clone->setEnabled(!lastDeletedFiles.isEmpty()
                                      && !lastDeletedFiles.top().pathInTrash.isEmpty());
                } else if (cloneData.last() == "folderdisable") {
                    clone->setEnabled(!getCurrentFileDetails().folderFileInfoList.isEmpty());
                } else if (cloneData.last() == "windowdisable") {
                    clone->setEnabled(true);
                }
            }
        }
    }

    // A file that couldn't be opened can still be read again (it may have been mended since) and
    // shown in its folder (the folder, if the file is gone), and opened in another app while it
    // is there, as its view's pills do
    const auto &fileDetails = getCurrentFileDetails();
    const bool hasFailedFile =
            fileDetails.errorData.hasError && !fileDetails.fileInfo.filePath().isEmpty();
    if (hasFailedFile) {
        for (const char *key : { "opencontainingfolder", "reloadfile" }) {
            const auto clones = qvApp->getActionManager().getAllClonesOfAction(key, this);
            for (const auto &action : clones)
                action->setEnabled(true);
        }
        // and deleted while it is there, to the Trash with Undo like a photo
        if (!QVImageCore::isFileGone(getActionFilePath())) {
            for (const char *key : { "delete", "deletepermanent" }) {
                const auto clones = qvApp->getActionManager().getAllClonesOfAction(key, this);
                for (const auto &action : clones)
                    action->setEnabled(true);
            }
        }
    }
    const bool canOpenWith = fileDetails.isPixmapLoaded
            || (hasFailedFile && !QVImageCore::isFileGone(getActionFilePath()));

    // While Resize… or Rename… is open, or Resize…'s Undo runs, nothing else changes the photos
    // and no second sheet opens; showing them, copying and sharing go on as before
    if (isEditBusy()) {
        for (const char *key : { "rotateright", "rotateleft", "delete", "deletepermanent", "undo",
                                 "rename", "resize" }) {
            const auto clones = qvApp->getActionManager().getAllClonesOfAction(key, this);
            for (const auto &action : clones)
                action->setEnabled(false);
        }
    }

    // Previous and Next have nowhere to go only from a file outside the folder's list (one that
    // is gone, say) with nothing before or after where it would be
    using Move = QPair<QString, QVGraphicsView::GoToFileMode>;
    const Move moves[] = { Move(QStringLiteral("previousfile"),
                                QVGraphicsView::GoToFileMode::previous),
                           Move(QStringLiteral("nextfile"), QVGraphicsView::GoToFileMode::next) };
    for (const Move &move : moves) {
        if (graphicsView->canGoToFile(move.second))
            continue;
        const auto clones = qvApp->getActionManager().getAllClonesOfAction(move.first, this);
        for (const auto &action : clones)
            action->setEnabled(false);
    }

    const auto &openWithMenus = qvApp->getActionManager().getAllClonesOfMenu("openwith", this);
    for (const auto &menu : openWithMenus) {
        menu->setEnabled(canOpenWith);
    }

    // The right-click menu's Pause and Next Frame only for an animated image, and Pause in the
    // words for the one showing now (a new one plays)
    const QList<QAction *> &animationActions = animationContextActions;
    for (QAction *action : animationActions)
        action->setVisible(getCurrentFileDetails().isMovieLoaded);
    updatePauseActions();

    // The bar's buttons follow the actions they stand for; Share, the Open With menu
    const auto isActionEnabled = [this](const QString &key) {
        const auto clones = qvApp->getActionManager().getAllClonesOfAction(key, this);
        return !clones.isEmpty() && clones.first()->isEnabled();
    };
    controlBar->button(BomControlBar::Button::Previous)
            ->setEnabled(isActionEnabled("previousfile"));
    controlBar->button(BomControlBar::Button::Next)->setEnabled(isActionEnabled("nextfile"));
    controlBar->button(BomControlBar::Button::Rotate)->setEnabled(isActionEnabled("rotateright"));
    controlBar->button(BomControlBar::Button::Share)
            ->setEnabled(getCurrentFileDetails().isPixmapLoaded);
    controlBar->button(BomControlBar::Button::Delete)->setEnabled(isActionEnabled("delete"));
    updateInfoButton();
}

void MainWindow::updateInfoButton()
{
    // The bar's Info, the File menu's item and its shortcut alike: "on" while the panel is open and
    // has room to show; usable where it has room, for a photo, and also to close the panel left
    // open over a file that couldn't be opened. Without room none of them changes whether it is
    // open, so it comes back as it was when the window widens.
    const bool room = infoPanel->hasRoom();
    const bool usable = room && (getCurrentFileDetails().isPixmapLoaded || infoPanel->isOpen());
    controlBar->setInfoOpen(infoPanel->isOpen() && room);
    controlBar->button(BomControlBar::Button::Info)->setEnabled(usable);
    const auto clones = qvApp->getActionManager().getAllClonesOfAction("showfileinfo", this);
    for (QAction *clone : clones)
        clone->setEnabled(usable);
}

void MainWindow::requestPopulateOpenWithMenu()
{
    const QString curFilePath = getActionFilePath();
    requestedOpenWithPath = curFilePath;
    openWithLookupRunning = true;
    openWithFutureWatcher.setFuture(
            QtConcurrent::run([curFilePath] { return OpenWith::getOpenWithItems(curFilePath); }));
}

void MainWindow::populateOpenWithMenu(const QList<OpenWith::OpenWithItem> openWithItems)
{
    // Kept with the file they are for, for the share menu (which fills in now if it is open for
    // that file)
    resolvedOpenWithItems = openWithItems;
    resolvedOpenWithPath = requestedOpenWithPath;
    if (shareMenu && QVImageCore::isSameFilePath(shareMenuPath, resolvedOpenWithPath))
        fillShareMenu();

    for (int i = 0; i < qvApp->getActionManager().getOpenWithMaxLength(); i++) {
        const auto clonedActions = qvApp->getActionManager().getAllClonesOfAction(
                "openwith" + QString::number(i), this);
        for (const auto &action : clonedActions) {
            // If we are within the bounds of the open with list
            if (i < openWithItems.length()) {
                auto openWithItem = openWithItems.value(i);

                action->setVisible(true);
                action->setIconVisibleInMenu(
                        false); // Hide icon temporarily to speed up updates in certain cases
                action->setText(openWithItem.name);
                if (!openWithItem.iconName.isEmpty())
                    action->setIcon(QIcon::fromTheme(openWithItem.iconName));
                else
                    action->setIcon(openWithItem.icon);
                auto data = action->data().toList();
                data.replace(1, QVariant::fromValue(openWithItem));
                action->setData(data);
                action->setIconVisibleInMenu(true);
            } else {
                action->setVisible(false);
            }
        }
    }
}

void MainWindow::updateInfoPanel()
{
    // The photo on the screen; a file that couldn't be opened with what the file system says of it
    const auto &details = getCurrentFileDetails();
    BomInfoPanel::Photo photo;
    if (details.isPixmapLoaded || details.errorData.hasError) {
        photo.path = details.fileInfo.absoluteFilePath();
        photo.size = details.fileInfo.exists() ? details.fileInfo.size() : -1;
        photo.modified = details.fileInfo.lastModified();
        photo.dimensions = details.orientationSwapsSize ? details.baseImageSize.transposed()
                                                        : details.baseImageSize;
        photo.format = details.format;
        photo.failed = details.errorData.hasError;
    }
    infoPanel->setPhoto(photo);
}

void MainWindow::updateWindowTitle()
{
    QString newString = QCoreApplication::applicationName();
    if (getCurrentFileDetails().fileInfo.isFile()) {
        switch (qvApp->getSettingsManager().getInt(SettingsManager::Setting::TitleBarMode)) {
        case 1: {
            newString = getCurrentFileDetails().fileInfo.fileName();
            break;
        }
        case 2: {
            newString = QString::number(getCurrentFileDetails().loadedIndexInFolder + 1);
            newString += "/" + QString::number(getCurrentFileDetails().folderFileInfoList.count());
            newString += " - " + getCurrentFileDetails().fileInfo.fileName();
            break;
        }
        case 3: {
            newString = QString::number(getCurrentFileDetails().loadedIndexInFolder + 1);
            newString += "/" + QString::number(getCurrentFileDetails().folderFileInfoList.count());
            newString += " - " + getCurrentFileDetails().fileInfo.fileName();
            if (!getCurrentFileDetails().errorData.hasError) {
                newString += " - " + QString::number(getCurrentFileDetails().baseImageSize.width());
                newString += "x" + QString::number(getCurrentFileDetails().baseImageSize.height());
                newString += " - "
                        + QLocale().formattedDataSize(getCurrentFileDetails().fileInfo.size());
            }
            newString += " - " + QCoreApplication::applicationName();
            break;
        }
        }
    }

    setWindowTitle(newString);

    // Update fullscreen label to titlebar text as well
    ui->fullscreenLabel->setText(newString);
}

void MainWindow::updateWindowFilePath()
{
    if (!windowHandle())
        return;

    const bool shouldPopulate = getCurrentFileDetails().isPixmapLoaded;
    windowHandle()->setFilePath(shouldPopulate ? getCurrentFileDetails().fileInfo.absoluteFilePath()
                                               : "");
}

void MainWindow::setWindowSize()
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return;

    // check if the program is configured to resize the window
    int windowResizeMode =
            qvApp->getSettingsManager().getInt(SettingsManager::Setting::WindowResizeMode);
    if (!(windowResizeMode == 2 || (windowResizeMode == 1 && justLaunchedWithImage)))
        return;

    justLaunchedWithImage = false;

    // check if window is maximized or fullscreened
    if (windowState().testFlag(Qt::WindowMaximized) || windowState().testFlag(Qt::WindowFullScreen))
        return;

    qreal minWindowResizedPercentage =
            qvApp->getSettingsManager().getInt(SettingsManager::Setting::MinWindowResizedPercentage)
            / 100.0;
    qreal maxWindowResizedPercentage =
            qvApp->getSettingsManager().getInt(SettingsManager::Setting::MaxWindowResizedPercentage)
            / 100.0;

    QSize imageSize = getCurrentFileDetails().loadedPixmapSize;
    imageSize -= QSize(4, 4);

    // Try to grab the current screen
    QScreen *currentScreen = screenContaining(frameGeometry());

    // makeshift validity check
    bool screenValid = QGuiApplication::screens().contains(currentScreen);
    // Use first screen as fallback
    if (!screenValid)
        currentScreen = QGuiApplication::screens().at(0);

    QSize extraWidgetsSize{ 0, 0 };

    if (menuBar()->isVisible())
        extraWidgetsSize.rheight() += menuBar()->height();

    const int titlebarOverlap = getTitlebarOverlap();
    if (titlebarOverlap != 0)
        extraWidgetsSize.rheight() += titlebarOverlap;

    const QSize windowFrameSize = frameGeometry().size() - geometry().size();
    const QSize hardLimitSize = currentScreen->availableSize() - windowFrameSize - extraWidgetsSize;
    const QSize screenSize = currentScreen->size();
    const QSize minWindowSize = (screenSize * minWindowResizedPercentage).boundedTo(hardLimitSize);
    const QSize maxWindowSize = (screenSize * maxWindowResizedPercentage).boundedTo(hardLimitSize);

    if (imageSize.width() < minWindowSize.width() && imageSize.height() < minWindowSize.height()) {
        imageSize.scale(minWindowSize, Qt::KeepAspectRatio);
    } else if (imageSize.width() > maxWindowSize.width()
               || imageSize.height() > maxWindowSize.height()) {
        imageSize.scale(maxWindowSize, Qt::KeepAspectRatio);
    }

    // Windows reports the wrong minimum width, so we constrain the image size relative to the dpi
    // to stop weirdness with tiny images
#ifdef Q_OS_WIN
    auto minimumImageSize = QSize(qRound(logicalDpiX() * 1.5), logicalDpiY() / 2);
    if (imageSize.boundedTo(minimumImageSize) == imageSize)
        imageSize = minimumImageSize;
#endif

    // Match center after new geometry
    // This is smoother than a single geometry set for some reason
    QRect oldRect = geometry();
    resize(imageSize + extraWidgetsSize);
    QRect newRect = geometry();
    newRect.moveCenter(oldRect.center());

    // Ensure titlebar is not above or below the available screen area
    const QRect availableScreenRect = currentScreen->availableGeometry();
    const int topFrameHeight = geometry().top() - frameGeometry().top();
    const int windowMinY = availableScreenRect.top() + topFrameHeight;
    const int windowMaxY =
            availableScreenRect.top() + availableScreenRect.height() - titlebarOverlap;
    if (newRect.top() < windowMinY)
        newRect.moveTop(windowMinY);
    if (newRect.top() > windowMaxY)
        newRect.moveTop(windowMaxY);

    setGeometry(newRect);
}

// Initially copied from Qt source code (QGuiApplication::screenAt) and then customized
QScreen *MainWindow::screenContaining(const QRect &rect)
{
    QScreen *bestScreen = nullptr;
    int bestScreenArea = 0;
    QVarLengthArray<const QScreen *, 8> visitedScreens;
    const auto screens = QGuiApplication::screens();
    for (const QScreen *screen : screens) {
        if (visitedScreens.contains(screen))
            continue;
        // The virtual siblings include the screen itself, so iterate directly
        const auto siblings = screen->virtualSiblings();
        for (QScreen *sibling : siblings) {
            const QRect intersect = sibling->geometry().intersected(rect);
            const int area = intersect.width() * intersect.height();
            if (area > bestScreenArea) {
                bestScreen = sibling;
                bestScreenArea = area;
            }
            visitedScreens.append(sibling);
        }
    }
    return bestScreen;
}

bool MainWindow::getIsPixmapLoaded() const
{
    return getCurrentFileDetails().isPixmapLoaded;
}

void MainWindow::setJustLaunchedWithImage(bool value)
{
    justLaunchedWithImage = value;
}

void MainWindow::openUrl(const QUrl &url)
{
    if (!url.isValid()) {
        QMessageBox::critical(this, tr("Error"), tr("Error: URL is invalid"));
        return;
    }

    auto request = QNetworkRequest(url);
    auto *reply = networkAccessManager.get(request);
    auto *progressDialog = new QProgressDialog(tr("Downloading image..."), tr("Cancel"), 0, 100);
    progressDialog->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    progressDialog->setAutoClose(false);
    progressDialog->setAutoReset(false);
    progressDialog->setWindowTitle(tr("Open URL..."));
    progressDialog->open();

    connect(progressDialog, &QProgressDialog::canceled, reply, [reply] { reply->abort(); });

    connect(reply, &QNetworkReply::downloadProgress, progressDialog,
            [progressDialog](qreal bytesReceived, qreal bytesTotal) {
                auto percent = (bytesReceived / bytesTotal) * 100;
                progressDialog->setValue(qRound(percent));
            });

    connect(reply, &QNetworkReply::finished, progressDialog, [progressDialog, reply, this] {
        if (reply->error()) {
            progressDialog->close();
            QMessageBox::critical(this, tr("Error"),
                                  tr("Error ") + QString::number(reply->error()) + ": "
                                          + reply->errorString());

            progressDialog->deleteLater();
            return;
        }

        progressDialog->setMaximum(0);

        auto *tempFile = new QTemporaryFile(this);
        tempFile->setFileTemplate(QDir::tempPath() + "/" + qvApp->applicationName()
                                  + ".XXXXXX.png");

        auto *saveFutureWatcher = new QFutureWatcher<bool>();
        connect(saveFutureWatcher, &QFutureWatcher<bool>::finished, this,
                [progressDialog, tempFile, saveFutureWatcher, this]() {
                    progressDialog->close();
                    if (saveFutureWatcher->result()) {
                        if (tempFile->open()) {
                            openFile(tempFile->fileName());
                        }
                    } else {
                        QMessageBox::critical(this, tr("Error"), tr("Error: Invalid image"));
                        tempFile->deleteLater();
                    }
                    progressDialog->deleteLater();
                    saveFutureWatcher->deleteLater();
                });

        saveFutureWatcher->setFuture(QtConcurrent::run([reply, tempFile] {
            return QImage::fromData(reply->readAll()).save(tempFile, "png");
        }));
    });
}

void MainWindow::pickUrl()
{
    auto inputDialog = new QInputDialog(this);
    inputDialog->setWindowTitle(tr("Open URL..."));
    inputDialog->setLabelText(tr("URL of a supported image file:"));
    inputDialog->resize(350, inputDialog->height());
    inputDialog->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    connect(inputDialog, &QInputDialog::finished, this, [inputDialog, this](int result) {
        if (result) {
            const auto url = QUrl(inputDialog->textValue());
            openUrl(url);
        }
        inputDialog->deleteLater();
    });
    inputDialog->open();
}

void MainWindow::reloadFile()
{
    graphicsView->reloadFile();
}

void MainWindow::openWith(const OpenWith::OpenWithItem &openWithItem)
{
    OpenWith::openWith(getActionFilePath(), openWithItem);
}

void MainWindow::openContainingFolder()
{
    // The photo shown, or the file that couldn't be opened (the one its read tried)
    const auto &fileDetails = getCurrentFileDetails();
    const QString filePath = getActionFilePath();
    if ((!fileDetails.isPixmapLoaded && !fileDetails.errorData.hasError) || filePath.isEmpty())
        return;

    showInFolder(filePath);
}

void MainWindow::showInFolder(const QString &path)
{
    if (path.isEmpty())
        return;

    const QFileInfo selectedFileInfo(path);

    // A file that is gone: its folder, if that is still there
    if (QVImageCore::isFileGone(path)) {
        if (QFileInfo(selectedFileInfo.absolutePath()).isDir())
            QDesktopServices::openUrl(QUrl::fromLocalFile(selectedFileInfo.absolutePath()));
        return;
    }

#ifdef Q_OS_WIN
    QProcess::startDetached(
            "explorer",
            QStringList() << "/select,"
                          << QDir::toNativeSeparators(selectedFileInfo.absoluteFilePath()));
#elif defined Q_OS_MACOS
    QProcess::execute("open", QStringList() << "-R" << selectedFileInfo.absoluteFilePath());
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(selectedFileInfo.absolutePath()));
#endif
}

void MainWindow::toggleInfoPanel()
{
    // Like the bar's Info: not where the window has no room for the panel (whether it was open
    // stays as it was, for when the window widens)
    if (!infoPanel->hasRoom())
        return;
    setInfoPanelOpen(!isInfoPanelOpen());
}

void MainWindow::setInfoPanelOpen(bool open)
{
    // Closing it from its own buttons by keyboard: the keys go back to the photo
    if (!open && infoPanel->isAncestorOf(QApplication::focusWidget()))
        graphicsView->setFocus(Qt::OtherFocusReason);
    updateInfoPanel();
    infoPanel->setOpen(open);
    updateInfoButton();
}

bool MainWindow::isInfoPanelOpen() const
{
    return infoPanel->isOpen();
}

void MainWindow::askDeleteFile(bool permanent)
{
    if (isEditBusy())
        return;
    if (!permanent && !qvApp->getSettingsManager().getBool(SettingsManager::Setting::AskDelete)) {
        deleteFile(permanent);
        return;
    }

    // The photo showing, or the one the can't-open view is about
    const QString filePath = getActionFilePath();
    const QFileInfo fileInfo(filePath);
    const QString fileName = fileInfo.fileName();

    if (!fileInfo.isWritable()) {
        QMessageBox::critical(
                this, tr("Error"),
                tr("Can't delete %1:\nNo write permission or file is read-only.").arg(fileName));
        return;
    }

    QString messageText;
    if (permanent) {
        messageText = tr("Are you sure you want to delete %1 permanently? This can't be undone.")
                              .arg(fileName);
    } else {
#ifdef Q_OS_WIN
        messageText = tr("Are you sure you want to move %1 to the Recycle Bin?").arg(fileName);
#else
        messageText = tr("Are you sure you want to move %1 to the Trash?").arg(fileName);
#endif
    }

    auto *msgBox = new QMessageBox(QMessageBox::Question, tr("Delete"), messageText,
                                   QMessageBox::Yes | QMessageBox::No, this);
    if (!permanent)
        msgBox->setCheckBox(new QCheckBox(tr("Do not ask again")));

    connect(msgBox, &QMessageBox::finished, this, [this, msgBox, permanent, filePath](int result) {
        // deleteFile acts on the image showing now; a slideshow may have moved on since asking.
        if (result != QMessageBox::Yes || getActionFilePath() != filePath)
            return;

        if (!permanent) {
            QSettings settings;
            settings.beginGroup("options");
            settings.setValue("askdelete", !msgBox->checkBox()->isChecked());
            qvApp->getSettingsManager().loadSettings();
        }
        this->deleteFile(permanent);
    });

    msgBox->open();
}

void MainWindow::deleteFile(bool permanent)
{
    if (isEditBusy())
        return;
    // The photo showing, or the one the can't-open view is about
    const QString filePath = getActionFilePath();
    const QString fileName = QFileInfo(filePath).fileName();

    // Its turns still to be written go into it first, this window's and any other's: it goes to
    // the Trash as it shows (and comes back from it so), and the Trash's record of which file it
    // is is taken after them
    BomRotationSaver::settleEverywhere(filePath);

#if defined COCOA_LOADED || defined QV_BUILDING_TESTS
    if (!permanent) {
        // macOS can move an open file to the Trash, so keep the image open until we know whether
        // that worked. If the location can't take it to the Trash, offer to delete it immediately
        // instead, like Finder does.
        const QString identity = fileIdentity(filePath);
        const auto result = moveFileToTrash(filePath);
        if (!result.success) {
            if (!result.permissionDenied && QFile::exists(filePath)) {
                askDeleteImmediately(filePath, identity,
                                     result.trashUnsupported
                                             ? tr("This location doesn't support the Trash.")
                                             : result.errorDescription);
            } else {
                showErrorMessage(tr("Can't delete %1.").arg(fileName), result.errorDescription);
            }
            return;
        }

        graphicsView->closeImage();
        finishDelete(filePath, result.pathInTrash);
        return;
    }
#endif

    graphicsView->closeImage();

    bool success;
    QString trashFilePath;
    if (permanent) {
        success = QFile::remove(filePath);
    } else {
#if (QT_VERSION >= QT_VERSION_CHECK(5, 15, 0))
        QFile file(filePath);
        success = file.moveToTrash();
        if (success)
            trashFilePath = file.fileName();
#elif defined Q_OS_UNIX && !defined Q_OS_MACOS
        trashFilePath = deleteFileLinuxFallback(filePath, false);
        success = !trashFilePath.isEmpty();
#else
        QMessageBox::critical(this, tr("Not Supported"),
                              tr("This program was compiled with an old version of Qt and this "
                                 "feature is not available.\n"
                                 "If you see this message, please report a bug!"));

        return;
#endif
    }

    if (!success || QFile::exists(filePath)) {
        openFile(filePath);
        QMessageBox::critical(this, tr("Error"), tr("Can't delete %1.").arg(fileName));
        return;
    }

    finishDelete(filePath, trashFilePath);
}

void MainWindow::finishDelete(const QString &filePath, const QString &trashFilePath)
{
    // Its turns are in it: nothing more to write there, and their Undo is over
    rotationSaver->forget(filePath);

    // If the user already moved on and that file is still loading, that is where we end up
    if (!graphicsView->isLoading()
        || QVImageCore::isSameFilePath(graphicsView->getNavigationTargetPath(), filePath)) {
        auto afterDelete =
                qvApp->getSettingsManager().getInt(SettingsManager::Setting::AfterDelete);
        if (afterDelete > 1)
            nextFile();
        else if (afterDelete < 1)
            previousFile();
    }

    if (!trashFilePath.isEmpty()) {
        // A file put back from the Trash and deleted again can land at the same Trash path. Older
        // entries for that path no longer refer to what is there, so keep only the newest.
        for (int i = lastDeletedFiles.size() - 1; i >= 0; --i) {
            if (lastDeletedFiles.at(i).pathInTrash == trashFilePath)
                lastDeletedFiles.removeAt(i);
        }
        // Which item it is there, so that only this one ever comes back: the Trash may be emptied
        // and another file moved to the same path
        const DeletedPaths deletion = { trashFilePath, filePath, trashItemIdentity(trashFilePath) };
        if (deletion.identity.isEmpty()) {
            // Moved, but where it is can't be told from what may come there later: no Undo, which
            // could put back another file
            showToast(movedToTrashText(), QString(), {});
        } else {
            lastDeletedFiles.push(deletion);
            // In the Trash, so it can come back: the note offers to (spec §6.8)
            showDeletionNote(deletion);
        }
    }

    disableActions();
}

void MainWindow::showDeletionNote(const DeletedPaths &deletion)
{
    // For 4 seconds, longer while the pointer or the keyboard is on it. A newer deletion's note
    // replaces it, and Edit > Undo puts back the newest deletion first, so while the note shows,
    // both undo the same one. The older deletions stay on Edit > Undo.
    showToast(movedToTrashText(), undoText(), [this, deletion]() { undoDeletion(deletion); });
    noteDeletion = deletion;
}

bool MainWindow::trashIsRecycleBin()
{
    // Windows calls its Trash the Recycle Bin (the owner's choice for the notes, 2026-12-03)
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

QString MainWindow::movedToTrashText()
{
    return movedToTrashText(trashIsRecycleBin());
}

QString MainWindow::movedToTrashText(bool recycleBin)
{
    if (recycleBin) {
        //: The note after deleting a photo on Windows, whose Trash is the Recycle Bin
        return tr("Moved to Recycle Bin");
    }
    //: The note after deleting a photo on macOS and Linux
    return tr("Moved to Trash");
}

QString MainWindow::undoText()
{
    //: The action on the note after moving a photo to the Trash, or rotating one: puts it back as
    //: it was
    return tr("Undo");
}

QString MainWindow::notInTrashText()
{
    return notInTrashText(trashIsRecycleBin());
}

QString MainWindow::notInTrashText(bool recycleBin)
{
    if (recycleBin) {
        //: A note on Windows after Undo when the photo it would put back is no longer in the
        //: Recycle Bin
        return tr("Couldn't find it in the Recycle Bin");
    }
    //: A note after Undo when the photo it would put back is no longer in the Trash
    return tr("Couldn't find it in the Trash");
}

void MainWindow::showErrorMessage(const QString &text, const QString &informativeText)
{
    auto *msgBox = new QMessageBox(QMessageBox::Critical, tr("Error"), text, QMessageBox::Ok, this);
    msgBox->setInformativeText(informativeText);
    msgBox->setAttribute(Qt::WA_DeleteOnClose);
    msgBox->open();
}

#if defined COCOA_LOADED || defined QV_BUILDING_TESTS
void MainWindow::askDeleteImmediately(const QString &filePath, const QString &identity,
                                      const QString &reason)
{
    const QString fileName = QFileInfo(filePath).fileName();

    auto *msgBox = new QMessageBox(QMessageBox::Warning, tr("Delete"),
                                   tr("%1 can't be moved to the Trash.").arg(fileName),
                                   QMessageBox::NoButton, this);
    QString informativeText =
            tr("Do you want to delete it immediately? You can't undo this action.");
    if (!reason.isEmpty())
        informativeText = reason + QStringLiteral("\n\n") + informativeText;
    msgBox->setInformativeText(informativeText);
    auto *deleteButton = msgBox->addButton(tr("Delete Immediately"), QMessageBox::DestructiveRole);
    // A button of our own rather than QMessageBox::Cancel, whose text Qt doesn't translate here.
    auto *cancelButton = msgBox->addButton(tr("Cancel"), QMessageBox::RejectRole);
    msgBox->setDefaultButton(cancelButton);
    msgBox->setEscapeButton(cancelButton);
    msgBox->setAttribute(Qt::WA_DeleteOnClose);

    connect(msgBox, &QMessageBox::finished, this,
            [this, msgBox, deleteButton, filePath, fileName, identity]() {
                // The image stays open while asking; don't delete whatever else might be showing
                // now, nor a newer file that has since replaced this one.
                if (msgBox->clickedButton() != deleteButton || getActionFilePath() != filePath)
                    return;

                if (fileIdentity(filePath) != identity) {
                    showErrorMessage(
                            tr("%1 changed while you were being asked, so it wasn't deleted.")
                                    .arg(fileName));
                    return;
                }

                deleteFile(true);
            });

    msgBox->open();
}
#endif

QString MainWindow::deleteFileLinuxFallback(const QString &path, bool putBack)
{
    QStringList gioArgs = { "trash", path };
    if (putBack)
        gioArgs.insert(1, "--restore");

    QProcess process;
    process.start("gio", gioArgs);
    process.waitForFinished();

    if (process.error() != QProcess::FailedToStart && !putBack) {
        process.start("gio", { "trash", "--list" });
        process.waitForFinished();

        const auto &output = QString(process.readAllStandardOutput()).split("\n");
        for (const auto &line : output) {
            if (line.contains(path))
                return line.split("\t").at(0);
        }
    }

    qWarning("Failed to use linux fallback delete");
    return "";
}

void MainWindow::undoDelete()
{
    if (lastDeletedFiles.isEmpty())
        return;
    // A copy: undoing takes the entry off the stack before it opens the photo again
    const DeletedPaths newest = lastDeletedFiles.top();
    undoDeletion(newest);
}

void MainWindow::undoDeletion(DeletedPaths deletion)
{
    if (isEditBusy())
        return;
    // Only one still waiting: the note's may have been undone from the menu already
    if (!lastDeletedFiles.contains(deletion))
        return;
    // The note offering this one has nothing left to do
    if (noteDeletion == deletion) {
        noteDeletion = {};
        toast->dismiss();
    }
    const auto forget = [this, deletion]() {
        const auto index = lastDeletedFiles.lastIndexOf(deletion);
        if (index >= 0)
            lastDeletedFiles.removeAt(index);
        disableActions();
    };

    if (deletion.pathInTrash.isEmpty() || deletion.previousPath.isEmpty()) {
        forget();
        return;
    }

    // Only the item this deletion put in the Trash comes back, whichever way it went there. Gone
    // from the Trash, or another file at its place now (the Trash emptied, then another folder's
    // file of that name deleted), it can never be restored: nothing moves, and Undo goes on to the
    // older ones. (fileIdentity also sees a relative symbolic link, which dangles in the Trash.)
    const QString identityNow = trashItemIdentity(deletion.pathInTrash);
    if (identityNow.isEmpty() || identityNow != deletion.identity) {
        forget();
        showToast(notInTrashText(), QString(), {});
        return;
    }

#if (QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)) || (defined Q_OS_MACOS && COCOA_LOADED)
    const QString fileName = QFileInfo(deletion.previousPath).fileName();

    const QFileInfo destinationInfo(deletion.previousPath);
    // isSymLink: QFile::rename doesn't see a dangling link there and would write through it.
    const bool destinationTaken = destinationInfo.exists() || destinationInfo.isSymLink();
    QFile trashedFile(deletion.pathInTrash);
    if (destinationTaken || !trashedFile.rename(deletion.previousPath)) {
        // While the file is still in the Trash, keep the entry: once the problem is out of the way
        // (another file now at the original path, its folder renamed...) the user can retry. Or
        // they can skip it to get to older deletions; the file stays in the Trash either way.
        auto *msgBox = new QMessageBox(QMessageBox::Critical, tr("Error"),
                                       tr("Failed undoing deletion of %1.").arg(fileName),
                                       QMessageBox::Ok, this);
        msgBox->setInformativeText(
                (destinationTaken ? tr("Another file is already at its original location.")
                                  : trashedFile.errorString())
                + QStringLiteral("\n\n")
                + tr("Skip it to restore earlier deletions. The file stays in the Trash."));
        auto *skipButton = msgBox->addButton(tr("Skip"), QMessageBox::ActionRole);
        msgBox->setDefaultButton(QMessageBox::Ok);
        msgBox->setEscapeButton(QMessageBox::Ok);
        msgBox->setAttribute(Qt::WA_DeleteOnClose);
        connect(msgBox, &QMessageBox::finished, this, [msgBox, skipButton, forget]() {
            if (msgBox->clickedButton() == skipButton)
                forget();
        });
        msgBox->open();
        return;
    }
#elif defined Q_OS_UNIX && !defined Q_OS_MACOS
    deleteFileLinuxFallback(deletion.pathInTrash, true);
#else
    QMessageBox::critical(this, tr("Not Supported"),
                          tr("This program was compiled with an old version of Qt and this feature "
                             "is not available.\n"
                             "If you see this message, please report a bug!"));

    return;
#endif

    forget();
    openFile(deletion.previousPath);
}

void MainWindow::copy()
{
    auto *mimeData = graphicsView->getMimeData();
    if (!mimeData->hasImage() || !mimeData->hasUrls()) {
        mimeData->deleteLater();
        return;
    }

    QApplication::clipboard()->setMimeData(mimeData);
}

void MainWindow::paste()
{
    const QMimeData *mimeData = QApplication::clipboard()->mimeData();
    if (mimeData == nullptr)
        return;

    if (mimeData->hasText()) {
        auto url = QUrl(mimeData->text());

        if (url.isValid() && (url.scheme() == "http" || url.scheme() == "https")) {
            openUrl(url);
            return;
        }
    }

    graphicsView->loadMimeData(mimeData);
    updateEmptyView();
}

void MainWindow::rename()
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return;
    // One at a time: a menu or a key may still ask while the sheet is open
    if (renameWindow) {
        renameWindow->raise();
        return;
    }
    if (isEditBusy())
        return;

    // Turns still waiting go into their files first, so the window reads each file as they leave
    // it (a turned HEIC or TIFF changes size: read before, it would seem changed at Rename)
    rotationSaver->settleAll();
    // The folder as it is now, not as it was listed when the photo was opened: asked when the
    // window opens and again after a rename that didn't happen, its turns written first too
    const auto listFolder = [this]() {
        rotationSaver->settleAll();
        graphicsView->refreshFolder();
        updateBarPosition();
        QStringList folder;
        const auto &files = getCurrentFileDetails().folderFileInfoList;
        for (const auto &file : files)
            folder << file.absoluteFilePath;
        return folder;
    };
    renameWindow = new BomRenameWindow(this, getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                       listFolder,
                                       [this](const QList<BomRename::Change> &changes,
                                              const QList<BomRename::Change> &unchanged) {
                                           return renamePhotos(changes, unchanged);
                                       });
    openEditSheet(renameWindow);
}

BomRename::Result MainWindow::renamePhotos(const QList<BomRename::Change> &changes,
                                           const QList<BomRename::Change> &unchanged)
{
    const BomRename::Result result = renameFiles(changes, unchanged);
    if (result.success && !changes.isEmpty()) {
        // One note for the batch, whose Undo puts every name back (spec §6.15): checking each file
        // as it was seen at its new name, the way the renaming told files apart (by size and time
        // where the volume gave renamed files other numbers)
        QList<BomRename::Change> done = changes;
        for (int i = 0; i < int(done.size()) && i < int(result.renamed.size()); ++i)
            done[i].version = result.renamed.at(i);
        const bool bySizeAndTime = result.bySizeAndTime;
        showToast(renamedText(int(changes.size())), undoText(),
                  [this, done, bySizeAndTime]() { undoRename(done, bySizeAndTime); });
    }
    return result;
}

void MainWindow::undoRename(const QList<BomRename::Change> &changes, bool bySizeAndTime)
{
    const BomRename::Result result = renameFiles(BomRename::reversed(changes), {}, bySizeAndTime);
    if (result.success)
        return;
    QString reason;
    QStringList recovery;
    if (result.changedSince) {
        //: Why Undo after renaming photos didn't put their names back
        reason = tr("A photo was changed, moved or renamed again since, so every name stays as "
                    "it is.");
    } else {
        reason = QStringLiteral("%1: %2").arg(QFileInfo(result.path).fileName(), result.error);
        if (result.incomplete) {
            //: After Undo of a rename failed halfway and some names couldn't be put back either.
            //: A list of each such photo follows: the name Undo would give it → where it is now.
            reason += QStringLiteral("\n\n")
                    + tr("Some photos couldn't get their names back. Check the folder.");
            for (const BomRename::Result::Left &left : result.left)
                recovery << BomRenameWindow::recoveryLine(left);
        }
    }
    auto *msgBox = new QMessageBox(QMessageBox::Critical, tr("Error"),
                                   //: When Undo after renaming photos couldn't put their names back
                                   tr("Couldn't undo the rename."), QMessageBox::Ok, this);
    msgBox->setObjectName(QStringLiteral("undoRenameError"));
    msgBox->setInformativeText(reason);
    // The list in the box's details, which scroll and can be selected and copied
    if (!recovery.isEmpty())
        msgBox->setDetailedText(recovery.join(QLatin1Char('\n')));
    msgBox->setAttribute(Qt::WA_DeleteOnClose);
    msgBox->open();
}

BomRename::Result MainWindow::renameFiles(const QList<BomRename::Change> &changes,
                                          const QList<BomRename::Change> &unchanged,
                                          bool bySizeAndTime)
{
    // Each file's turns go into it under the name it has before it moves, in every window. For
    // Undo, the new names.
    for (const BomRename::Change &change : changes)
        BomRotationSaver::settleEverywhere(change.from);
    // The photo showing goes along with its new name
    const QString shownPath = getCurrentFileDetails().fileInfo.absoluteFilePath();
    QString shownTo;
    for (const BomRename::Change &change : changes) {
        if (QVImageCore::isSameFilePath(change.from, shownPath))
            shownTo = change.to;
    }
    // An animation reads its file as it plays; let go of it while the file is renamed
    bool closedMovie = false;
    if (!shownTo.isEmpty()) {
        if (QIODevice *device = graphicsView->getLoadedMovie().device()) {
            closedMovie = device->isOpen();
            device->close();
        }
    }

    const BomRename::Result result = BomRename::apply(changes, unchanged, bySizeAndTime);

    // The saver lets go of the names whose photos moved, so nothing is ever written to them
    // afterwards (an Undo of those turns wouldn't find the file there; another photo may take the
    // name): every name after a rename, else those a failure couldn't put back. A photo still
    // under its own name keeps its turns and their note's Undo.
    if (result.success) {
        for (const BomRename::Change &change : changes)
            rotationSaver->forget(change.from);
    } else {
        for (const BomRename::Result::Left &left : result.left)
            rotationSaver->forget(left.original);
    }

    // Where the photo showing is now: its new name, or, when a failure couldn't put it back
    // under its own, wherever it was left
    QString followTo = result.success ? shownTo : QString();
    for (const BomRename::Result::Left &left : result.left) {
        // Only a place known to be the photo's: never a name another file has taken
        if (!left.now.isEmpty() && QVImageCore::isSameFilePath(left.original, shownPath))
            followTo = left.now;
    }
    // Turns kept on screen (they couldn't be saved) stay on the photo showing under its new name:
    // first, before it opens there
    if (!followTo.isEmpty())
        graphicsView->keptTurnsRenamed(shownPath, followTo);
    graphicsView->refreshFolder();
    if (!followTo.isEmpty())
        openFile(followTo);
    else if (closedMovie)
        graphicsView->reloadFile();
    updateBarPosition();
    disableActions();
    return result;
}

QString MainWindow::renamedText(int count)
{
    if (count == 1) {
        //: The note after renaming one photo
        return tr("Renamed");
    }
    //: The note after renaming several photos at once
    return tr("Renamed %n Photos", nullptr, count);
}

void MainWindow::zoomIn()
{
    graphicsView->zoomIn();
}

void MainWindow::zoomOut()
{
    graphicsView->zoomOut();
}

void MainWindow::resetZoom()
{
    graphicsView->resetScale();
}

void MainWindow::originalSize()
{
    graphicsView->originalSize();
}

void MainWindow::rotateRight()
{
    if (isEditBusy())
        return;
    graphicsView->rotateImage(90);
    resetZoom();
    saveTurn(1);
}

void MainWindow::rotateLeft()
{
    if (isEditBusy())
        return;
    graphicsView->rotateImage(-90);
    resetZoom();
    saveTurn(-1);
}

void MainWindow::saveTurn(int quarterTurns)
{
    // A photo showing: not a file that couldn't be opened, nor an empty window
    const auto &details = getCurrentFileDetails();
    if (!rotationSaver->canSave() || !details.isPixmapLoaded || details.errorData.hasError)
        return;
    const QString path = details.fileInfo.absoluteFilePath();
    // Its last turns' note still up: these join them, and one Undo takes them all back
    const bool noteUp = toast->isShowing() && noteRotationPath == path
            && noteRotationGroup == rotationSaver->group(path);
    rotationSaver->turned(path, graphicsView->getLoadedFileVersion(), quarterTurns, noteUp);
}

void MainWindow::showTurnsKeptOnScreen(const QString &path)
{
    // The note says the turns stay on screen only, which holds only while the photo they were
    // given to shows and isn't being left for another: there they stay, also when it is read
    // again. A photo left already lost its turns on screen (spec §6.2): nothing is said for it.
    const auto &details = getCurrentFileDetails();
    if (!details.isPixmapLoaded
        || !QVImageCore::isSameFilePath(details.fileInfo.absoluteFilePath(), path)
        || !QVImageCore::isSameFilePath(graphicsView->getNavigationTargetPath(), path))
        return;
    graphicsView->keepTurnsOnScreen(path);
    showToast(notSavedRotatedText(), QString(), {});
}

void MainWindow::showRotationNote(const QString &path, quint64 group)
{
    // For 4 seconds, longer while the pointer or the keyboard is on it, as after deleting
    showToast(rotatedText(), undoText(), [this, path, group]() { undoRotation(path, group); });
    noteRotationPath = path;
    noteRotationGroup = group;
}

void MainWindow::undoRotation(const QString &path, quint64 group)
{
    if (noteRotationPath == path && noteRotationGroup == group) {
        noteRotationPath.clear();
        noteRotationGroup = 0;
    }
    bool photoChanged = false;
    const int quarterTurns = rotationSaver->undo(path, group, &photoChanged);
    // Another program wrote the photo, or put another one there, since it was saved: Undo would
    // write over that, so nothing changes, on screen either
    if (photoChanged) {
        showToast(notUndoneText(), QString(), {});
        return;
    }
    if (quarterTurns <= 0)
        return;
    // The photo, if it shows, turns back at once; its file follows
    const auto &details = getCurrentFileDetails();
    if (details.isPixmapLoaded
        && QVImageCore::isSameFilePath(details.fileInfo.absoluteFilePath(), path)) {
        graphicsView->rotateImage(-quarterTurns * 90);
        resetZoom();
    }
}

QString MainWindow::rotatedText()
{
    //: The note after rotating a photo, once it is saved rotated in its file
    return tr("Rotated");
}

QString MainWindow::notSavedRotatedText()
{
    //: The note after rotating a photo whose file can't be saved rotated (it is read-only, or a
    //: kind of file that can't keep a rotation): the photo is rotated on screen only
    return tr("Can't save this file rotated, so it's only rotated on screen");
}

QString MainWindow::notUndoneText()
{
    //: The note when Undo after rotating a photo can't put it back, as another app changed the
    //: photo (or put another file in its place) since it was saved rotated
    return tr("The photo changed, so it can't be undone");
}

void MainWindow::mirror()
{
    graphicsView->scale(-1, 1);
    resetZoom();
}

void MainWindow::flip()
{
    graphicsView->scale(1, -1);
    resetZoom();
}

void MainWindow::firstFile()
{
    graphicsView->goToFile(QVGraphicsView::GoToFileMode::first);
}

void MainWindow::previousFile()
{
    graphicsView->goToFile(QVGraphicsView::GoToFileMode::previous);
}

void MainWindow::nextFile()
{
    graphicsView->goToFile(QVGraphicsView::GoToFileMode::next);
}

void MainWindow::lastFile()
{
    graphicsView->goToFile(QVGraphicsView::GoToFileMode::last);
}

void MainWindow::randomFile()
{
    graphicsView->goToFile(QVGraphicsView::GoToFileMode::random);
}

void MainWindow::saveFrameAs()
{
    QSettings settings;
    settings.beginGroup("recents");
    if (!getCurrentFileDetails().isMovieLoaded)
        return;

    if (graphicsView->getLoadedMovie().state() == QMovie::Running) {
        pause();
    }
    QFileDialog *saveDialog = new QFileDialog(this, tr("Save Frame As..."));
    saveDialog->setDirectory(settings.value("lastFileDialogDir", QDir::homePath()).toString());
    saveDialog->setNameFilters(qvApp->getNameFilterList());
    saveDialog->selectFile(getCurrentFileDetails().fileInfo.baseName() + "-"
                           + QString::number(graphicsView->getLoadedMovie().currentFrameNumber())
                           + ".png");
    saveDialog->setDefaultSuffix("png");
    saveDialog->setAcceptMode(QFileDialog::AcceptSave);
    saveDialog->open();
    connect(saveDialog, &QFileDialog::fileSelected, this, [=](const QString &fileName) {
        graphicsView->originalSize();
        for (int i = 0; i < graphicsView->getLoadedMovie().frameCount(); i++)
            nextFrame();

        graphicsView->getLoadedMovie().currentPixmap().save(fileName, nullptr, 100);
        graphicsView->resetScale();
    });
}

void MainWindow::pause()
{
    if (!getCurrentFileDetails().isMovieLoaded)
        return;

    // Paused only while another file loads counts as playing: the user wants it paused
    graphicsView->setPaused(graphicsView->getLoadedMovie().state() == QMovie::Running
                            || graphicsView->isPausedForLoad());
    updatePauseActions();
}

void MainWindow::updatePauseActions()
{
    // Paused only while another file loads counts as playing, as for pause()
    const bool paused = getCurrentFileDetails().isMovieLoaded
            && graphicsView->getLoadedMovie().state() != QMovie::Running
            && !graphicsView->isPausedForLoad();
    const QAction *libraryPause = qvApp->getActionManager().getAction("pause");
    const auto pauseActions = qvApp->getActionManager().getAllClonesOfAction("pause", this);
    for (QAction *pauseAction : pauseActions) {
        pauseAction->setText(paused ? tr("Res&ume") : libraryPause->text());
        // Its own icon whatever it says: Bom's glyph on Windows and Linux (macOS menus keep their
        // SF Symbol, which keepMenuSymbols puts back after a change)
        if (pauseAction->icon().cacheKey() != libraryPause->icon().cacheKey())
            pauseAction->setIcon(libraryPause->icon());
    }
}

void MainWindow::nextFrame()
{
    if (!getCurrentFileDetails().isMovieLoaded)
        return;

    graphicsView->jumpToNextFrame();
}

void MainWindow::toggleSlideshow()
{
    const auto slideshowActions = qvApp->getActionManager().getAllClonesOfAction("slideshow", this);

    if (slideshowTimer->isActive()) {
        slideshowTimer->stop();
        for (const auto &slideshowAction : slideshowActions) {
            slideshowAction->setText(tr("Start S&lideshow"));
            slideshowAction->setIcon(QIcon::fromTheme("media-playback-start"));
        }
    } else {
        slideshowTimer->start();
        for (const auto &slideshowAction : slideshowActions) {
            slideshowAction->setText(tr("Stop S&lideshow"));
            slideshowAction->setIcon(QIcon::fromTheme("media-playback-stop"));
        }
    }
}

void MainWindow::cancelSlideshow()
{
    if (slideshowTimer->isActive())
        toggleSlideshow();
}

void MainWindow::slideshowAction()
{
    // Let a slow load finish and show before moving on, rather than skipping past it
    if (graphicsView->isLoading())
        return;

    if (qvApp->getSettingsManager().getBool(SettingsManager::Setting::SlideshowReversed))
        previousFile();
    else
        nextFile();
}

void MainWindow::decreaseSpeed()
{
    if (!getCurrentFileDetails().isMovieLoaded)
        return;

    graphicsView->setSpeed(graphicsView->getLoadedMovie().speed() - 25);
}

void MainWindow::resetSpeed()
{
    if (!getCurrentFileDetails().isMovieLoaded)
        return;

    graphicsView->setSpeed(100);
}

void MainWindow::increaseSpeed()
{
    if (!getCurrentFileDetails().isMovieLoaded)
        return;

    graphicsView->setSpeed(graphicsView->getLoadedMovie().speed() + 25);
}

void MainWindow::toggleFullScreen()
{
    // Note: This is only triggered by the menu action, so the logic here should be kept to a
    // minimum. Anything that needs to run even if the window manager initiated the change should be
    // triggered by QEvent::WindowStateChange.

    // Disable updates during window state change to resolve visual glitches on macOS if the
    // titlebar is hidden
    setUpdatesEnabled(false);

    if (windowState().testFlag(Qt::WindowFullScreen)) {
        setWindowState(storedWindowState);
    } else {
        storedWindowState = windowState();

        showFullScreen();
    }

    setUpdatesEnabled(true);
}

void MainWindow::sharePhoto(QWidget *anchor, const QRect &anchorRect)
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return;
    shareFile(getCurrentFileDetails().fileInfo.absoluteFilePath(), anchor, anchorRect);
}

void MainWindow::shareFile(const QString &path, QWidget *anchor, const QRect &anchorRect)
{
    if (path.isEmpty())
        return;
    if (!anchor)
        anchor = controlBar->button(BomControlBar::Button::Share);
    const QRect anchorArea = anchorRect.isNull() ? anchor->rect() : anchorRect;

#ifdef COCOA_LOADED
    // macOS's share menu, pointing at the button (or the place the right-click menu opened)
    if (QGuiApplication::platformName() == QLatin1String("cocoa")) {
        QVCocoaFunctions::showSharePicker(path, anchor, anchorArea);
        return;
    }
#endif

    // Elsewhere, the apps that open it, as in Open With, above the button where the share menu
    // would be (or at the place the right-click menu opened)
    showOpenWithMenu(path, anchor, anchorArea);
}

void MainWindow::showOpenWithMenu(const QString &path, QWidget *anchor, const QRect &anchorRect)
{
    if (!anchor || path.isEmpty())
        return;
    const QRect anchorArea = anchorRect.isNull() ? anchor->rect() : anchorRect;

    if (shareMenu)
        shareMenu->close();
    shareMenu = new QMenu(this);
    shareMenu->setAttribute(Qt::WA_DeleteOnClose);
    shareMenuPath = path;
    shareMenuAnchor = QRect(anchor->mapToGlobal(anchorArea.topLeft()), anchorArea.size());
    fillShareMenu();
    const QRect geometry = placeShareMenu();
    shareMenu->popup(geometry.topLeft());
    shareMenu->setGeometry(geometry);
}

bool MainWindow::isOpenWithLookupPending() const
{
    return populateOpenWithTimer->isActive() || openWithLookupRunning;
}

QRect MainWindow::shareMenuArea() const
{
    // The screen the button's middle is on; if that is between screens or off them, the one
    // nearest the button; and the window's if there is none
    const QRect &anchor = shareMenuAnchor;
    const QScreen *screen = QGuiApplication::screenAt(anchor.center());
    if (!screen) {
        qint64 nearest = -1;
        const auto screens = QGuiApplication::screens();
        for (const QScreen *candidate : screens) {
            const QRect area = candidate->availableGeometry();
            const qint64 dx =
                    qMax(0, qMax(area.left() - anchor.right(), anchor.left() - area.right()));
            const qint64 dy =
                    qMax(0, qMax(area.top() - anchor.bottom(), anchor.top() - area.bottom()));
            const qint64 distance = dx * dx + dy * dy;
            if (nearest < 0 || distance < nearest) {
                nearest = distance;
                screen = candidate;
            }
        }
    }
    if (!screen)
        screen = shareMenu->screen();
    return screen ? screen->availableGeometry() : QRect();
}

QRect MainWindow::placeShareMenu()
{
    const QRect available = shareMenuArea();
    const QRect &anchor = shareMenuAnchor;
    const int gap = 6;

    // The room on each side of the button, inside the screen's available area: above it (where
    // the share menu would be), below it, then on its right and its left
    enum class Side { Above, Below, Right, Left };
    const auto room = [&](Side side) {
        QRect region = available;
        switch (side) {
        case Side::Above:
            region.setBottom(qMin(available.bottom(), anchor.top() - gap - 1));
            break;
        case Side::Below:
            region.setTop(qMax(available.top(), anchor.bottom() + 1 + gap));
            break;
        case Side::Right:
            region.setLeft(qMax(available.left(), anchor.right() + 1 + gap));
            break;
        case Side::Left:
            region.setRight(qMin(available.right(), anchor.left() - gap - 1));
            break;
        }
        return region.isValid() ? region : QRect();
    };
    // The menu in a region: next to the button, moved along the side into the region
    const auto placeIn = [&](const QRect &region, Side side, const QSize &size) {
        QRect rect(QPoint(), size);
        if (side == Side::Above || side == Side::Below) {
            rect.moveLeft(qBound(region.left(), anchor.left(),
                                 qMax(region.left(), region.right() + 1 - size.width())));
            if (side == Side::Above)
                rect.moveBottom(region.bottom());
            else
                rect.moveTop(region.top());
        } else {
            rect.moveBottom(qBound(qMin(region.bottom(), region.top() + size.height() - 1),
                                   anchor.bottom(), region.bottom()));
            if (side == Side::Right)
                rect.moveLeft(region.left());
            else
                rect.moveRight(region.right());
        }
        return rect;
    };

    const Side sides[] = { Side::Above, Side::Below, Side::Right, Side::Left };
    const QSize size = shareMenu->sizeHint();
    for (Side side : sides) {
        const QRect region = room(side);
        if (region.width() >= size.width() && region.height() >= size.height())
            return placeIn(region, side, size);
    }

    // Too big for every side: on the side, above or below, with more room, with as many apps as
    // fit there and their names shortened to its width. "Other..." always stays, last.
    const QRect above = room(Side::Above);
    const QRect below = room(Side::Below);
    const Side side = above.height() >= below.height() ? Side::Above : Side::Below;
    const QRect region = side == Side::Above ? above : below;
    fitShareMenu(region.size());
    return placeIn(region, side, shareMenu->sizeHint().boundedTo(region.size()));
}

void MainWindow::fitShareMenu(const QSize &room)
{
    const int appType = qMetaTypeId<OpenWith::OpenWithItem>();
    const auto lastApp = [&]() -> QAction * {
        const auto actions = shareMenu->actions();
        for (int i = actions.size() - 1; i >= 0; --i) {
            if (actions.at(i)->data().userType() == appType)
                return actions.at(i);
        }
        return nullptr;
    };
    // Separators only between things: none first, none twice, none before "Other..." without apps
    const auto tidySeparators = [&]() {
        const auto actions = shareMenu->actions();
        bool previousIsSeparator = true;
        for (int i = 0; i < actions.size(); ++i) {
            QAction *action = actions.at(i);
            const bool lastBeforeOther = i == actions.size() - 2;
            if (action->isSeparator() && (previousIsSeparator || (lastBeforeOther && !lastApp()))) {
                shareMenu->removeAction(action);
                action->deleteLater();
                continue;
            }
            previousIsSeparator = action->isSeparator();
        }
    };

    // Fewer apps, from the end, until it is low enough
    while (shareMenu->sizeHint().height() > room.height()) {
        QAction *app = lastApp();
        if (!app)
            break;
        shareMenu->removeAction(app);
        app->deleteLater();
        tidySeparators();
    }

    // Shorter names until it is narrow enough
    const int excess = shareMenu->sizeHint().width() - room.width();
    if (excess > 0) {
        const QFontMetrics metrics(shareMenu->font());
        const auto actions = shareMenu->actions();
        int widest = 0;
        for (const QAction *action : actions) {
            if (action->data().userType() == appType)
                widest = qMax(widest, metrics.horizontalAdvance(action->text()));
        }
        const int allowed = qMax(0, widest - excess);
        for (QAction *action : actions) {
            if (action->data().userType() == appType)
                action->setText(metrics.elidedText(action->text(), Qt::ElideRight, allowed));
        }
    }
}

void MainWindow::fillShareMenu()
{
    if (!shareMenu)
        return;
    const QString path = shareMenuPath;
    const auto sameApp = [](const OpenWith::OpenWithItem &a, const OpenWith::OpenWithItem &b) {
        return a.name == b.name && a.exec == b.exec && a.args == b.args;
    };

    // Filled in again while open (the lookup finished): "Other..." stays the same entry, and the
    // entry under the mouse stays selected if its app is still there
    QAction *active = shareMenu->activeAction();
    const bool activeIsApp =
            active && active->data().userType() == qMetaTypeId<OpenWith::OpenWithItem>();
    const OpenWith::OpenWithItem activeApp =
            activeIsApp ? active->data().value<OpenWith::OpenWithItem>() : OpenWith::OpenWithItem();
    QAction *otherEntry = nullptr;
    const auto oldActions = shareMenu->actions();
    for (QAction *action : oldActions) {
        if (action->data().toString() == QLatin1String("other")) {
            otherEntry = action;
            continue;
        }
        shareMenu->removeAction(action);
        action->deleteLater();
    }

    // Another app, for the file the menu is for
    if (!otherEntry) {
        const QAction *other = qvApp->getActionManager().getAction("openwithother");
        otherEntry = shareMenu->addAction(other ? other->icon() : QIcon(),
                                          other ? other->text() : QString());
        otherEntry->setData(QStringLiteral("other"));
        // The chooser for the file the menu was opened for: the photo showing, the file that
        // couldn't be opened, or the info panel's while it still names the last photo for a moment
        connect(otherEntry, &QAction::triggered, this,
                [this, path]() { OpenWith::showOpenWithDialog(this, path); });
    }

    // Before it, the apps found for this very file (as many as Open With lists), once the lookup
    // is done. Each entry keeps the app it shows and the file, so it opens what it says whatever
    // comes later.
    QAction *keepActive = active == otherEntry ? otherEntry : nullptr;
    if (QVImageCore::isSameFilePath(resolvedOpenWithPath, path)) {
        const QList<OpenWith::OpenWithItem> items =
                resolvedOpenWithItems.mid(0, qvApp->getActionManager().getOpenWithMaxLength());
        for (const OpenWith::OpenWithItem &item : items) {
            const QIcon icon =
                    item.iconName.isEmpty() ? item.icon : QIcon::fromTheme(item.iconName);
            auto *entry = new QAction(icon, item.name, shareMenu);
            entry->setData(QVariant::fromValue(item));
            connect(entry, &QAction::triggered, this,
                    [path, item]() { OpenWith::openWith(path, item); });
            shareMenu->insertAction(otherEntry, entry);
            if (item.isDefault)
                shareMenu->insertSeparator(otherEntry);
            if (activeIsApp && sameApp(item, activeApp))
                keepActive = entry;
        }
        const auto actions = shareMenu->actions();
        if (actions.size() > 1 && !actions.at(actions.size() - 2)->isSeparator())
            shareMenu->insertSeparator(otherEntry);
    }
    if (keepActive)
        shareMenu->setActiveAction(keepActive);

    // Open: placed again for its new size, on the screen and off the button
    if (shareMenu->isVisible())
        shareMenu->setGeometry(placeShareMenu());
}

void MainWindow::showToast(const QString &text, const QString &actionText,
                           std::function<void()> onAction, int msec)
{
    // Whatever deletion or turns the old note offered to undo, this one doesn't
    noteDeletion = {};
    noteRotationPath.clear();
    noteRotationGroup = 0;
    toast->showMessage(text, actionText, std::move(onAction), msec);
    layoutOverlays();
}

int MainWindow::getTitlebarOverlap() const
{
#ifdef COCOA_LOADED
    // To account for fullsizecontentview on mac
    return QVCocoaFunctions::getObscuredHeight(window()->windowHandle());
#endif

    return 0;
}

QString MainWindow::getActionFilePath() const
{
    const auto &fileDetails = getCurrentFileDetails();
    if (fileDetails.errorData.hasError && !fileDetails.errorData.sourceFilePath.isEmpty())
        return fileDetails.errorData.sourceFilePath;
    return fileDetails.fileInfo.absoluteFilePath();
}

QColor MainWindow::getBackgroundColor() const
{
    return customBackgroundColor.isValid() ? customBackgroundColor : BomTheme::palette().canvas;
}

void MainWindow::openResizeWindow()
{
    // A photo showing: not a file that couldn't be opened, nor an empty window
    const auto &details = getCurrentFileDetails();
    if (!details.isPixmapLoaded || details.errorData.hasError || resizer->isRunning()
        || isEditBusy())
        return;

    // Its turns still to be written go into its file first (spec §6.13), this window's and any
    // other's: the window reads the file as it shows, at its turned size, and the job finds the
    // file it read, not one a write replaced meanwhile. The photo as the window knows it follows
    // the write.
    BomRotationSaver::settleEverywhere(details.fileInfo.absoluteFilePath());

    // What the window knows already: nothing is read from the photo again to open it
    BomResizeWindow::Source source;
    PhotoResize::Photo &photo = source.photo;
    photo.path = details.fileInfo.absoluteFilePath();
    photo.fileName = details.fileInfo.fileName();
    photo.baseName = details.fileInfo.completeBaseName();
    photo.suffix = details.fileInfo.suffix();
    photo.format = PhotoResize::normalizedFormat(details.format);
    photo.size = details.orientationSwapsSize ? details.baseImageSize.transposed()
                                              : details.baseImageSize;
    photo.bytes = details.fileInfo.size();
    const bool vector = photo.format == "svg" || photo.format == "svgz";
    photo.resizable = !details.isMovieLoaded && !vector && !photo.size.isEmpty();
    const QPixmap &pixmap = graphicsView->getLoadedPixmap();
    if (!pixmap.isNull()) {
        source.thumbnail =
                pixmap.scaled(160, 160, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
                        .toImage();
    }
    for (const auto &file : details.folderFileInfoList)
        source.folder << file.absoluteFilePath;

    auto *window = new BomResizeWindow(this, source, resizer);
    // And so for the folder's photos before they are read, and for the job's before it starts
    window->setSettle([](const QStringList &paths) {
        QStringList changed;
        for (const QString &path : paths) {
            if (BomRotationSaver::isBusyAnywhere(path))
                changed << path;
            BomRotationSaver::settleEverywhere(path);
        }
        return changed;
    });
    openEditSheet(window);
}

bool MainWindow::isEditBusy() const
{
    if (resizer->isUndoing())
        return true;
    const auto sheets = findChildren<BomEdit::Window *>(QString(), Qt::FindDirectChildrenOnly);
    for (const BomEdit::Window *sheet : sheets) {
        if (sheet->isVisible())
            return true;
    }
    return false;
}

void MainWindow::openEditSheet(BomEdit::Window *sheet)
{
    // Closed, it is hidden by now (and deleted later)
    connect(sheet, &QDialog::finished, this, &MainWindow::disableActions);
    sheet->open();
    disableActions();
}

void MainWindow::undoResize(quint64 id)
{
    if (!resizer->canUndo(id))
        return;
    // Turns still to be written for its photos go into them first, in every window: Undo finds
    // each file as the turns leave it, not changing under it
    const QStringList paths = resizer->undoPaths(id);
    for (const QString &path : paths)
        BomRotationSaver::settleEverywhere(path);
    resizer->undo(id);
    disableActions();
}

void MainWindow::resizeFinished(const BomResizer::Result &result)
{
    // The originals replaced aren't at their names any more: nothing of their turns is written
    // there, and their turns' Undo is over (their writes were settled before the job)
    for (const QString &source : result.replacedSources)
        rotationSaver->forget(source);

    // Nothing done: the Resize window, still open, says why
    if (result.done() == 0 && !result.undoable)
        return;

    // A photo replaced while it shows: the smaller one now, under its new name if it has one
    const QString shown = getCurrentFileDetails().fileInfo.absoluteFilePath();
    const int replaced = static_cast<int>(result.replacedSources.indexOf(shown));
    if (!shown.isEmpty() && replaced >= 0) {
        const QString output = result.replacedOutputs.value(replaced);
        if (output == shown)
            graphicsView->reloadFile();
        else
            openFile(output);
    }

    // Copies saved beside the photos: in the folder's list and the bar's count at once
    graphicsView->refreshFolder();
    updateBarPosition();
    disableActions();

    const quint64 id = result.id;
    showToast(BomResizer::doneText(result), result.undoable ? undoText() : QString(),
              [this, id]() { undoResize(id); });

    // What it couldn't do, or else to know: said once the Resize window has closed
    if (!result.failures.isEmpty() || !result.notes.isEmpty() || !result.recovery.isEmpty())
        QTimer::singleShot(0, this, [this, result]() { BomResizer::showFailures(result, this); });
}

void MainWindow::resizeUndone(const BomResizer::UndoResult &result)
{
    // A copy showing is gone: its photo instead. A smaller photo showing gave way to its original.
    const QString shown = getCurrentFileDetails().fileInfo.absoluteFilePath();
    if (!shown.isEmpty()) {
        const int copy = static_cast<int>(result.removedCopies.indexOf(shown));
        const int output = static_cast<int>(result.removedOutputs.indexOf(shown));
        if (copy >= 0) {
            openFile(result.copySources.value(copy));
        } else if (output >= 0) {
            const QString source = result.restoredSources.value(output);
            if (source == shown)
                graphicsView->reloadFile();
            else
                openFile(source);
        }
    }
    // Copies removed: out of the folder's list and the bar's count at once
    graphicsView->refreshFolder();
    updateBarPosition();
    // The window's actions are back, the Undo over
    disableActions();
    if (result.left > 0) {
        // What is left can be tried again (an original whose name is taken now, say), and where
        // each such original is
        const quint64 retry = result.retryId;
        showToast(BomResizer::undoLeftText(result),
                  retry != 0 ? BomResizer::tryAgainText() : QString(),
                  [this, retry]() { undoResize(retry); });
        BomResizer::showUndoFailures(result, this);
    }
}
