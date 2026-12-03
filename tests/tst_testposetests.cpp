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
// for one case per run: every pose (BOM_TESTPOSE_CASE unset), or only BOM_TEST_BAR=pinned
// (BOM_TESTPOSE_CASE=pinned).
class TestPoseTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void posedForScreenshots();
    void pinnedAlone();

private:
    // A shown window with a photo open
    MainWindow *openWindow();
    static void closeWindow(MainWindow *window);
    static bool pinnedCase()
    {
        return qEnvironmentVariable("BOM_TESTPOSE_CASE") == QLatin1String("pinned");
    }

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

MainWindow *TestPoseTests::openWindow()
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
    if (pinnedCase())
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

int main(int argc, char *argv[])
{
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    // Read once, when the first window opens
    qputenv("BOM_TEST_BAR", "pinned");
    if (qEnvironmentVariable("BOM_TESTPOSE_CASE") != QLatin1String("pinned")) {
        qputenv("BOM_TEST_BAR_HOVER", "rotate");
        qputenv("BOM_TEST_TOAST", "Moved to Trash|Undo");
        qputenv("BOM_TEST_LOADING", "1");
        qputenv("BOM_TEST_PANEL", "open");
    }

    QVApplication app(argc, argv);
    TestPoseTests testPoseTests;
    return QTest::qExec(&testPoseTests, argc, argv);
}

#include "tst_testposetests.moc"
