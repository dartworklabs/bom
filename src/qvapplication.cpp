#include "qvapplication.h"
#include "bomtheme.h"
#include "bomupdatenotice.h"
#include "qvoptionsdialog.h"
#include "qvcocoafunctions.h"
#include "updatechecker.h"
#include "imageformats.h"

#include <QFileOpenEvent>
#include <QSettings>
#include <QTimer>
#include <QFileDialog>
#include <QFontDatabase>
#include <QTranslator>

#ifdef Q_OS_MACOS
namespace {

// Qt titles the settings item of the macOS application menu with its own "Preferences...",
// whatever the action says, and only Qt's translations (which the app doesn't ship) translate it.
// This answers with the settings action's words instead: "Settings…" from macOS 13 ("Preferences…"
// before), in the app's language.
class AppMenuTranslator : public QTranslator
{
public:
    AppMenuTranslator(const QString &settingsTitle, QObject *parent)
        : QTranslator(parent), settingsTitle(settingsTitle)
    {
    }

    bool isEmpty() const override { return false; }

    QString translate(const char *context, const char *sourceText, const char *disambiguation,
                      int n) const override
    {
        Q_UNUSED(disambiguation)
        Q_UNUSED(n)
        // Qt asks for QMenuBar's translation first, then MAC_APPLICATION_MENU's
        if (qstrcmp(sourceText, "Preferences...") == 0
            && (qstrcmp(context, "MAC_APPLICATION_MENU") == 0 || qstrcmp(context, "QMenuBar") == 0))
            return settingsTitle;
        return QString();
    }

private:
    QString settingsTitle;
};

// A menu item's words as macOS shows them: without the mnemonic ("Setting&s...", "설정(&S)...")
// and with an ellipsis character
QString menuTitle(QString text)
{
    text.remove(QRegularExpression(QStringLiteral("\\s*\\(&[^&]\\)")));
    text.replace(QRegularExpression(QStringLiteral("&(.)")), QStringLiteral("\\1"));
    text.replace(QLatin1String("..."), QString(QChar(0x2026)));
    return text;
}

} // namespace
#endif

QVApplication::QVApplication(int &argc, char **argv) : QApplication(argc, argv)
{
    setDesktopFileName("com.dartworklabs.Bom.desktop");

    // Connections
    connect(&actionManager, &ActionManager::recentsMenuUpdated, this,
            &QVApplication::recentsMenuUpdated);

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    connect(&updateChecker, &UpdateChecker::checkedUpdates, this, &QVApplication::checkedUpdates);
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

    // Add fallback fromTheme icon search on linux with qt >5.11
#if defined Q_OS_UNIX && !defined Q_OS_MACOS && QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
    QIcon::setFallbackSearchPaths(QIcon::fallbackSearchPaths() << "/usr/share/pixmaps");
#endif

    defineFilterLists();

    // No Qt icons in macOS menus, which get SF Symbols natively instead (recent files keep theirs);
    // Windows and Linux show Bom's line icons
#ifdef Q_OS_MACOS
    setAttribute(Qt::AA_DontShowIconsInMenus);
#endif
    // Adwaita's styles show no icons in menus, GNOME's own convention, so Bom's glyphs stay out of
    // them there too
    if (style()->objectName() == "adwaita-dark" || style()->objectName() == "adwaita")
        setAttribute(Qt::AA_DontShowIconsInMenus);

    // Setup macOS dock menu
    dockMenu = new QMenu();
    connect(dockMenu, &QMenu::triggered, this,
            [](QAction *triggeredAction) { ActionManager::actionTriggered(triggeredAction); });

    actionManager.loadRecentsList();

#ifdef Q_OS_MACOS
    actionManager.addCloneOfAction(dockMenu, "newwindow");
    actionManager.addCloneOfAction(dockMenu, "open");
    dockMenu->setAsDockMenu();
#endif

#ifdef Q_OS_MACOS
    // Before the menu bar exists, so its application menu reads the settings item's words from here
    if (QAction *settingsAction = actionManager.getAction("options"))
        installTranslator(new AppMenuTranslator(menuTitle(settingsAction->text()), this));
#endif

    // Build menu bar. The first one is made while Qt's plugin paths are empty on macOS (see
    // ActionManager::buildMenuBar), so it comes before the update check starts using plugins.
    menuBar = actionManager.buildMenuBar();
    connect(menuBar, &QMenuBar::triggered, this,
            [](QAction *triggeredAction) { ActionManager::actionTriggered(triggeredAction); });

    // Check for updates (at most every few hours, see UpdateChecker). Not in builds of the tests:
    // their settings start empty, where notifications are on, and no test may go online.
    // TODO: move this to after first window show event
#ifndef QV_BUILDING_TESTS
    if (getSettingsManager().getBool("updatenotifications")) {
        checkUpdates(true);
    }
#endif

    // Set mac-specific application settings
#ifdef COCOA_LOADED
    QVCocoaFunctions::setUserDefaults();
    // Light, dark or the system's appearance for every window, titlebar and dialog
    QVCocoaFunctions::setAppAppearance(
            settingsManager.getInt(SettingsManager::Setting::Appearance));
    connect(&settingsManager, &SettingsManager::settingsUpdated, this, [this]() {
        QVCocoaFunctions::setAppAppearance(
                settingsManager.getInt(SettingsManager::Setting::Appearance));
    });
#endif
#ifdef Q_OS_MACOS
    setQuitOnLastWindowClosed(getSettingsManager().getBool("quitonlastwindow"));
#endif

    hideIncompatibleActions();
}

QVApplication::~QVApplication()
{
    dockMenu->deleteLater();
    menuBar->deleteLater();
}

bool QVApplication::event(QEvent *event)
{
    if (event->type() == QEvent::FileOpen) {
        auto *openEvent = static_cast<QFileOpenEvent *>(event);
        openFile(getMainWindow(true), openEvent->file());
    } else if (event->type() == QEvent::ApplicationStateChange) {
        auto *stateEvent = static_cast<QApplicationStateChangeEvent *>(event);
        if (stateEvent->applicationState() == Qt::ApplicationActive)
            settingsManager.loadSettings();
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Without a colour scheme from the platform, the theme follows the palette
    if (event->type() == QEvent::ApplicationPaletteChange)
        BomTheme::notifier()->recheck();
#endif
    return QApplication::event(event);
}

void QVApplication::openFile(MainWindow *window, const QString &file, bool resize)
{
    window->setJustLaunchedWithImage(resize);
    window->openFile(file);
}

void QVApplication::openFile(const QString &file, bool resize)
{
    auto *window = qvApp->getMainWindow(true);

    QVApplication::openFile(window, file, resize);
}

void QVApplication::pickFile(MainWindow *parent)
{
    QSettings settings;
    settings.beginGroup("recents");

    auto *fileDialog = new QFileDialog(parent, tr("Open..."));
    fileDialog->setDirectory(settings.value("lastFileDialogDir", QDir::homePath()).toString());
    fileDialog->setFileMode(QFileDialog::ExistingFiles);
    fileDialog->setNameFilters(qvApp->getNameFilterList());
    if (parent)
        fileDialog->setWindowModality(Qt::WindowModal);

    connect(fileDialog, &QFileDialog::filesSelected, fileDialog,
            [parent](const QStringList &selected) {
                bool isFirstLoop = true;
                for (const auto &file : selected) {
                    if (isFirstLoop && parent)
                        parent->openFile(file);
                    else
                        QVApplication::openFile(file);

                    isFirstLoop = false;
                }

                // Set lastFileDialogDir
                QSettings settings;
                settings.beginGroup("recents");
                settings.setValue("lastFileDialogDir", QFileInfo(selected.constFirst()).path());
            });
    fileDialog->show();
}

MainWindow *QVApplication::newWindow()
{
    auto *w = new MainWindow();
    w->show();
    w->raise();

    return w;
}

MainWindow *QVApplication::getMainWindow(bool shouldBeEmpty)
{
    // Attempt to use from list of last active windows
    for (const auto &window : qAsConst(lastActiveWindows)) {
        if (!window)
            continue;

        if (shouldBeEmpty) {
            // File info is set if an image load is requested, but not loaded
            if (!window->getCurrentFileDetails().isLoadRequested) {
                return window;
            }
        } else {
            return window;
        }
    }

    // If none of those are valid, scan the list for any existing MainWindow
    const auto topLevelWidgets = QApplication::topLevelWidgets();
    for (const auto &widget : topLevelWidgets) {
        if (auto *window = qobject_cast<MainWindow *>(widget)) {
            if (shouldBeEmpty) {
                if (!window->getCurrentFileDetails().isLoadRequested) {
                    return window;
                }
            } else {
                return window;
            }
        }
    }

    // If there are no valid ones, make a new one.
    auto *window = newWindow();
    return window;
}

void QVApplication::checkUpdates(bool isStartupCheck)
{
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    updateChecker.check(isStartupCheck);
#endif // QV_DISABLE_ONLINE_VERSION_CHECK
}

void QVApplication::checkedUpdates()
{
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    // What the check found shows quietly, never in a dialog (spec §6.14): in the About window's
    // version line, and a newer release in the empty windows. A failed check says nothing new.
    if (aboutDialog)
        aboutDialog->setUpdateState(updateChecker.getState(), updateChecker.getLatestVersion());
    if (updateChecker.getState() == UpdateChecker::State::Checked)
        UpdateNotice::instance()->setLatestVersion(updateChecker.getLatestVersion());
#endif // QV_DISABLE_ONLINE_VERSION_CHECK
}

void QVApplication::recentsMenuUpdated()
{
#ifdef COCOA_LOADED
    QStringList recentsPathList;
    for (const auto &recent : actionManager.getRecentsList()) {
        recentsPathList << recent.filePath;
    }
    QVCocoaFunctions::setDockRecents(recentsPathList);
#endif
}

void QVApplication::addToLastActiveWindows(MainWindow *window)
{
    if (!window)
        return;

    if (!lastActiveWindows.isEmpty() && window == lastActiveWindows.first())
        return;

    lastActiveWindows.prepend(window);

    if (lastActiveWindows.length() > 5)
        lastActiveWindows.removeLast();
}

void QVApplication::deleteFromLastActiveWindows(MainWindow *window)
{
    if (!window)
        return;

    lastActiveWindows.removeAll(window);
}

void QVApplication::openSettingsWindow(QWidget *parent)
{
#ifdef Q_OS_MACOS
    // On macOS, the window should not be dependent on any window
    parent = nullptr;
#endif

    if (!settingsWindow)
        settingsWindow = new BomSettingsWindow(parent);

    settingsWindow->show();
    settingsWindow->raise();
    settingsWindow->activateWindow();
}

void QVApplication::openOptionsDialog(QWidget *parent)
{
#ifdef Q_OS_MACOS
    // On macOS, the dialog should not be dependent on any window
    parent = nullptr;
#endif

    if (optionsDialog) {
        optionsDialog->raise();
        optionsDialog->activateWindow();
        return;
    }

    optionsDialog = new QVOptionsDialog(parent);
    optionsDialog->show();
}

void QVApplication::openAboutDialog(QWidget *parent)
{
#ifdef Q_OS_MACOS
    // On macOS, the dialog should not be dependent on any window
    parent = nullptr;
#endif

    if (aboutDialog) {
        aboutDialog->raise();
        aboutDialog->activateWindow();
        return;
    }

    aboutDialog = new QVAboutDialog(parent);
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    // The window shows what the last check found, at once. Unless a check this run answered, it
    // asks again now: when none has answered yet, when the last one failed, and when what it
    // shows was kept from an earlier launch. A failure stays shown until a check succeeds.
    aboutDialog->setUpdateState(updateChecker.getState(), updateChecker.getLatestVersion());
    if (updateChecker.getState() != UpdateChecker::State::Checked
        || updateChecker.isFromEarlierLaunch())
        checkUpdates(false);
#endif // QV_DISABLE_ONLINE_VERSION_CHECK
    aboutDialog->show();
}

void QVApplication::hideIncompatibleActions()
{
    // Deletion actions
#if (QT_VERSION < QT_VERSION_CHECK(5, 15, 0))
    auto hideDeleteActions = [this] {
        getActionManager().hideAllInstancesOfAction("delete");
        getActionManager().hideAllInstancesOfAction("undo");

        getShortcutManager().setShortcutsHidden({ "delete", "undo" });
    };
#  if defined Q_OS_UNIX && !defined Q_OS_MACOS
    QProcess *testGio = new QProcess(this);
    testGio->start("gio", QStringList());
    connect(testGio, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            [hideDeleteActions, testGio, this]() {
                if (testGio->error() == QProcess::FailedToStart) {
                    qInfo() << "No backup gio trash backend found";
                    hideDeleteActions();
                } else {
                    qInfo() << "Using backup gio trash backend";
                }
            });
#  elif defined Q_OS_WIN || (defined Q_OS_MACOS && !COCOA_LOADED)
    qInfo() << "Qt version too old for trash feature";
    hideDeleteActions();
#  endif
#endif
}

void QVApplication::defineFilterLists()
{
    // From the plugins' metadata: asking QImageReader would load every image format plugin
    const QStringList suffixes = ImageFormats::readableSuffixes();

    auto filterString = tr("Supported Images") + " (";
    fileExtensionList.reserve(suffixes.size());

    const auto addExtension = [&](const QString &extension) {
        // Once each: a plugin may list an extension added below for another one
        if (fileExtensionList.contains(extension))
            return;
        filterString += "*" + extension + " ";
        fileExtensionList << extension;
    };

    // Build the filterlist, filterstring, and filterregexplist in one loop
    for (const auto &suffix : suffixes) {
        const auto fileExtension = "." + suffix;
        // Qt 5.15 seems to have added pdf support for QImageReader but it is super broken in Bom
        if (fileExtension == ".pdf")
            continue;

        addExtension(fileExtension);

        // Register additional file extensions that decoders support but don't advertise
        if (fileExtension == ".jpg") {
            addExtension(".jpe");
            addExtension(".jfi");
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
            addExtension(".jfif");
#endif
        } else if (fileExtension == ".heic") {
            addExtension(".heics");
        } else if (fileExtension == ".heif") {
            addExtension(".heifs");
            addExtension(".hif");
        }
    }
    filterString.chop(1);
    filterString += ")";

    // Build mime type list
    const QStringList mimeTypes = ImageFormats::readableMimeTypes();
    mimeTypeNameList.reserve(mimeTypes.size());
    for (const QString &mime : mimeTypes) {
        // Qt 5.15 seems to have added pdf support for QImageReader but it is super broken in Bom
        if (mime == "application/pdf")
            continue;

        mimeTypeNameList << mime;
    }

    // Build name filter list for file dialogs
    nameFilterList << filterString;
    nameFilterList << tr("All Files") + " (*)";
}

void QVApplication::ensureFontLoaded(const QString &path)
{
    if (loadedFontPaths.contains(path))
        return;

    QFontDatabase::addApplicationFont(path);
    loadedFontPaths.insert(path);
}

QIcon QVApplication::iconFromFont(const QString &fontFamily, const QChar &codePoint,
                                  const int pixelSize, const qreal pixelRatio)
{
    const int scaledPixelSize = qRound(pixelSize * pixelRatio);

    QFont font(fontFamily);
    font.setPixelSize(pixelSize);

    QPixmap pixmap(scaledPixelSize, scaledPixelSize);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(pixelRatio);

    QPainter painter(&pixmap);
    painter.setFont(font);
    painter.setPen(QApplication::palette().color(QPalette::WindowText));
    painter.drawText(pixmap.rect(), codePoint);

    return QIcon(pixmap);
}

qreal QVApplication::getPerceivedBrightness(const QColor &color)
{
    return (color.red() * 0.299 + color.green() * 0.587 + color.blue() * 0.114) / 255.0;
}
