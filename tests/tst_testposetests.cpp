#include <QtTest>

#include "bomcontrolbar.h"
#include "bomeditcontrols.h"
#include "bominfopanel.h"
#include "bomrenamewindow.h"
#include "bomresizewindow.h"
#include "bomtoast.h"
#include "mainwindow.h"
#include "qvapplication.h"
#include "qvloadingindicator.h"

#include <QAbstractButton>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QToolTip>

// The photo window posed for screenshots of the real app, in a build for manual testing
// (QV_TEST_IDENTITY, which this test is built with). The poses are read once, so main() sets them
// for one case per run: every pose of the bar and the note (BOM_TESTPOSE_CASE unset), only
// BOM_TEST_BAR=pinned (BOM_TESTPOSE_CASE=pinned), the right-click menu on a photo or on the
// empty window (BOM_TESTPOSE_CASE=contextphoto or contextempty), the notes after rotating a photo
// (rotatesaved, rotateunsaved), the Resize… sheet on the folder with Replace the Original chosen
// and its main button pressed (resizesheet), the message after an Undo that couldn't put
// everything back (resizerecovery), or Rename… opened, set and pressed, or showing a made-up
// failed rename (rename, renamerecovery).
class TestPoseTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void posedForScreenshots();
    void pinnedAlone();
    void contextMenuOnPhoto();
    void contextMenuOnEmptyWindow();
    void renameOpenedAndPressed();
    void renameRecoveryShown();
    void rotateNotes();
    void resizeSheet();
    void resizeRecovery();

private:
    // A shown window with a photo open (or none)
    MainWindow *openWindow(bool withPhoto = true);
    static void closeWindow(MainWindow *window);
    static QString poseCase() { return qEnvironmentVariable("BOM_TESTPOSE_CASE"); }
    static bool pinnedCase() { return poseCase() == QLatin1String("pinned"); }
    // The popup menu showing, if one is
    static QMenu *visibleMenu();
    // Three photos in a folder of their own, and a shown window with the first open
    MainWindow *openFolder(QStringList &paths);

    QTemporaryDir dataDir;
};

void TestPoseTests::initTestCase()
{
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
    // There is no display to ask for a color space
    settings.beginGroup("options");
    settings.setValue("colorspaceconversion", 2);
    settings.endGroup();
    qvApp->getSettingsManager().loadSettings();
}

QMenu *TestPoseTests::visibleMenu()
{
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *menu = qobject_cast<QMenu *>(widget)) {
            if (menu->isVisible())
                return menu;
        }
    }
    return nullptr;
}

MainWindow *TestPoseTests::openWindow(bool withPhoto)
{
    QImage image(640, 400, QImage::Format_RGB32);
    image.fill(QColor("#7FA6C9"));
    const QString photo = dataDir.filePath("pose.png");
    if (!image.save(photo))
        return nullptr;

    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        return nullptr;
    if (!withPhoto)
        return window;
    window->openFile(photo);
    if (!QTest::qWaitFor([&]() { return window->getIsPixmapLoaded(); }, 5000))
        return nullptr;
    return window;
}

void TestPoseTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

void TestPoseTests::posedForScreenshots()
{
    if (!poseCase().isEmpty())
        QSKIP("Run without BOM_TESTPOSE_CASE for every pose");
    MainWindow *window = openWindow();
    QVERIFY(window);
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    auto *indicator = window->findChild<QVLoadingIndicator *>();

    // BOM_TEST_BAR=pinned: up without the mouse moving
    QTRY_VERIFY_WITH_TIMEOUT(bar->isRevealed(), 3000);
    QTRY_COMPARE(bar->revealAmount(), 1.0);

    // BOM_TEST_TOAST=Moved to Trash|Undo: the note, with its action
    QTRY_VERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Moved to Trash"));
    QCOMPARE(toast->actionText(), QStringLiteral("Undo"));

    // BOM_TEST_LOADING=1: the loading pill
    QTRY_VERIFY(indicator->isVisible());

    // BOM_TEST_BAR_HOVER=rotate: Rotate drawn under the mouse, with its tooltip
    QVERIFY(bar->isButtonHovered(BomControlBar::Button::Rotate));
    QVERIFY(!bar->isButtonHovered(BomControlBar::Button::Share));
    QTRY_VERIFY(QToolTip::isVisible());
    QCOMPARE(QToolTip::text(), bar->button(BomControlBar::Button::Rotate)->toolTip());

    // BOM_TEST_PANEL=open: the info panel open beside the photo, the bar's Info on
    auto *panel = window->findChild<BomInfoPanel *>();
    QTRY_VERIFY(panel->isShown());
    QVERIFY(window->isInfoPanelOpen());
    QVERIFY(bar->isInfoOpen());
    QCOMPARE(panel->titleText(), QStringLiteral("pose.png"));

    // Pinned: still up well after the 2.2 s that would hide it
    QTest::qWait(2700);
    QVERIFY(bar->isRevealed());
    QVERIFY(!bar->isHidden());

    closeWindow(window);
}

void TestPoseTests::pinnedAlone()
{
    if (!pinnedCase())
        QSKIP("Run with BOM_TESTPOSE_CASE=pinned for BOM_TEST_BAR=pinned alone");
    MainWindow *window = openWindow();
    QVERIFY(window);
    auto *bar = window->findChild<BomControlBar *>();

    // BOM_TEST_BAR=pinned alone: the bar up without the mouse moving, and still up well after the
    // 2.2 s that would hide it; nothing else posed
    QTRY_VERIFY_WITH_TIMEOUT(bar->isRevealed(), 3000);
    QTest::qWait(2700);
    QVERIFY(bar->isRevealed());
    QVERIFY(!bar->isHidden());
    for (auto button : { BomControlBar::Button::Previous, BomControlBar::Button::Rotate,
                         BomControlBar::Button::Info })
        QVERIFY(!bar->isButtonHovered(button));
    QVERIFY(window->findChild<BomToast *>()->isHidden());
    QVERIFY(!window->findChild<QVLoadingIndicator *>()->isVisible());
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!window->findChild<BomInfoPanel *>()->isVisible());

    closeWindow(window);
}

void TestPoseTests::contextMenuOnPhoto()
{
    if (poseCase() != QLatin1String("contextphoto"))
        QSKIP("Run with BOM_TESTPOSE_CASE=contextphoto for BOM_TEST_CONTEXT_MENU=photo");
    MainWindow *window = openWindow();
    QVERIFY(window);

    // BOM_TEST_CONTEXT_MENU=photo: the photo's right-click menu at the window's centre, a moment
    // after the photo shows, as a right click there opens it; nothing else posed
    QMenu *menu = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((menu = visibleMenu()) != nullptr, 3000);
    QCOMPARE(menu, window->findChild<QMenu *>("contextMenu"));
    // At the centre (moved up where it doesn't fit below it)
    const QPoint centre = window->mapToGlobal(window->rect().center());
    QVERIFY(menu->geometry().adjusted(-1, -1, 1, 1).contains(centre));
    QCOMPARE(menu->geometry().left(), centre.x());
    menu->close();

    // Once only
    QTest::qWait(1200);
    QVERIFY(!visibleMenu());
    closeWindow(window);
}

void TestPoseTests::contextMenuOnEmptyWindow()
{
    if (poseCase() != QLatin1String("contextempty"))
        QSKIP("Run with BOM_TESTPOSE_CASE=contextempty for BOM_TEST_CONTEXT_MENU=empty");
    MainWindow *window = openWindow(false);
    QVERIFY(window);

    // BOM_TEST_CONTEXT_MENU=empty: the empty window's menu at its centre, a second after it opens
    QMenu *menu = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((menu = visibleMenu()) != nullptr, 3000);
    QCOMPARE(menu, window->findChild<QMenu *>("emptyContextMenu"));
    QCOMPARE(menu->geometry().topLeft(), window->mapToGlobal(window->rect().center()));
    menu->close();

    // Not in the next window
    MainWindow *second = openWindow(false);
    QVERIFY(second);
    QTest::qWait(1500);
    QVERIFY(!visibleMenu());
    closeWindow(second);
    closeWindow(window);
}

MainWindow *TestPoseTests::openFolder(QStringList &paths)
{
    const QString folder = dataDir.filePath(QStringLiteral("rename-%1").arg(poseCase()));
    if (!QDir().mkpath(folder))
        return nullptr;
    for (int i = 0; i < 3; ++i) {
        QImage image(QSize(64 + i, 48), QImage::Format_RGB32);
        image.fill(QColor::fromHsv(i * 90, 120, 210));
        paths << QDir(folder).filePath(QStringLiteral("photo-%1.png").arg(i + 1));
        if (!image.save(paths.last()))
            return nullptr;
    }
    auto *window = new MainWindow;
    window->resize(900, 640);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        return nullptr;
    window->openFile(paths.first());
    if (!QTest::qWaitFor([&]() { return window->getIsPixmapLoaded(); }, 5000))
        return nullptr;
    return window;
}

void TestPoseTests::renameOpenedAndPressed()
{
    if (poseCase() != QLatin1String("rename"))
        QSKIP("Run with BOM_TESTPOSE_CASE=rename for BOM_TEST_OPEN=rename and its settings");
    QStringList paths;
    MainWindow *window = openFolder(paths);
    QVERIFY(window);
    const QDir folder = QFileInfo(paths.first()).absoluteDir();

    // BOM_TEST_OPEN=rename: Rename… on the photo, a moment after it shows, set as the variables
    // say: the folder, words and a number, the words "Jeju"
    QPointer<BomRenameWindow> rename;
    QTRY_VERIFY_WITH_TIMEOUT((rename = window->findChild<BomRenameWindow *>()) != nullptr
                                     && rename->isVisible(),
                             3000);
    QVERIFY(rename->isFolderScope());
    QCOMPARE(int(rename->rule().preset), int(BomRename::Preset::WordsNumber));
    QCOMPARE(rename->findChild<BomEdit::TextField *>("words")->edit()->text(),
             QStringLiteral("Jeju"));
    QCOMPARE(rename->preview().rows.size(), 3);

    // BOM_TEST_RENAME_ACCEPT=1: its button pressed once it has read the photos: renamed for real
    QTRY_VERIFY_WITH_TIMEOUT(rename.isNull() || !rename->isVisible(), 5000);
    QCOMPARE(folder.entryList(QDir::Files | QDir::Hidden, QDir::Name),
             QStringList({ "Jeju_001.png", "Jeju_002.png", "Jeju_003.png" }));
    closeWindow(window);
}

void TestPoseTests::renameRecoveryShown()
{
    if (poseCase() != QLatin1String("renamerecovery"))
        QSKIP("Run with BOM_TESTPOSE_CASE=renamerecovery for BOM_TEST_RENAME_RESULT=recovery");
    QStringList paths;
    MainWindow *window = openFolder(paths);
    QVERIFY(window);
    const QDir folder = QFileInfo(paths.first()).absoluteDir();

    // BOM_TEST_RENAME_RESULT=recovery: Rename… opens by itself and shows what a rename that
    // couldn't put every photo back leaves: the reason, and twelve lines that scroll, one of them
    // Location unknown, with Copy List. Nothing renamed.
    QPointer<BomRenameWindow> rename;
    QTRY_VERIFY_WITH_TIMEOUT((rename = window->findChild<BomRenameWindow *>()) != nullptr
                                     && rename->isVisible(),
                             3000);
    auto *recovery = rename->findChild<QPlainTextEdit *>("recovery");
    QTRY_VERIFY_WITH_TIMEOUT(recovery->isVisibleTo(rename), 3000);
    const QStringList lines = recovery->toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(lines.size(), 12);
    QCOMPARE(lines.filter(BomRenameWindow::locationUnknownText()).size(), 1);
    QVERIFY(lines.first().startsWith(QStringLiteral("photo-2.png → ")));
    QVERIFY(rename->findChild<QLabel *>("problem")->text().contains(
            QStringLiteral("couldn't get their names back")));
    QVERIFY(rename->findChild<QPushButton *>("copyList")->isVisibleTo(rename));
    QCOMPARE(folder.entryList(QDir::Files | QDir::Hidden, QDir::Name),
             QStringList({ "photo-1.png", "photo-2.png", "photo-3.png" }));
    closeWindow(window);
}

void TestPoseTests::rotateNotes()
{
    const bool saved = poseCase() == QLatin1String("rotatesaved");
    if (!saved && poseCase() != QLatin1String("rotateunsaved"))
        QSKIP("Run with BOM_TESTPOSE_CASE=rotatesaved or rotateunsaved for BOM_TEST_ROTATE_NOTE");
    MainWindow *window = openWindow();
    QVERIFY(window);
    auto *toast = window->findChild<BomToast *>();

    // BOM_TEST_ROTATE_NOTE=saved: "Rotated · Undo"; =unsaved: the note for a file that can't keep
    // a rotation, without an action. The app's own words, until another note replaces it.
    QTRY_VERIFY(toast->isShowing());
    if (saved) {
        QCOMPARE(toast->text(), MainWindow::rotatedText());
        QCOMPARE(toast->actionText(), MainWindow::undoText());
        // Its Undo does nothing: the photo stays as it is
        const QPixmap before = window->findChild<QVGraphicsView *>()->getLoadedPixmap();
        toast->actionButton()->click();
        QCOMPARE(window->findChild<QVGraphicsView *>()->getLoadedPixmap().size(), before.size());
    } else {
        QCOMPARE(toast->text(), MainWindow::notSavedRotatedText());
        QVERIFY(toast->actionText().isEmpty());
        QTest::qWait(4500);
        QVERIFY(toast->isShowing());
    }
    closeWindow(window);
}

void TestPoseTests::resizeSheet()
{
    if (poseCase() != QLatin1String("resizesheet"))
        QSKIP("Run with BOM_TESTPOSE_CASE=resizesheet for BOM_TEST_OPEN=resize and its choices");
    // Two photos in the folder (made here; tests have no Trash, so replacing saves copies)
    QImage other(600, 450, QImage::Format_RGB32);
    other.fill(QColor("#C9A67F"));
    const QString second = dataDir.filePath("pose2.png");
    QVERIFY(other.save(second));
    MainWindow *window = openWindow();
    QVERIFY(window);
    const QString first = dataDir.filePath("pose.png");
    const QByteArray firstBytes = [&first]() {
        QFile file(first);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }();

    // BOM_TEST_OPEN=resize: the sheet, a moment after the photo shows; on the folder
    // (BOM_TEST_RESIZE_SCOPE=folder), with Replace the Original chosen (BOM_TEST_RESIZE_SAVE)
    BomResizeWindow *sheet = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((sheet = window->findChild<BomResizeWindow *>()) != nullptr, 3000);
    QTRY_VERIFY(sheet->isVisible());
    QVERIFY(sheet->isFolderMode());
    QVERIFY(sheet->settings().replaceOriginal);

    // BOM_TEST_RESIZE_ACCEPT=1: its main button pressed once it has read the photos; the job runs
    // as for real (no Trash here: copies, and the originals as they were)
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(dataDir.filePath("pose (smaller).png"))
                                     && QFile::exists(dataDir.filePath("pose2 (smaller).png")),
                             8000);
    QTRY_VERIFY(!window->findChild<BomResizeWindow *>());
    QFile kept(first);
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), firstBytes);
    QCOMPARE(QImage(second).size(), QSize(600, 450));
    QVERIFY(QImage(dataDir.filePath("pose2 (smaller).png")).width() < 600);
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Couldn't use the Trash, so saved 2 copies"));
    closeWindow(window);
}

void TestPoseTests::resizeRecovery()
{
    if (poseCase() != QLatin1String("resizerecovery"))
        QSKIP("Run with BOM_TESTPOSE_CASE=resizerecovery for BOM_TEST_RESIZE_RESULT=recovery");
    MainWindow *window = openWindow();
    QVERIFY(window);
    const QStringList opened = QDir(dataDir.path()).entryList(QDir::Files | QDir::Hidden);

    // BOM_TEST_RESIZE_RESULT=recovery: no sheet; the note and the message a real Undo that
    // couldn't put everything back shows, every line in its open, scrolling details
    QMessageBox *box = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((box = window->findChild<QMessageBox *>()) != nullptr, 3000);
    QTRY_VERIFY(box->isVisible());
    QVERIFY(!window->findChild<BomResizeWindow *>());
    QCOMPARE(box->text(), QStringLiteral("Couldn't undo all of it"));
    const QStringList lines = box->detailedText().split(QLatin1Char('\n'));
    QCOMPARE(lines.size(), 7);
    QVERIFY(lines.at(0).startsWith(QStringLiteral("pose.png: its original is at ")));
    QVERIFY(lines.at(0).contains(QStringLiteral("Trash")));
    QVERIFY(lines.at(1).contains(QStringLiteral("its smaller photo is at")));
    QVERIFY(lines.join(QLatin1Char('\n'))
                    .contains(QStringLiteral("a file Bom couldn't check is at")));
    QVERIFY(lines.join(QLatin1Char('\n'))
                    .contains(QStringLiteral("its original's location is unknown")));
    auto *details = box->findChild<QTextEdit *>();
    QVERIFY(details);
    QTRY_VERIFY(details->isVisible());
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Couldn't undo all of it"));
    QCOMPARE(toast->actionText(), QStringLiteral("Try Again"));
    // Nothing read or moved: the folder as the window found it
    QCOMPARE(QDir(dataDir.path()).entryList(QDir::Files | QDir::Hidden), opened);
    box->close();
    closeWindow(window);
}

int main(int argc, char *argv[])
{
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    // Read once, when the first window opens
    const QString poseCase = qEnvironmentVariable("BOM_TESTPOSE_CASE");
    if (poseCase == QLatin1String("contextphoto")) {
        qputenv("BOM_TEST_CONTEXT_MENU", "photo");
    } else if (poseCase == QLatin1String("rename")) {
        qputenv("BOM_TEST_OPEN", "rename");
        qputenv("BOM_TEST_RENAME_SCOPE", "folder");
        qputenv("BOM_TEST_RENAME_RULE", "2");
        qputenv("BOM_TEST_RENAME_TEXT", "Jeju");
        qputenv("BOM_TEST_RENAME_ACCEPT", "1");
    } else if (poseCase == QLatin1String("renamerecovery")) {
        qputenv("BOM_TEST_RENAME_RESULT", "recovery");
    } else if (poseCase == QLatin1String("contextempty")) {
        qputenv("BOM_TEST_CONTEXT_MENU", "empty");
    } else if (poseCase == QLatin1String("rotatesaved")) {
        qputenv("BOM_TEST_ROTATE_NOTE", "saved");
    } else if (poseCase == QLatin1String("rotateunsaved")) {
        qputenv("BOM_TEST_ROTATE_NOTE", "unsaved");
    } else if (poseCase == QLatin1String("resizesheet")) {
        qputenv("BOM_TEST_OPEN", "resize");
        qputenv("BOM_TEST_RESIZE_SCOPE", "folder");
        qputenv("BOM_TEST_RESIZE_SAVE", "replace");
        qputenv("BOM_TEST_RESIZE_ACCEPT", "1");
    } else if (poseCase == QLatin1String("resizerecovery")) {
        qputenv("BOM_TEST_RESIZE_RESULT", "recovery");
    } else {
        qputenv("BOM_TEST_BAR", "pinned");
        if (poseCase != QLatin1String("pinned")) {
            qputenv("BOM_TEST_BAR_HOVER", "rotate");
            qputenv("BOM_TEST_TOAST", "Moved to Trash|Undo");
            qputenv("BOM_TEST_LOADING", "1");
            qputenv("BOM_TEST_PANEL", "open");
        }
    }

    QVApplication app(argc, argv);
    TestPoseTests testPoseTests;
    return QTest::qExec(&testPoseTests, argc, argv);
}

#include "tst_testposetests.moc"
