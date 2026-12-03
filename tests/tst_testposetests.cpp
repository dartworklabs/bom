#include <QtTest>

#include "bomcontrolbar.h"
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
// (QV_TEST_IDENTITY, which this test is built with): main() sets every pose's variable
class TestPoseTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void posedForScreenshots();

private:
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

void TestPoseTests::posedForScreenshots()
{
    QImage image(640, 400, QImage::Format_RGB32);
    image.fill(QColor("#7FA6C9"));
    const QString photo = dataDir.filePath("pose.png");
    QVERIFY(image.save(photo));

    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->openFile(photo);
    QTRY_VERIFY(window->getIsPixmapLoaded());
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

    // Pinned: still up well after the 2.2 s that would hide it
    QTest::qWait(2700);
    QVERIFY(bar->isRevealed());
    QVERIFY(!bar->isHidden());

    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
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
    qputenv("BOM_TEST_BAR_HOVER", "rotate");
    qputenv("BOM_TEST_TOAST", "Moved to Trash|Undo");
    qputenv("BOM_TEST_LOADING", "1");

    QVApplication app(argc, argv);
    TestPoseTests testPoseTests;
    return QTest::qExec(&testPoseTests, argc, argv);
}

#include "tst_testposetests.moc"
