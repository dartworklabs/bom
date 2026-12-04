#include <QtTest>

#include "bomcontrolbar.h"
#include "bominfopanel.h"
#include "bomtoast.h"
#include "mainwindow.h"
#include "qvapplication.h"
#include "qvloadingindicator.h"

#include <QAbstractButton>
#include <QMenu>
#include <QSettings>
#include <QTemporaryDir>
#include <QToolTip>

// The photo window posed for screenshots of the real app, in a build for manual testing
// (QV_TEST_IDENTITY, which this test is built with). The poses are read once, so main() sets them
// for one case per run: every pose of the bar and the note (BOM_TESTPOSE_CASE unset), only
// BOM_TEST_BAR=pinned (BOM_TESTPOSE_CASE=pinned), or the right-click menu on a photo or on the
// empty window (BOM_TESTPOSE_CASE=contextphoto or contextempty).
class TestPoseTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void posedForScreenshots();
    void pinnedAlone();
    void contextMenuOnPhoto();
    void contextMenuOnEmptyWindow();
    void rotateNotes();

private:
    // A shown window with a photo open (or none)
    MainWindow *openWindow(bool withPhoto = true);
    static void closeWindow(MainWindow *window);
    static QString poseCase() { return qEnvironmentVariable("BOM_TESTPOSE_CASE"); }
    static bool pinnedCase() { return poseCase() == QLatin1String("pinned"); }
    // The popup menu showing, if one is
    static QMenu *visibleMenu();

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
    } else if (poseCase == QLatin1String("contextempty")) {
        qputenv("BOM_TEST_CONTEXT_MENU", "empty");
    } else if (poseCase == QLatin1String("rotatesaved")) {
        qputenv("BOM_TEST_ROTATE_NOTE", "saved");
    } else if (poseCase == QLatin1String("rotateunsaved")) {
        qputenv("BOM_TEST_ROTATE_NOTE", "unsaved");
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
