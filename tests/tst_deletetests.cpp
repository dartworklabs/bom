#include <QtTest>

#include "bomcontrolbar.h"
#include "bomtheme.h"
#include "bomtoast.h"
#include "mainwindow.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QDir>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTranslator>

#include <type_traits>

using Button = BomControlBar::Button;

namespace {

// The Trash as the tests make it: a folder of their own that files move into, or a location
// without one (a Synology Drive folder, say), where nothing moves. Every request is recorded. Files
// get a name of their own there, or (KeepName) keep theirs, so that once the Trash lets one go
// another file of that name takes its path. Elsewhere moves the file but answers with a place where
// nothing is, as a Trash whose item can't be looked at.
struct FakeTrash
{
    enum class Mode { Move, KeepName, Elsewhere, Unsupported };

    QString folder;
    Mode mode = Mode::Move;
    // The files asked to go, and where those that went went
    QStringList asked;
    QStringList moved;
    int count = 0;

    QVCocoaFunctions::TrashResult operator()(const QString &path)
    {
        asked.append(path);
        QVCocoaFunctions::TrashResult result;
        if (mode == Mode::Unsupported) {
            result.trashUnsupported = true;
            result.errorDescription = QStringLiteral("The operation couldn't be completed.");
            return result;
        }
        // A name of its own each time, as a Trash gives a second file of the same name
        const QString name = mode == Mode::KeepName
                ? QFileInfo(path).fileName()
                : QStringLiteral("%1-%2").arg(++count).arg(QFileInfo(path).fileName());
        const QString target = QDir(folder).filePath(name);
        result.success = QFile::rename(path, target);
        if (result.success) {
            result.pathInTrash =
                    mode == Mode::Elsewhere ? target + QStringLiteral(".unseen") : target;
            moved.append(target);
        }
        return result;
    }
};

} // namespace

// Deleting (spec §6.8): to the Trash without asking (unless the user wants to be asked), then
// "Moved to Trash · Undo" for 4 seconds, whose Undo puts the photo back and shows it; a location
// without a Trash still asks to delete at once, with no note. Nothing here reaches the real Trash.
class DeleteTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void askDeleteDefaultsOnlyForMissingKey();
    void deletesWithoutAsking();
    void asksWhenTheUserWantsTo();
    void noteSitsOverThePhotoForFourSeconds();
    void undoRestoresAndShows();
    void undoLastPhotoOfFolder();
    void rapidDeletes();
    void menuUndoMatchesTheNote();
    void menuUndoOwnsWhatItRestores();
    void otherFileAtTheTrashPathStays();
    void goneFromTheTrashSaysSo();
    void unknownItemHasNoUndo();
    void gioTrashItemIdentity();
    void windowsTrashItemIdentity();
    void everyWayToDeleteIsTheSame();
    void photoThatCantOpenGoesTheSameWay();
    void folderWithoutTrashAsksAndHasNoNote();
    void permanentDeleteHasNoNote();
    void testsNeverReachTheRealTrash();
    void notesNameTheTrashAsTheSystemDoes();
    void koreanWords();
    void renderPreviews();

private:
    static void setOption(const QString &key, const QVariant &value);
    static void closeWindow(MainWindow *window);
    // A shown window with the bar's waits out of the way and no fades
    static MainWindow *showWindow(const QSize &size);
    static bool waitForPhoto(MainWindow *window, const QString &path);
    static bool openPhoto(MainWindow *window, const QString &path);
    static QString shownPath(MainWindow *window);
    // The window's message box showing now, if any (a question it asked earlier stays hidden in
    // the window), and the one that shows within 2 seconds
    static QMessageBox *visibleMessageBox(MainWindow *window);
    static QMessageBox *messageBox(MainWindow *window);
    static QAbstractButton *buttonWithText(QMessageBox *box, const QString &text);
    // Whether the window's Edit > Undo can be chosen
    static bool undoEnabled(MainWindow *window);
    static void triggerUndo(MainWindow *window);
    static bool loadKorean(QTranslator &translator);

    // count PNGs in a folder of their own, photo-1.png on
    QStringList makeFolder(const QString &name, int count, const QSize &size = QSize(64, 48));

    QTemporaryDir dataDir;
    FakeTrash trash;
};

void DeleteTests::setOption(const QString &key, const QVariant &value)
{
    {
        QSettings settings;
        settings.beginGroup("options");
        if (value.isValid())
            settings.setValue(key, value);
        else
            settings.remove(key);
    }
    qvApp->getSettingsManager().loadSettings();
    QCoreApplication::processEvents();
}

void DeleteTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

MainWindow *DeleteTests::showWindow(const QSize &size)
{
    auto *window = new MainWindow;
    window->resize(size);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        return nullptr;
    window->findChild<BomControlBar *>()->setTimings(10000, 10000, 0);
    window->findChild<BomToast *>()->setFadeDuration(0);
    return window;
}

QString DeleteTests::shownPath(MainWindow *window)
{
    return window->getCurrentFileDetails().fileInfo.absoluteFilePath();
}

bool DeleteTests::waitForPhoto(MainWindow *window, const QString &path)
{
    return QTest::qWaitFor(
            [&]() {
                return window->getIsPixmapLoaded()
                        && shownPath(window) == QFileInfo(path).absoluteFilePath();
            },
            5000);
}

bool DeleteTests::openPhoto(MainWindow *window, const QString &path)
{
    window->openFile(path);
    return waitForPhoto(window, path);
}

QMessageBox *DeleteTests::visibleMessageBox(MainWindow *window)
{
    const auto boxes = window->findChildren<QMessageBox *>();
    for (QMessageBox *box : boxes) {
        if (box->isVisible())
            return box;
    }
    return nullptr;
}

QMessageBox *DeleteTests::messageBox(MainWindow *window)
{
    QTest::qWaitFor([&]() { return visibleMessageBox(window) != nullptr; }, 2000);
    return visibleMessageBox(window);
}

QAbstractButton *DeleteTests::buttonWithText(QMessageBox *box, const QString &text)
{
    const auto buttons = box->buttons();
    for (QAbstractButton *button : buttons) {
        if (button->text() == text)
            return button;
    }
    return nullptr;
}

bool DeleteTests::undoEnabled(MainWindow *window)
{
    const auto clones = qvApp->getActionManager().getAllClonesOfAction("undo", window);
    return !clones.isEmpty() && clones.first()->isEnabled();
}

void DeleteTests::triggerUndo(MainWindow *window)
{
    // As the menu bar's Edit > Undo does
    const auto clones = qvApp->getActionManager().getAllClonesOfAction("undo", window);
    for (QAction *clone : clones) {
        if (window->menuBar()->findChildren<QMenu *>().contains(
                    qobject_cast<QMenu *>(clone->parent()))) {
            clone->trigger();
            return;
        }
    }
    QFAIL("No Edit > Undo in the menu bar");
}

bool DeleteTests::loadKorean(QTranslator &translator)
{
    QString catalog = qEnvironmentVariable("BOM_RENDER_QM");
#ifdef KO_CATALOG_QM
    if (catalog.isEmpty())
        catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    return !catalog.isEmpty() && translator.load(catalog);
}

QStringList DeleteTests::makeFolder(const QString &name, int count, const QSize &size)
{
    const QString folder = dataDir.filePath(name);
    QDir().mkpath(folder);
    QStringList paths;
    for (int i = 0; i < count; ++i) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(QColor::fromHsv((i * 67) % 360, 120, 210));
        const QString path = QDir(folder).filePath(QStringLiteral("photo-%1.png").arg(i + 1));
        if (!image.save(path))
            return {};
        paths.append(path);
    }
    return paths;
}

void DeleteTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());

    trash.folder = dataDir.filePath("Trash");
    QVERIFY(QDir().mkpath(trash.folder));
    MainWindow::setTrashForTests([this](const QString &path) { return trash(path); });
}

void DeleteTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    // There is no display to ask for a color space
    setOption("colorspaceconversion", 2);
    trash.mode = FakeTrash::Mode::Move;
    trash.asked.clear();
    trash.moved.clear();
}

void DeleteTests::cleanup()
{
    // Whatever a failed test left open (closing a window takes its menus, top-level too, with it)
    QList<QPointer<QWidget>> left;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets)
        left.append(widget);
    for (const QPointer<QWidget> &widget : left) {
        if (auto *window = qobject_cast<MainWindow *>(widget.data()))
            closeWindow(window);
    }
}

void DeleteTests::cleanupTestCase()
{
    MainWindow::setTrashForTests(nullptr);
}

void DeleteTests::askDeleteDefaultsOnlyForMissingKey()
{
    auto &settingsManager = qvApp->getSettingsManager();

    // No key: deleting doesn't ask
    setOption("askdelete", QVariant());
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete), false);
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete, true), false);

    // A value saved either way stays: someone who kept the question keeps it
    setOption("askdelete", true);
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete), true);
    setOption("askdelete", false);
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete), false);
}

void DeleteTests::deletesWithoutAsking()
{
    const QStringList photos = makeFolder("plain", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(!undoEnabled(window));

    // The bar's Delete, for someone who never chose: to the Trash at once
    bar->button(Button::Delete)->click();
    QCOMPARE(trash.asked, QStringList{ QFileInfo(photos.at(0)).absoluteFilePath() });
    QVERIFY(!visibleMessageBox(window));
    QVERIFY(!QFile::exists(photos.at(0)));
    QCOMPARE(trash.moved.size(), 1);
    QVERIFY(QFile::exists(trash.moved.first()));

    // The note says so and offers Undo; Edit > Undo can too
    QVERIFY(toast->isShowing());
    QCOMPARE(toast->text(), MainWindow::movedToTrashText());
    QCOMPARE(toast->actionText(), QStringLiteral("Undo"));
    QVERIFY(!toast->isHidden());
    QVERIFY(undoEnabled(window));

    // And the window goes on to the next photo, as after any delete
    QVERIFY(waitForPhoto(window, photos.at(1)));
    closeWindow(window);
}

void DeleteTests::asksWhenTheUserWantsTo()
{
    // Turned back on (Settings' "Ask before deleting"): the old question, then the note
    setOption("askdelete", true);
    const QStringList photos = makeFolder("asking", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(1)));
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();

    // No: nothing moves, no note
    bar->button(Button::Delete)->click();
    QMessageBox *question = messageBox(window);
    QVERIFY(question);
    QVERIFY2(question->text().contains(QStringLiteral("photo-2.png")),
             qPrintable(question->text()));
    QVERIFY(question->checkBox());
    QVERIFY(!question->checkBox()->isChecked());
    question->reject();
    QTRY_VERIFY(!visibleMessageBox(window));
    QVERIFY(trash.asked.isEmpty());
    QVERIFY(QFile::exists(photos.at(1)));
    QVERIFY(!toast->isShowing());

    // Yes: to the Trash, and the note follows; the question stays on
    bar->button(Button::Delete)->click();
    question = messageBox(window);
    QVERIFY(question);
    question->button(QMessageBox::Yes)->click();
    QTRY_COMPARE(trash.asked.size(), 1);
    QVERIFY(!QFile::exists(photos.at(1)));
    QVERIFY(toast->isShowing());
    QCOMPARE(toast->text(), MainWindow::movedToTrashText());
    QCOMPARE(qvApp->getSettingsManager().getBool(SettingsManager::Setting::AskDelete), true);

    closeWindow(window);
}

void DeleteTests::noteSitsOverThePhotoForFourSeconds()
{
    const QStringList photos = makeFolder("timing", 4);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    // The note's clock, stepped by hand
    qint64 now = 1000;
    toast->setClock([&now]() { return now; });
    // Only the clock moves the note's time here, so nothing of the platform's may hold it: the
    // pointer (the note can come up under the platform's cursor) and the keyboard focus (handed on
    // to the note's action when the widget that had it goes) are let go of before the clock moves,
    // with no event handled in between. Each hold is checked on its own below. (On CI's Linux the
    // note was once held past its 4 seconds by one of them.)
    const auto letGo = [toast]() {
        QAbstractButton *action = toast->actionButton();
        if (toast->underMouse() || action->hasFocus())
            qInfo("The platform held the note: pointer %d, focus %d", int(toast->underMouse()),
                  int(action->hasFocus()));
        action->clearFocus();
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(toast, &leave);
        return !action->hasFocus();
    };

    window->askDeleteFile(false);
    QVERIFY(toast->isShowing());

    // The bar hidden: the note in its place, on its middle line, centred in the photo area, 34
    // high (spec §6.1, as PR 3's host places every note)
    QVERIFY(bar->isHidden());
    QCOMPARE(toast->height(), 34);
    const QRect barRect = bar->barRect();
    QCOMPARE(toast->y(), barRect.top() + (46 - 34) / 2);
    const QRect area = graphicsView->contentRect();
    QVERIFY(qAbs(toast->x() - area.left() - (area.right() - toast->geometry().right())) <= 1);

    // The bar up: 10 above it
    bar->reveal();
    QTRY_VERIFY(bar->isRevealed());
    QCOMPARE(toast->y() + toast->height(), bar->barRect().top() - 10);

    // 4 seconds on screen, then it goes
    QVERIFY(letGo());
    now += 3999;
    toast->checkTime();
    QVERIFY(toast->isShowing());
    now += 1;
    toast->checkTime();
    QVERIFY(!toast->isShowing());

    // The pointer on it holds it past its time; leaving gives it its 4 seconds again
    QVERIFY(waitForPhoto(window, photos.at(1)));
    window->askDeleteFile(false);
    QVERIFY(toast->isShowing());
    QVERIFY(letGo());
    QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
    QCoreApplication::sendEvent(toast, &enter);
    now += 10000;
    toast->checkTime();
    QVERIFY(toast->isShowing());
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(toast, &leave);
    now += 3999;
    toast->checkTime();
    QVERIFY(toast->isShowing());
    now += 1;
    toast->checkTime();
    QVERIFY(!toast->isShowing());

    // So does the keyboard on its action (Tab reaches it); the focus going elsewhere gives it its 4
    // seconds again. The window takes the keyboard first.
    QVERIFY(waitForPhoto(window, photos.at(2)));
    window->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(window));
    window->askDeleteFile(false);
    QVERIFY(toast->isShowing());
    QVERIFY(letGo());
    toast->actionButton()->setFocus(Qt::TabFocusReason);
    QVERIFY(toast->actionButton()->hasFocus());
    now += 10000;
    toast->checkTime();
    QVERIFY(toast->isShowing());
    graphicsView->setFocus(Qt::TabFocusReason);
    QVERIFY(!toast->actionButton()->hasFocus());
    now += 3999;
    toast->checkTime();
    QVERIFY(toast->isShowing());
    now += 1;
    toast->checkTime();
    QVERIFY(!toast->isShowing());

    closeWindow(window);
}

void DeleteTests::undoRestoresAndShows()
{
    const QStringList photos = makeFolder("undo", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(1)));
    auto *toast = window->findChild<BomToast *>();

    window->askDeleteFile(false);
    QVERIFY(!QFile::exists(photos.at(1)));
    QVERIFY(waitForPhoto(window, photos.at(2)));
    QVERIFY(toast->isShowing());

    // Undo on the note: the photo is back where it was, and shows again
    toast->actionButton()->click();
    QVERIFY(QFile::exists(photos.at(1)));
    QVERIFY(!QFile::exists(trash.moved.first()));
    QVERIFY(waitForPhoto(window, photos.at(1)));
    QVERIFY(!toast->isShowing());
    // Nothing left to undo
    QVERIFY(!undoEnabled(window));
    QCOMPARE(window->findChild<BomControlBar *>()->positionText(), QStringLiteral("2 / 3"));

    closeWindow(window);
}

void DeleteTests::undoLastPhotoOfFolder()
{
    // The folder's only photo: the window goes empty, the note stays to bring it back
    const QStringList photos = makeFolder("single", 1);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *toast = window->findChild<BomToast *>();

    window->askDeleteFile(false);
    QVERIFY(!QFile::exists(photos.at(0)));
    QTRY_VERIFY(!window->getIsPixmapLoaded());
    QVERIFY(toast->isShowing());
    QVERIFY(!toast->isHidden());

    toast->actionButton()->click();
    QVERIFY(QFile::exists(photos.at(0)));
    QVERIFY(waitForPhoto(window, photos.at(0)));

    closeWindow(window);
}

void DeleteTests::rapidDeletes()
{
    const QStringList photos = makeFolder("rapid", 4);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *toast = window->findChild<BomToast *>();

    // Three in a row, each as soon as the next photo shows: one note at a time, the newest
    for (int i = 0; i < 3; ++i) {
        window->askDeleteFile(false);
        QVERIFY(toast->isShowing());
        QCOMPARE(window->findChildren<BomToast *>().size(), 1);
        QVERIFY(waitForPhoto(window, photos.at(i + 1)));
    }
    QCOMPARE(trash.moved.size(), 3);

    // The note's Undo brings back the photo it was shown for, the third, and only that one
    toast->actionButton()->click();
    QVERIFY(QFile::exists(photos.at(2)));
    QVERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(!QFile::exists(photos.at(1)));
    QVERIFY(waitForPhoto(window, photos.at(2)));

    // The older ones stay on Edit > Undo, newest first, as before
    QVERIFY(undoEnabled(window));
    triggerUndo(window);
    QVERIFY(QFile::exists(photos.at(1)));
    QVERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(waitForPhoto(window, photos.at(1)));
    triggerUndo(window);
    QVERIFY(QFile::exists(photos.at(0)));
    QVERIFY(waitForPhoto(window, photos.at(0)));
    QVERIFY(!undoEnabled(window));

    closeWindow(window);
}

void DeleteTests::menuUndoMatchesTheNote()
{
    const QStringList photos = makeFolder("menuundo", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *toast = window->findChild<BomToast *>();

    window->askDeleteFile(false);
    QVERIFY(waitForPhoto(window, photos.at(1)));
    window->askDeleteFile(false);
    QVERIFY(waitForPhoto(window, photos.at(2)));
    QVERIFY(toast->isShowing());
    const MainWindow::DeletedPaths noted = window->getDeletedFiles().top();
    QCOMPARE(noted.pathInTrash, trash.moved.at(1));

    // Edit > Undo while the note shows: the same photo comes back, and the note goes with
    // nothing left to do
    triggerUndo(window);
    QVERIFY(QFile::exists(photos.at(1)));
    QVERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(!toast->isShowing());
    QVERIFY(waitForPhoto(window, photos.at(1)));

    // That deletion undone, asking again does nothing (the first photo stays in the Trash, and
    // no note says anything)
    window->undoDeletion(noted);
    QVERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(undoEnabled(window));
    QVERIFY(!toast->isShowing());

    // Another note, not a deletion's, replaces a deletion's: Edit > Undo then puts that deletion
    // back and leaves the other note alone
    window->askDeleteFile(false);
    QVERIFY(waitForPhoto(window, photos.at(2)));
    QVERIFY(toast->isShowing());
    window->showToast(QStringLiteral("Rotated"), QStringLiteral("Undo"), {}, 0);
    triggerUndo(window);
    QVERIFY(QFile::exists(photos.at(1)));
    QVERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Rotated"));
    // And the oldest after it
    triggerUndo(window);
    QVERIFY(QFile::exists(photos.at(0)));
    QVERIFY(toast->isShowing());

    closeWindow(window);
}

void DeleteTests::menuUndoOwnsWhatItRestores()
{
    // Undoing takes the entry off the stack before it opens the photo again, so the restore works
    // on a copy of its own, never on the stack's (a reference there would be read after it is gone)
    static_assert(std::is_same<decltype(&MainWindow::undoDeletion),
                               void (MainWindow::*)(MainWindow::DeletedPaths)>::value,
                  "undoDeletion must take its own copy of the entry");

    const QStringList photos = makeFolder("owned", 4);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    for (int i = 0; i < 3; ++i) {
        window->askDeleteFile(false);
        QVERIFY(waitForPhoto(window, photos.at(i + 1)));
    }
    QCOMPARE(window->getDeletedFiles().size(), 3);

    // Each Edit > Undo: the newest entry's photo is back where it was, shows, and the entry is gone
    for (int i = 2; i >= 0; --i) {
        const MainWindow::DeletedPaths newest = window->getDeletedFiles().top();
        QCOMPARE(newest.previousPath, QFileInfo(photos.at(i)).absoluteFilePath());
        QVERIFY(!newest.identity.isEmpty());
        triggerUndo(window);
        QVERIFY(QFile::exists(photos.at(i)));
        QVERIFY(!QFile::exists(newest.pathInTrash));
        QCOMPARE(window->getDeletedFiles().size(), i);
        QVERIFY(!window->getDeletedFiles().contains(newest));
        QVERIFY(waitForPhoto(window, photos.at(i)));
    }
    QVERIFY(!undoEnabled(window));

    closeWindow(window);
}

void DeleteTests::otherFileAtTheTrashPathStays()
{
    // Folder A's photo.png goes to the Trash; the Trash is emptied; folder B's photo.png, deleted
    // in another window, lands at the same Trash path. A's Undo must not bring B's file into A,
    // even though B's has the same name, size and modification time: only which file it is differs.
    trash.mode = FakeTrash::Mode::KeepName;
    const QString folderA = dataDir.filePath("same-name-a");
    const QString folderB = dataDir.filePath("same-name-b");
    QVERIFY(QDir().mkpath(folderA));
    QVERIFY(QDir().mkpath(folderB));
    const auto makePhoto = [](const QString &path, const QSize &size, const QColor &color) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(color);
        return image.save(path);
    };
    const QString photoA = QDir(folderA).filePath("photo.png");
    const QString photoB = QDir(folderB).filePath("photo.png");
    QVERIFY(makePhoto(photoA, QSize(64, 48), Qt::darkCyan));
    QVERIFY(makePhoto(QDir(folderA).filePath("zzz.png"), QSize(64, 48), Qt::gray));
    QVERIFY(QFile::copy(photoA, photoB));
    QVERIFY(makePhoto(QDir(folderB).filePath("zzz.png"), QSize(64, 48), Qt::gray));
    const QDateTime sameTime = QDateTime::currentDateTimeUtc().addSecs(-3600);
    for (const QString &path : { photoA, photoB }) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(sameTime, QFileDevice::FileModificationTime));
    }
    QCOMPARE(QFileInfo(photoA).size(), QFileInfo(photoB).size());
    QCOMPARE(QFileInfo(photoA).lastModified(), QFileInfo(photoB).lastModified());
    const QString trashPath = QDir(trash.folder).filePath("photo.png");

    MainWindow *windowA = showWindow(QSize(780, 560));
    QVERIFY(windowA);
    QVERIFY(openPhoto(windowA, photoA));
    auto *toastA = windowA->findChild<BomToast *>();
    windowA->askDeleteFile(false);
    QCOMPARE(trash.moved.last(), trashPath);
    QVERIFY(toastA->isShowing());

    // The Trash emptied, then B's photo in the same place
    QVERIFY(QFile::remove(trashPath));
    MainWindow *windowB = showWindow(QSize(780, 560));
    QVERIFY(windowB);
    QVERIFY(openPhoto(windowB, photoB));
    windowB->askDeleteFile(false);
    QCOMPARE(trash.moved.last(), trashPath);
    QVERIFY(!QFile::exists(photoB));

    // A's note: nothing moves, and it says it couldn't find the photo
    QVERIFY(toastA->isShowing());
    toastA->actionButton()->click();
    QVERIFY(!QFile::exists(photoA));
    QVERIFY(QFile::exists(trashPath));
    QVERIFY(toastA->isShowing());
    QCOMPARE(toastA->text(), MainWindow::notInTrashText());
    QVERIFY(toastA->actionText().isEmpty());
    QVERIFY(!visibleMessageBox(windowA));
    // That deletion can't come back, so A has nothing left to undo
    QVERIFY(!undoEnabled(windowA));
    QVERIFY(windowA->getDeletedFiles().isEmpty());

    // B's own Undo still puts B's photo back, in B
    triggerUndo(windowB);
    QVERIFY(QFile::exists(photoB));
    QVERIFY(!QFile::exists(trashPath));
    QVERIFY(waitForPhoto(windowB, photoB));

    closeWindow(windowB);
    closeWindow(windowA);
}

void DeleteTests::goneFromTheTrashSaysSo()
{
    // Emptied from the Trash meanwhile: Edit > Undo says so on a note, moves nothing, and goes on
    // to the older deletion next time
    const QStringList photos = makeFolder("emptied", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *toast = window->findChild<BomToast *>();
    window->askDeleteFile(false);
    QVERIFY(waitForPhoto(window, photos.at(1)));
    window->askDeleteFile(false);
    QVERIFY(waitForPhoto(window, photos.at(2)));
    QVERIFY(QFile::remove(trash.moved.at(1)));

    triggerUndo(window);
    QVERIFY(!QFile::exists(photos.at(1)));
    QVERIFY(toast->isShowing());
    QCOMPARE(toast->text(), MainWindow::notInTrashText());
    QVERIFY(!visibleMessageBox(window));
    QCOMPARE(window->getDeletedFiles().size(), 1);

    triggerUndo(window);
    QVERIFY(QFile::exists(photos.at(0)));
    QVERIFY(waitForPhoto(window, photos.at(0)));

    closeWindow(window);
}

void DeleteTests::unknownItemHasNoUndo()
{
    // Moved, but which item it is in the Trash can't be told: no Undo that could bring back
    // another file, just "Moved to Trash"
    trash.mode = FakeTrash::Mode::Elsewhere;
    const QStringList photos = makeFolder("unseen", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *toast = window->findChild<BomToast *>();
    window->askDeleteFile(false);
    QVERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(toast->isShowing());
    QCOMPARE(toast->text(), MainWindow::movedToTrashText());
    QVERIFY(toast->actionText().isEmpty());
    QVERIFY(toast->actionButton()->isHidden());
    QVERIFY(window->getDeletedFiles().isEmpty());
    QVERIFY(!undoEnabled(window));
    QVERIFY(waitForPhoto(window, photos.at(1)));

    closeWindow(window);
}

void DeleteTests::windowsTrashItemIdentity()
{
    // On Windows a Trash item's identity is the image core's reading of it (QVImageCore::
    // getFileVersion): stand-ins for what it reads there. The volume's serial number and the
    // 128-bit file ID from GetFileInformationByHandleEx(FileIdInfo), the size and the last write
    // time (FILETIME).
    QVImageCore::FileVersion item;
    item.device = 0x1234ABCD5678EF01ULL;
    item.inode = 0x0000000000000042ULL;
    item.inodeHigh = 0x0000000000000007ULL;
    item.size = 1234;
    item.modified = 133000000000000000LL;
    const QString identity = MainWindow::identityFromFileVersion(item);
    QVERIFY(!identity.isEmpty());
    QCOMPARE(MainWindow::identityFromFileVersion(item), identity);

    // ReFS: another file whose 64-bit index (the ID's low half) is the same, with the same size and
    // time, differs in the ID's high half, and is told apart
    QVImageCore::FileVersion sameLowHalf = item;
    sameLowHalf.inodeHigh = 0x0000000000000008ULL;
    QVERIFY(MainWindow::identityFromFileVersion(sameLowHalf) != identity);

    // Each other part counts too: the volume, the size, the time
    for (int part = 0; part < 3; ++part) {
        QVImageCore::FileVersion other = item;
        if (part == 0)
            other.device += 1;
        else if (part == 1)
            other.size += 1;
        else
            other.modified += 1;
        QVERIFY(MainWindow::identityFromFileVersion(other) != identity);
    }

    // Where the system has no FileIdInfo (before Windows 8): the 64-bit index alone, still an
    // identity
    QVImageCore::FileVersion indexOnly = item;
    indexOnly.inodeHigh = 0;
    QVERIFY(!MainWindow::identityFromFileVersion(indexOnly).isEmpty());

    // Nothing there (or a folder), or changed while read: no identity, so no Undo
    QVERIFY(MainWindow::identityFromFileVersion(QVImageCore::FileVersion()).isEmpty());
    QVERIFY(MainWindow::identityFromFileVersion(QVImageCore::FileVersion::changedWhileReading())
                    .isEmpty());

    // The reader itself, on this system: a file has an identity, a missing one none
    const QString photo = makeFolder("version", 1).value(0);
    QVERIFY(!MainWindow::identityFromFileVersion(QVImageCore::getFileVersion(photo)).isEmpty());
    QVERIFY(MainWindow::identityFromFileVersion(
                    QVImageCore::getFileVersion(photo + QStringLiteral(".missing")))
                    .isEmpty());
}

void DeleteTests::gioTrashItemIdentity()
{
    // What "gio info -a standard::size,time::modified,time::modified-usec,unix::device,unix::inode
    // trash:///photo.png" prints (Linux with a Qt older than 5.15 deletes through gio)
    const QString listing =
            QStringLiteral("uri: trash:///photo.png\n"
                           "local path: /home/u/.local/share/Trash/files/photo.png\n"
                           "attributes:\n"
                           "  standard::size: 1234\n"
                           "  time::modified: 1700000000\n"
                           "  time::modified-usec: 250\n"
                           "  unix::device: 2049\n"
                           "  unix::inode: 777\n");
    QCOMPARE(MainWindow::identityFromGioInfo(listing),
             QStringLiteral("2049:777:1234:1700000000.250"));

    // Another file of the same name, size and time at that place: told apart by its inode
    QString other = listing;
    other.replace(QStringLiteral("unix::inode: 777"), QStringLiteral("unix::inode: 778"));
    QVERIFY(MainWindow::identityFromGioInfo(other) != MainWindow::identityFromGioInfo(listing));

    // A backend without device and inode: size and time (the name is the item asked about)
    QString bare = listing;
    bare.remove(QStringLiteral("  unix::device: 2049\n"));
    bare.remove(QStringLiteral("  unix::inode: 777\n"));
    QCOMPARE(MainWindow::identityFromGioInfo(bare), QStringLiteral("1234:1700000000.250"));

    // Nothing to go by (gone, or not a listing): no identity, so no Undo and no restore
    QString sizeless = listing;
    sizeless.remove(QStringLiteral("  standard::size: 1234\n"));
    QVERIFY(MainWindow::identityFromGioInfo(sizeless).isEmpty());
    QVERIFY(MainWindow::identityFromGioInfo(QString()).isEmpty());
}

void DeleteTests::photoThatCantOpenGoesTheSameWay()
{
    // A file the can't-open view is about (spec §6.11) is deleted like a photo: the file actions
    // act on (getActionFilePath), no question, to the Trash, the note; Undo brings it back to its
    // view
    const QStringList photos = makeFolder("cantopen", 3);
    {
        QFile file(photos.at(1));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("Not a picture, just words.\n");
    }
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    window->openFile(photos.at(1));
    QTRY_VERIFY(window->getCurrentFileDetails().errorData.hasError);
    QCOMPARE(window->getActionFilePath(), QFileInfo(photos.at(1)).absoluteFilePath());
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(bar->button(Button::Delete)->isEnabled());

    bar->button(Button::Delete)->click();
    QCOMPARE(trash.asked, QStringList{ QFileInfo(photos.at(1)).absoluteFilePath() });
    QVERIFY(!visibleMessageBox(window));
    QVERIFY(!QFile::exists(photos.at(1)));
    QVERIFY(toast->isShowing());
    QCOMPARE(toast->text(), MainWindow::movedToTrashText());
    QCOMPARE(toast->actionText(), MainWindow::undoText());

    // Undo: back in its folder, and the window on it again, still unable to open it
    toast->actionButton()->click();
    QVERIFY(QFile::exists(photos.at(1)));
    QTRY_COMPARE(window->getActionFilePath(), QFileInfo(photos.at(1)).absoluteFilePath());
    QTRY_VERIFY(window->getCurrentFileDetails().errorData.hasError);

    // A file that is gone has nothing to delete
    const QString gone = QDir(QFileInfo(photos.at(0)).absolutePath()).filePath("gone.png");
    window->openFile(gone);
    QTRY_VERIFY(window->getCurrentFileDetails().errorData.hasError);
    QTRY_COMPARE(window->getActionFilePath(), QFileInfo(gone).absoluteFilePath());
    QVERIFY(!bar->button(Button::Delete)->isEnabled());

    closeWindow(window);
}

void DeleteTests::everyWayToDeleteIsTheSame()
{
    // The bar, the menu bar's Edit menu, the shortcut and the photo's right-click menu
    const QStringList ways = { "bar", "menu", "shortcut", "context" };
    const QStringList photos = makeFolder("ways", ways.size() + 1);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    auto *toast = window->findChild<BomToast *>();
    auto *bar = window->findChild<BomControlBar *>();
    auto &actionManager = qvApp->getActionManager();

    for (int i = 0; i < ways.size(); ++i) {
        const QString &way = ways.at(i);
        QVERIFY(openPhoto(window, photos.at(i)));
        toast->dismiss();
        QTRY_VERIFY(!toast->isShowing());
        const int asked = trash.asked.size();

        if (way == QLatin1String("bar")) {
            bar->button(Button::Delete)->click();
        } else {
            // The window's clone of Move to Trash in that place
            QAction *clone = nullptr;
            const auto clones = actionManager.getAllClonesOfAction("delete", window);
            for (QAction *candidate : clones) {
                auto *menu = qobject_cast<QMenu *>(candidate->parent());
                const bool inMenuBar =
                        menu && window->menuBar()->findChildren<QMenu *>().contains(menu);
                const bool inContext = menu && menu->objectName() == QLatin1String("contextMenu");
                const bool onWindow = window->actions().contains(candidate);
                if ((way == QLatin1String("menu") && inMenuBar)
                    || (way == QLatin1String("context") && inContext)
                    || (way == QLatin1String("shortcut") && onWindow)) {
                    clone = candidate;
                    break;
                }
            }
            QVERIFY2(clone, qPrintable(way));
            QVERIFY2(clone->isEnabled(), qPrintable(way));
            if (way == QLatin1String("shortcut")) {
                // The key itself, pressed in the window
                QVERIFY(!clone->shortcuts().isEmpty());
                window->activateWindow();
                QVERIFY(QTest::qWaitForWindowActive(window));
                QTest::keySequence(window, clone->shortcuts().first());
            } else {
                clone->trigger();
            }
        }

        // All alike: no question, to the Trash, the note
        QCOMPARE(trash.asked.size(), asked + 1);
        QCOMPARE(trash.asked.last(), QFileInfo(photos.at(i)).absoluteFilePath());
        QVERIFY2(!visibleMessageBox(window), qPrintable(way));
        QVERIFY2(toast->isShowing(), qPrintable(way));
        QCOMPARE(toast->text(), MainWindow::movedToTrashText());
    }

    closeWindow(window);
}

void DeleteTests::folderWithoutTrashAsksAndHasNoNote()
{
    // A Synology Drive folder: PR #17's question, word for word, and no note either way
    trash.mode = FakeTrash::Mode::Unsupported;
    const QStringList photos = makeFolder("cloud", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *toast = window->findChild<BomToast *>();

    // Cancel: the photo stays, still showing
    window->askDeleteFile(false);
    QCOMPARE(trash.asked.size(), 1);
    QMessageBox *box = messageBox(window);
    QVERIFY(box);
    QCOMPARE(box->icon(), QMessageBox::Warning);
    QCOMPARE(box->text(), QStringLiteral("photo-1.png can't be moved to the Trash."));
    QCOMPARE(box->informativeText(),
             QStringLiteral("This location doesn't support the Trash.\n\n"
                            "Do you want to delete it immediately? You can't undo this action."));
    QAbstractButton *cancel = buttonWithText(box, QStringLiteral("Cancel"));
    QVERIFY(cancel);
    QVERIFY(buttonWithText(box, QStringLiteral("Delete Immediately")));
    QCOMPARE(box->defaultButton(), cancel);
    cancel->click();
    QVERIFY(QFile::exists(photos.at(0)));
    QCOMPARE(shownPath(window), QFileInfo(photos.at(0)).absoluteFilePath());
    QVERIFY(!toast->isShowing());

    // Delete Immediately: gone for good, nothing to undo, no note
    QTRY_VERIFY(!visibleMessageBox(window));
    window->askDeleteFile(false);
    box = messageBox(window);
    QVERIFY(box);
    buttonWithText(box, QStringLiteral("Delete Immediately"))->click();
    QTRY_VERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(!toast->isShowing());
    QVERIFY(!undoEnabled(window));
    QVERIFY(waitForPhoto(window, photos.at(1)));

    // Asked first as well when the user wants to be: the question, then PR #17's
    setOption("askdelete", true);
    QTRY_VERIFY(!visibleMessageBox(window));
    window->askDeleteFile(false);
    box = messageBox(window);
    QVERIFY(box);
    QVERIFY(box->text().contains(QStringLiteral("Are you sure")));
    box->button(QMessageBox::Yes)->click();
    QTRY_VERIFY(visibleMessageBox(window) && visibleMessageBox(window) != box);
    box = messageBox(window);
    QVERIFY(box);
    QCOMPARE(box->text(), QStringLiteral("photo-2.png can't be moved to the Trash."));
    buttonWithText(box, QStringLiteral("Cancel"))->click();
    QVERIFY(QFile::exists(photos.at(1)));
    QVERIFY(!toast->isShowing());

    closeWindow(window);
}

void DeleteTests::permanentDeleteHasNoNote()
{
    const QStringList photos = makeFolder("permanent", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    auto *toast = window->findChild<BomToast *>();

    // Delete Permanently always asks, can't be undone, and so has no note
    window->askDeleteFile(true);
    QMessageBox *box = messageBox(window);
    QVERIFY(box);
    QVERIFY(box->text().contains(QStringLiteral("permanently")));
    box->button(QMessageBox::Yes)->click();
    QTRY_VERIFY(!QFile::exists(photos.at(0)));
    QVERIFY(trash.asked.isEmpty());
    QVERIFY(!toast->isShowing());
    QVERIFY(!undoEnabled(window));

    closeWindow(window);
}

void DeleteTests::testsNeverReachTheRealTrash()
{
    // Without a stand-in, a build of the tests moves nothing: it asks to delete at once instead
    MainWindow::setTrashForTests(nullptr);
    const QStringList photos = makeFolder("guarded", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));

    window->askDeleteFile(false);
    QMessageBox *box = messageBox(window);
    MainWindow::setTrashForTests([this](const QString &path) { return trash(path); });
    QVERIFY(box);
    QVERIFY(box->text().contains(QStringLiteral("can't be moved to the Trash")));
    buttonWithText(box, QStringLiteral("Cancel"))->click();
    QVERIFY(QFile::exists(photos.at(0)));
    QVERIFY(!window->findChild<BomToast *>()->isShowing());

    closeWindow(window);
}

void DeleteTests::notesNameTheTrashAsTheSystemDoes()
{
    // The owner's choice (2026-12-03): Windows says Recycle Bin, macOS and Linux Trash
    QCOMPARE(MainWindow::movedToTrashText(true), QStringLiteral("Moved to Recycle Bin"));
    QCOMPARE(MainWindow::movedToTrashText(false), QStringLiteral("Moved to Trash"));
    QCOMPARE(MainWindow::notInTrashText(true),
             QStringLiteral("Couldn't find it in the Recycle Bin"));
    QCOMPARE(MainWindow::notInTrashText(false), QStringLiteral("Couldn't find it in the Trash"));
#ifdef Q_OS_WIN
    QVERIFY(MainWindow::trashIsRecycleBin());
#else
    QVERIFY(!MainWindow::trashIsRecycleBin());
#endif
    QCOMPARE(MainWindow::movedToTrashText(),
             MainWindow::movedToTrashText(MainWindow::trashIsRecycleBin()));
    QCOMPARE(MainWindow::notInTrashText(),
             MainWindow::notInTrashText(MainWindow::trashIsRecycleBin()));

    // And the note after a delete says it so
    const QStringList photos = makeFolder("words", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    window->askDeleteFile(false);
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(toast->isShowing());
#ifdef Q_OS_WIN
    QCOMPARE(toast->text(), QStringLiteral("Moved to Recycle Bin"));
#else
    QCOMPARE(toast->text(), QStringLiteral("Moved to Trash"));
#endif
    closeWindow(window);
}

void DeleteTests::koreanWords()
{
    QTranslator translator;
    if (!loadKorean(translator))
        QSKIP("No Korean catalog in this build");
    QCoreApplication::installTranslator(&translator);
    const QString moved = MainWindow::movedToTrashText(false);
    const QString movedToRecycleBin = MainWindow::movedToTrashText(true);
    const QString undo = MainWindow::undoText();
    const QString notInTrash = MainWindow::notInTrashText(false);
    const QString notInRecycleBin = MainWindow::notInTrashText(true);
    QCoreApplication::removeTranslator(&translator);
    // Appendix A: Korean says 휴지통 on every system, Windows included
    QCOMPARE(moved, QString::fromUtf8("휴지통으로 옮겼어요"));
    QCOMPARE(movedToRecycleBin, QString::fromUtf8("휴지통으로 옮겼어요"));
    QCOMPARE(undo, QString::fromUtf8("실행 취소"));
    QCOMPARE(notInTrash, QString::fromUtf8("휴지통에서 찾을 수 없어요"));
    QCOMPARE(notInRecycleBin, QString::fromUtf8("휴지통에서 찾을 수 없어요"));
}

void DeleteTests::renderPreviews()
{
    // Off by default: BOM_DELETE_RENDER_DIR=<folder> writes the note over a photo, with the bar up
    // and hidden, in English and Korean (the catalog the tests build, or BOM_RENDER_QM), light and
    // dark. Run with QT_FONT_DPI=72, as the design's points are pixels on macOS.
    const QString outputDir = qEnvironmentVariable("BOM_DELETE_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_DELETE_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    // A made-up landscape (never a real photo): sky, sun and two hills
    const QString landscape = dataDir.filePath("landscape.jpg");
    {
        QImage image(2400, 1600, QImage::Format_RGB32);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        QLinearGradient sky(0, 0, 0, 1600);
        sky.setColorAt(0, QColor("#8EB8DE"));
        sky.setColorAt(0.6, QColor("#F3D2B5"));
        painter.fillRect(image.rect(), sky);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#FBE6A2"));
        painter.drawEllipse(QPointF(1650, 620), 150, 150);
        painter.setBrush(QColor("#5E7F5A"));
        painter.drawEllipse(QRectF(-600, 1050, 2400, 1400));
        painter.setBrush(QColor("#3F5E45"));
        painter.drawEllipse(QRectF(900, 1150, 2600, 1300));
        painter.end();
        QVERIFY(image.save(landscape, "JPG", 92));
    }
    // A folder of nine of it for each picture: the third deleted, the fourth shows as "3 / 8"
    const auto makeFolderOfNine = [&](int index) {
        const QString folder = dataDir.filePath(QStringLiteral("render-%1").arg(index));
        QDir().mkpath(folder);
        QStringList paths;
        for (int i = 0; i < 9; ++i) {
            const QString path = QDir(folder).filePath(QStringLiteral("IMG_%1.jpg").arg(4201 + i));
            if (!QFile::copy(landscape, path))
                return QStringList();
            paths << path;
        }
        return paths;
    };

    const auto save = [&](QWidget *widget, const QString &name) {
        QImage image(widget->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        widget->render(&image);
        return image.save(QDir(outputDir).filePath(name));
    };

    int index = 0;
    for (const QString &language : { QStringLiteral("en"), QStringLiteral("ko") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            if (!loadKorean(translator))
                continue;
            QCoreApplication::installTranslator(&translator);
        }
        for (const int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString theme = appearance == 1 ? "light" : "dark";
            for (const QSize &size : { QSize(1440, 900), QSize(760, 540) }) {
                const QStringList photos = makeFolderOfNine(++index);
                QCOMPARE(photos.size(), 9);
                MainWindow *window = showWindow(size);
                QVERIFY(window);
                QVERIFY(openPhoto(window, photos.at(2)));
                window->askDeleteFile(false);
                QVERIFY(waitForPhoto(window, photos.at(3)));
                auto *toast = window->findChild<BomToast *>();
                QVERIFY(toast->isShowing());
                const QString stem = QStringLiteral("toast-%1-%2-%3x%4")
                                             .arg(language, theme)
                                             .arg(size.width())
                                             .arg(size.height());
                QVERIFY(save(window, stem + QStringLiteral("-nobar.png")));
                auto *bar = window->findChild<BomControlBar *>();
                bar->reveal();
                QTRY_VERIFY(bar->isRevealed());
                QCoreApplication::processEvents();
                QVERIFY(save(window, stem + QStringLiteral("-bar.png")));
                // The note when Undo can't find the photo in the Trash any more
                window->showToast(MainWindow::notInTrashText(), QString(), {}, 0);
                QCoreApplication::processEvents();
                QVERIFY(save(window, stem + QStringLiteral("-notfound.png")));
                closeWindow(window);
            }
        }
        if (language == QLatin1String("ko"))
            QCoreApplication::removeTranslator(&translator);
    }
    setOption("appearance", QVariant());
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
    DeleteTests deleteTests;
    return QTest::qExec(&deleteTests, argc, argv);
}

#include "tst_deletetests.moc"
