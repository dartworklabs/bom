#include <QtTest>

#include "bomdefaultappprompt.h"
#include "bomemptyview.h"
#include "bompillbutton.h"
#include "bomupdatenotice.h"
#include "defaultapp.h"
#include "qvaboutdialog.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"
#include "updatechecker.h"

#include <QAbstractButton>
#include <QDesktopServices>
#include <QDir>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QSemaphore>
#include <QSettings>
#include <QTemporaryDir>
#include <QTranslator>
#include <QVBoxLayout>

#include <atomic>
#include <memory>

namespace {

const QString TestApp = QStringLiteral("com.dartworklabs-test.Bom");

// LaunchServices as these tests need it: every photo type opened by Bom, or by another app. With a
// gate, each lookup waits for it, so the answer can be held back.
class FakeDefaultApp : public DefaultAppBackend
{
public:
    explicit FakeDefaultApp(bool bomOpensPhotos,
                            std::shared_ptr<QSemaphore> gate = std::shared_ptr<QSemaphore>())
        : bomOpens(bomOpensPhotos), gate(std::move(gate))
    {
    }

    QString appIdentifier() const override { return TestApp; }
    bool knowsType(const QString &type) const override
    {
        Q_UNUSED(type)
        return true;
    }
    QString defaultViewer(const QString &type) const override
    {
        Q_UNUSED(type)
        if (gate)
            gate->acquire();
        return bomOpens ? TestApp : QStringLiteral("com.apple.Preview");
    }
    void setDefaultViewer(const QString &type, const Callback &done) override
    {
        Q_UNUSED(type)
        Result result;
        result.ok = true;
        QMetaObject::invokeMethod(
                QCoreApplication::instance(), [done, result]() { done(result); },
                Qt::QueuedConnection);
    }

private:
    const bool bomOpens;
    const std::shared_ptr<QSemaphore> gate;
};

// Records the links the app opens instead of opening them
class UrlSpy : public QObject
{
    Q_OBJECT

public:
    QList<QUrl> urls;

public slots:
    void open(const QUrl &url) { urls.append(url); }
};

// An UpdateChecker that takes a finished reply from the test, as UpdateCheckerTests does
class TestUpdateChecker : public UpdateChecker
{
public:
    using UpdateChecker::readReply;
};

// A finished reply that serves a fixed body
class FakeReply : public QNetworkReply
{
public:
    explicit FakeReply(const QByteArray &body) : data(body)
    {
        open(QIODevice::ReadOnly);
        setFinished(true);
    }

    void abort() override { }

protected:
    qint64 readData(char *buffer, qint64 maxSize) override
    {
        const qint64 count = qMin<qint64>(maxSize, data.size() - position);
        memcpy(buffer, data.constData() + position, count);
        position += count;
        return count;
    }

private:
    QByteArray data;
    qint64 position = 0;
};

} // namespace

// Word of a newer version (spec §6.14): update notifications on for new users, no dialog when a
// check finds a newer release, About as it was, and a quiet notice in the empty window's row under
// the guide, which the offer to open photos with Bom keeps while it stands. Built as a build for
// manual testing (QV_TEST_IDENTITY), whose BOM_TEST_UPDATE answers checks without going online;
// every other request goes to a closed port (see main()).
class UpdateNoticeTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    // First, while the app's checker is as main() left it
    void aboutAsksEvenWhenAnEarlierLaunchFound();
    void notificationsOnOnlyForMissingKey();
    void startupCheckKeepsItsInterval();
    void failedStartupCheckWaitsItsInterval();
    void newerReleaseSurvivesARestart();
    void releaseNoNewerThanTheAppIsForgotten();
    void clockSetBackCountsAsLongAgo();
    void newerVersionShowsNoDialog();
    void aboutShowsWhatTheCheckFound();
    void offerHoldsTheRowFirst();
    void waitsForTheOffersAnswer();
    void notNowUntilANewerVersion();
    void notificationsOffHidesTheNotice();
    void noticePlacement_data();
    void noticePlacement();
    void buttonsWorkThroughTheCanvas();
    void koreanWords();
    void renderPreviews();

private:
    static DefaultAppController *controller() { return DefaultAppController::instance(); }
    static void useDefaultApp(bool bomOpensPhotos,
                              std::shared_ptr<QSemaphore> gate = std::shared_ptr<QSemaphore>());
    static bool waitForAnswer();
    static void setOption(const QString &key, const QVariant &value);
    // A window that is never shown, laid out at this size, once the offer's check is answered
    static MainWindow *emptyWindow(const QSize &size);
    static void closeWindow(MainWindow *window);
    static bool shows(BomNoticeRow *row);
    static BomDefaultAppPrompt *promptOf(MainWindow *window);
    static BomUpdateNotice *noticeOf(MainWindow *window);
    static bool loadKorean(QTranslator &translator);
    // A top-level message box or dialog showing, if any
    static QWidget *visibleDialog();

    UrlSpy urlSpy;
    std::shared_ptr<QSemaphore> openGate;
};

void UpdateNoticeTests::useDefaultApp(bool bomOpensPhotos, std::shared_ptr<QSemaphore> gate)
{
    controller()->setBackend(std::unique_ptr<DefaultAppBackend>(
            new FakeDefaultApp(bomOpensPhotos, std::move(gate))));
}

bool UpdateNoticeTests::waitForAnswer()
{
    return QTest::qWaitFor(
            []() {
                auto *controller = DefaultAppController::instance();
                return controller->hasAnswer() && !controller->isChecking();
            },
            5000);
}

void UpdateNoticeTests::setOption(const QString &key, const QVariant &value)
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
}

MainWindow *UpdateNoticeTests::emptyWindow(const QSize &size)
{
    auto *window = new MainWindow;
    window->resize(size);
    window->layout()->activate();
    window->centralWidget()->layout()->activate();
    auto *guide = window->findChild<BomEmptyView *>();
    guide->relayout();
    // The offer asks the system after this turn of the event loop, and the answer comes back
    QCoreApplication::processEvents();
    waitForAnswer();
    QCoreApplication::processEvents();
    guide->relayout();
    return window;
}

void UpdateNoticeTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

bool UpdateNoticeTests::shows(BomNoticeRow *row)
{
    QWidget *host = row->parentWidget();
    return !row->isHidden() && row->isVisibleTo(host) && row->actionButton()->isVisibleTo(host)
            && row->notNowButton()->isVisibleTo(host);
}

BomDefaultAppPrompt *UpdateNoticeTests::promptOf(MainWindow *window)
{
    return window->findChild<BomEmptyView *>()->defaultAppPrompt();
}

BomUpdateNotice *UpdateNoticeTests::noticeOf(MainWindow *window)
{
    return window->findChild<BomEmptyView *>()->updateNotice();
}

bool UpdateNoticeTests::loadKorean(QTranslator &translator)
{
    QString catalog = qEnvironmentVariable("BOM_RENDER_QM");
#ifdef KO_CATALOG_QM
    if (catalog.isEmpty())
        catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    return !catalog.isEmpty() && translator.load(catalog);
}

QWidget *UpdateNoticeTests::visibleDialog()
{
    if (QWidget *modal = QApplication::activeModalWidget())
        return modal;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (widget->isVisible()
            && (qobject_cast<QMessageBox *>(widget) || qobject_cast<QDialog *>(widget)))
            return widget;
    }
    return nullptr;
}

void UpdateNoticeTests::initTestCase()
{
    // main() points QSettings at a temporary INI file and every request at a closed port
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QVERIFY(!QSettings().fileName().contains("Library/Preferences"));
    QCOMPARE(QNetworkProxy::applicationProxy().port(), quint16(9));
    QDesktopServices::setUrlHandler(QStringLiteral("https"), &urlSpy, "open");
    QDesktopServices::setUrlHandler(QStringLiteral("http"), &urlSpy, "open");
}

void UpdateNoticeTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
        settings.remove(UpdateNotice::dismissedKey());
        settings.remove(DefaultAppController::dismissedKey());
        settings.remove("lastupdatecheck");
        settings.remove("lastupdaterelease");
        settings.remove("lastupdatereleasefound");
    }
    // There is no display to ask for a color space
    setOption("colorspaceconversion", 2);
    qunsetenv("BOM_TEST_UPDATE");
    UpdateNotice::instance()->reset();
    urlSpy.urls.clear();
    // Bom already opens photos: no offer, unless a test says otherwise
    useDefaultApp(true);
    controller()->refresh();
    QVERIFY(waitForAnswer());
}

void UpdateNoticeTests::cleanup()
{
    if (openGate) {
        openGate->release(1000000);
        openGate.reset();
    }
    // Whatever a failed test left open (closing a window takes its menus, top-level too, with it)
    QList<QPointer<QWidget>> left;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets)
        left.append(widget);
    for (const QPointer<QWidget> &widget : left) {
        if (auto *window = qobject_cast<MainWindow *>(widget.data()))
            closeWindow(window);
        else if (qobject_cast<QVAboutDialog *>(widget.data()))
            delete widget.data();
    }
    qunsetenv("BOM_TEST_UPDATE");
    controller()->setBackend(createPlatformDefaultAppBackend());
    QSettings().remove(DefaultAppController::dismissedKey());
    controller()->refresh();
    QVERIFY(waitForAnswer());
}

void UpdateNoticeTests::aboutAsksEvenWhenAnEarlierLaunchFound()
{
    // main() kept 99.0 as found by an earlier launch a moment ago: the app starts knowing it, and
    // the startup check wouldn't ask again yet
    const UpdateChecker &checker = qvApp->getUpdateChecker();
    QCOMPARE(checker.getState(), UpdateChecker::State::Checked);
    QCOMPARE(checker.getLatestVersion(), QVersionNumber(99, 0));
    QVERIFY(checker.isFromEarlierLaunch());
    QVERIFY(!checker.isChecking());

    // The About window shows it at once, and asks now all the same
    qvApp->openAboutDialog();
    QPointer<QVAboutDialog> about;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *dialog = qobject_cast<QVAboutDialog *>(widget))
            about = dialog;
    }
    QVERIFY(about);
    const QString version = QStringLiteral("Version " QV_VERSION_STRING);
    QCOMPARE(about->versionText(), version + QStringLiteral(" · Version 99.0 is available"));
    QVERIFY(checker.isChecking());

    // That request fails (the closed port), and the window says so, as for any failed check
    QTRY_VERIFY_WITH_TIMEOUT(!checker.isChecking(), 20000);
    QCOMPARE(checker.getState(), UpdateChecker::State::Failed);
    QVERIFY(!checker.isFromEarlierLaunch());
    QCOMPARE(about->versionText(), version + QStringLiteral(" · Couldn't check for updates"));
    delete about.data();
}

void UpdateNoticeTests::releaseNoNewerThanTheAppIsForgotten()
{
    // Kept from before this app was updated: an older release, or this very one, says nothing. It
    // goes from the settings, the About window has no answer yet (so it asks), and the empty window
    // tells nothing.
    const qint64 now = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
    for (const QString &release : { QStringLiteral("0.9"), QStringLiteral(QV_VERSION_STRING) }) {
        {
            QSettings settings;
            settings.setValue("lastupdaterelease", release);
            settings.setValue("lastupdatereleasefound", now);
        }
        UpdateChecker launch;
        QCOMPARE(launch.getState(), UpdateChecker::State::NotChecked);
        QVERIFY(!launch.isFromEarlierLaunch());
        QVERIFY(!QSettings().contains("lastupdaterelease"));
        QVERIFY(!QSettings().contains("lastupdatereleasefound"));
        UpdateNotice::instance()->reset();
        QVERIFY(UpdateNotice::instance()->availableVersion().isNull());
    }
}

void UpdateNoticeTests::clockSetBackCountsAsLongAgo()
{
    // The clock set back a day: a request "sent" a day from now doesn't hold the startup check back
    const qint64 now = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
    const qint64 ahead = now + 24 * 3600;
    QSettings().setValue("lastupdatecheck", ahead);
    {
        UpdateChecker launch;
        launch.check(true);
        QVERIFY(launch.isChecking());
        // and the time it records is now's
        const qint64 recorded = QSettings().value("lastupdatecheck").toLongLong();
        QVERIFY(recorded >= now && recorded <= now + 5);
        QTRY_VERIFY_WITH_TIMEOUT(!launch.isChecking(), 20000);
    }

    // Nor is a release "found" a day from now taken as just found: the next launch's About asks
    {
        QSettings settings;
        settings.setValue("lastupdaterelease", "99.0");
        settings.setValue("lastupdatereleasefound", ahead);
    }
    UpdateChecker launch;
    QCOMPARE(launch.getState(), UpdateChecker::State::NotChecked);
    // (The empty window still tells of 99.0: a release found stays newer than this app)
    UpdateNotice::instance()->reset();
    QVERIFY(UpdateNotice::instance()->offersNotice());
}

void UpdateNoticeTests::notificationsOnOnlyForMissingKey()
{
    auto &settingsManager = qvApp->getSettingsManager();

    // No key: on
    setOption("updatenotifications", QVariant());
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::UpdateNotifications), true);
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::UpdateNotifications, true), true);

    // A value saved either way stays
    setOption("updatenotifications", false);
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::UpdateNotifications), false);
    setOption("updatenotifications", true);
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::UpdateNotifications), true);
}

void UpdateNoticeTests::startupCheckKeepsItsInterval()
{
    // The check at startup asks at most every 4 hours; the About window's asks any time
    UpdateChecker checker;
    const qint64 now = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
    QSettings().setValue("lastupdatecheck", now - 3 * 3600);
    checker.check(true);
    QVERIFY(!checker.isChecking());
    QCOMPARE(checker.getState(), UpdateChecker::State::NotChecked);

    // Asked anyway: the request goes out (to the closed port, so it fails)
    checker.check(false);
    QVERIFY(checker.isChecking());
    QTRY_VERIFY_WITH_TIMEOUT(!checker.isChecking(), 20000);
    QCOMPARE(checker.getState(), UpdateChecker::State::Failed);

    QSettings().setValue("lastupdatecheck", now - 5 * 3600);
    checker.check(true);
    QVERIFY(checker.isChecking());
    QTRY_VERIFY_WITH_TIMEOUT(!checker.isChecking(), 20000);
}

void UpdateNoticeTests::failedStartupCheckWaitsItsInterval()
{
    // Never checked: the startup check asks, and counts from when it asked
    QVERIFY(!QSettings().contains("lastupdatecheck"));
    const qint64 before = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
    {
        UpdateChecker launch;
        launch.check(true);
        QVERIFY(launch.isChecking());
        const qint64 asked = QSettings().value("lastupdatecheck").toLongLong();
        QVERIFY(asked >= before && asked <= before + 5);
        // It fails (the closed port)
        QTRY_VERIFY_WITH_TIMEOUT(!launch.isChecking(), 20000);
        QCOMPARE(launch.getState(), UpdateChecker::State::Failed);
    }

    // The next launch, a minute later: no request, though the last one failed
    {
        UpdateChecker launch;
        launch.check(true);
        QVERIFY(!launch.isChecking());
    }

    // A launch that quits before the answer comes counts too
    QSettings().remove("lastupdatecheck");
    {
        UpdateChecker launch;
        launch.check(true);
        QVERIFY(launch.isChecking());
    }
    {
        UpdateChecker launch;
        launch.check(true);
        QVERIFY(!launch.isChecking());
        // The About window's check asks now all the same
        launch.check(false);
        QVERIFY(launch.isChecking());
        QTRY_VERIFY_WITH_TIMEOUT(!launch.isChecking(), 20000);
    }
}

void UpdateNoticeTests::newerReleaseSurvivesARestart()
{
    // A launch finds 99.0 while a photo is open, where no notice shows (and the request went out
    // just before, as sending it records)
    QSettings().setValue("lastupdatecheck", QDateTime::currentDateTimeUtc().toSecsSinceEpoch());
    {
        TestUpdateChecker launch;
        FakeReply reply(QByteArray(R"({"tag_name":"v99.0"})"));
        launch.readReply(&reply);
        QCOMPARE(launch.getLatestVersion(), QVersionNumber(99, 0));
    }

    // The next launch, inside the interval: it doesn't ask again, and knows 99.0 at once, for the
    // About window and the empty window
    {
        UpdateChecker launch;
        launch.check(true);
        QVERIFY(!launch.isChecking());
        QCOMPARE(launch.getState(), UpdateChecker::State::Checked);
        QCOMPARE(launch.getLatestVersion(), QVersionNumber(99, 0));
        QVAboutDialog about;
        about.setUpdateState(launch.getState(), launch.getLatestVersion());
        QCOMPARE(about.versionText(),
                 QStringLiteral("Version " QV_VERSION_STRING " \u00B7 Version 99.0 is available"));
    }
    UpdateNotice::instance()->reset();
    QCOMPARE(UpdateNotice::instance()->availableVersion(), QVersionNumber(99, 0));
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(shows(noticeOf(window)));
    closeWindow(window);

    // Found 5 hours ago: the next launch asks again (About shows only the version until then), and
    // the empty window still tells of 99.0 meanwhile
    QSettings().setValue("lastupdatereleasefound",
                         QDateTime::currentDateTimeUtc().toSecsSinceEpoch() - 5 * 3600);
    {
        UpdateChecker launch;
        QCOMPARE(launch.getState(), UpdateChecker::State::NotChecked);
    }
    UpdateNotice::instance()->reset();
    QVERIFY(UpdateNotice::instance()->offersNotice());

    // Not Now to it, then a restart: still nothing
    UpdateNotice::instance()->dismiss();
    UpdateNotice::instance()->reset();
    QVERIFY(!UpdateNotice::instance()->offersNotice());

    // A release no newer than this app: nothing to tell
    QSettings().remove(UpdateNotice::dismissedKey());
    {
        TestUpdateChecker launch;
        FakeReply reply(QByteArray("{\"tag_name\":\"" QV_VERSION_STRING "\"}"));
        launch.readReply(&reply);
    }
    UpdateNotice::instance()->reset();
    QVERIFY(UpdateNotice::instance()->availableVersion().isNull());
}

void UpdateNoticeTests::newerVersionShowsNoDialog()
{
    const UpdateChecker &checker = qvApp->getUpdateChecker();

    // A check (as at startup) that finds a newer release: no dialog, the notice knows
    qputenv("BOM_TEST_UPDATE", "available:99.0");
    qvApp->checkUpdates(true);
    QVERIFY(checker.isChecking());
    QTRY_VERIFY(!checker.isChecking());
    QCOMPARE(checker.getState(), UpdateChecker::State::Checked);
    QCOMPARE(checker.getLatestVersion(), QVersionNumber(99, 0));
    QCoreApplication::processEvents();
    QTest::qWait(100);
    QWidget *dialog = visibleDialog();
    QVERIFY2(!dialog, dialog ? qPrintable(dialog->windowTitle()) : "");
    QCOMPARE(UpdateNotice::instance()->availableVersion(), QVersionNumber(99, 0));
    QVERIFY(UpdateNotice::instance()->offersNotice());

    // One that finds this very version: nothing to say
    qputenv("BOM_TEST_UPDATE", "available:" QV_VERSION_STRING);
    qvApp->checkUpdates(false);
    QTRY_VERIFY(!checker.isChecking());
    QVERIFY(UpdateNotice::instance()->availableVersion().isNull());
    QVERIFY(!UpdateNotice::instance()->offersNotice());
    QVERIFY(!visibleDialog());
}

void UpdateNoticeTests::aboutShowsWhatTheCheckFound()
{
    const UpdateChecker &checker = qvApp->getUpdateChecker();
    const QString version = QStringLiteral("Version " QV_VERSION_STRING);

    // As before: "Version %2 is available", linked to the releases page
    qputenv("BOM_TEST_UPDATE", "available:99.0");
    qvApp->checkUpdates(false);
    QTRY_VERIFY(!checker.isChecking());
    qvApp->openAboutDialog();
    QPointer<QVAboutDialog> about;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *dialog = qobject_cast<QVAboutDialog *>(widget))
            about = dialog;
    }
    QVERIFY(about);
    QCOMPARE(about->versionText(), version + QStringLiteral(" · Version 99.0 is available"));
    QVERIFY(about->versionLabel()->text().contains(QVAboutDialog::releasesUrl().toString()));

    // A later check while it is open: it follows, as before
    qputenv("BOM_TEST_UPDATE", "available:" QV_VERSION_STRING);
    qvApp->checkUpdates(false);
    QTRY_VERIFY(!checker.isChecking());
    QCOMPARE(about->versionText(), version + QStringLiteral(" · You're up to date"));
    delete about.data();
}

void UpdateNoticeTests::offerHoldsTheRowFirst()
{
    UpdateNotice::instance()->setLatestVersion(QVersionNumber(99, 0));

    // The offer to open photos with Bom stands: it has the row, the newer version waits
    useDefaultApp(false);
    controller()->check();
    QVERIFY(waitForAnswer());
    MainWindow *window = emptyWindow(QSize(760, 540));
    BomDefaultAppPrompt *prompt = promptOf(window);
    BomUpdateNotice *notice = noticeOf(window);
    QVERIFY(shows(prompt));
    QVERIFY(!shows(notice));
    const QRect promptRect = prompt->geometry();

    // Not Now to the offer: the notice takes the row, in the same place
    prompt->notNowButton()->click();
    QVERIFY(!shows(prompt));
    QVERIFY(shows(notice));
    QCOMPARE(notice->geometry().top(), promptRect.top());
    QVERIFY(qAbs(notice->geometry().center().x() - promptRect.center().x()) <= 1);
    QCOMPARE(notice->message(), QStringLiteral("A new version is out."));
    QCOMPARE(notice->actionButton()->text(), QStringLiteral("Get Version 99.0"));
    QCOMPARE(notice->notNowButton()->text(), QStringLiteral("Not Now"));
    closeWindow(window);

    // Bom already opens every photo type: nothing to offer, the notice has the row
    QSettings().remove(DefaultAppController::dismissedKey());
    controller()->refresh();
    useDefaultApp(true);
    controller()->check();
    QVERIFY(waitForAnswer());
    window = emptyWindow(QSize(760, 540));
    QVERIFY(!shows(promptOf(window)));
    QVERIFY(shows(noticeOf(window)));

    // Bom stops being the default app (another app took over): the offer takes the row back
    useDefaultApp(false);
    controller()->check();
    QVERIFY(waitForAnswer());
    QCoreApplication::processEvents();
    QVERIFY(shows(promptOf(window)));
    QVERIFY(!shows(noticeOf(window)));
    closeWindow(window);
}

void UpdateNoticeTests::waitsForTheOffersAnswer()
{
    // Until the system says whether there is an offer, the row stays the offer's: no notice that
    // would give way a moment later
    UpdateNotice::instance()->setLatestVersion(QVersionNumber(99, 0));
    openGate = std::make_shared<QSemaphore>(0);
    useDefaultApp(true, openGate);
    auto *window = new MainWindow;
    window->resize(760, 540);
    window->layout()->activate();
    window->centralWidget()->layout()->activate();
    window->findChild<BomEmptyView *>()->relayout();
    QCoreApplication::processEvents();
    QTRY_VERIFY(controller()->isChecking());
    QVERIFY(!controller()->hasAnswer());
    QVERIFY(promptOf(window)->holdsRow());
    QVERIFY(!shows(noticeOf(window)));
    QVERIFY(!shows(promptOf(window)));

    // The answer: nothing to offer, so the notice shows
    openGate->release(1000000);
    QVERIFY(waitForAnswer());
    QCoreApplication::processEvents();
    QVERIFY(!promptOf(window)->holdsRow());
    QVERIFY(shows(noticeOf(window)));
    closeWindow(window);
}

void UpdateNoticeTests::notNowUntilANewerVersion()
{
    UpdateNotice *model = UpdateNotice::instance();
    model->setLatestVersion(QVersionNumber(99, 0));
    MainWindow *window = emptyWindow(QSize(760, 540));
    BomUpdateNotice *notice = noticeOf(window);
    QVERIFY(shows(notice));

    // Not Now: gone, and remembered for that version, outside the options
    notice->notNowButton()->click();
    QVERIFY(!shows(notice));
    QCOMPARE(QSettings().value(UpdateNotice::dismissedKey()).toString(), QStringLiteral("99.0"));
    QCOMPARE(model->dismissedVersion(), QVersionNumber(99, 0));

    // Another window, and the same release found again: still nothing
    MainWindow *other = emptyWindow(QSize(760, 540));
    QVERIFY(!shows(noticeOf(other)));
    model->setLatestVersion(QVersionNumber(99, 0, 0));
    QVERIFY(!model->offersNotice());
    QVERIFY(!shows(noticeOf(other)));

    // Read again from the settings, as at the next start: still nothing
    model->reset();
    model->setLatestVersion(QVersionNumber(99, 0));
    QVERIFY(!model->offersNotice());

    // A newer release: told again, in every empty window
    model->setLatestVersion(QVersionNumber(99, 1));
    QVERIFY(model->offersNotice());
    QVERIFY(shows(notice));
    QVERIFY(shows(noticeOf(other)));
    QCOMPARE(notice->actionButton()->text(), QStringLiteral("Get Version 99.1"));

    // Restore Defaults (the options) doesn't bring the dismissed one back
    QSettings().remove("options");
    qvApp->getSettingsManager().loadSettings();
    QCOMPARE(QSettings().value(UpdateNotice::dismissedKey()).toString(), QStringLiteral("99.0"));

    closeWindow(other);
    closeWindow(window);
}

void UpdateNoticeTests::notificationsOffHidesTheNotice()
{
    UpdateNotice::instance()->setLatestVersion(QVersionNumber(99, 0));
    MainWindow *window = emptyWindow(QSize(760, 540));
    BomUpdateNotice *notice = noticeOf(window);
    QVERIFY(shows(notice));

    // "Tell me when a new version is out" off: no word, at once; on again: back
    setOption("updatenotifications", false);
    QVERIFY(!UpdateNotice::instance()->offersNotice());
    QVERIFY(!shows(notice));
    setOption("updatenotifications", true);
    QVERIFY(shows(notice));

    // A window with a photo has no guide, so no notice either
    closeWindow(window);
}

void UpdateNoticeTests::noticePlacement_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<bool>("shows");
    QTest::newRow("1440x900") << QSize(1440, 900) << true;
    QTest::newRow("760x540") << QSize(760, 540) << true;
    // Too narrow for one line: the line above the buttons
    QTest::newRow("380x600") << QSize(380, 600) << true;
    // Too short for the guide and the notice, or too narrow for the buttons side by side: the
    // guide keeps its room and the notice waits for a bigger window
    QTest::newRow("480x200") << QSize(480, 200) << false;
    QTest::newRow("200x600") << QSize(200, 600) << false;
}

void UpdateNoticeTests::noticePlacement()
{
    QFETCH(QSize, size);
    QFETCH(bool, shows);

    // As the offer's row (spec §6.9 A): under the guide, centred, clear of it
    UpdateNotice::instance()->setLatestVersion(QVersionNumber(99, 0));
    MainWindow *window = emptyWindow(size);
    auto *guide = window->findChild<BomEmptyView *>();
    BomUpdateNotice *notice = noticeOf(window);
    QCOMPARE(UpdateNoticeTests::shows(notice), shows);
    if (!shows) {
        closeWindow(window);
        return;
    }

    QWidget *host = notice->parentWidget();
    const QRect area = host->rect();
    const QRect row = notice->geometry();
    const QRect action = notice->actionButton()->geometry();
    const QRect notNow = notice->notNowButton()->geometry();
    QVERIFY(area.adjusted(16, 16, -16, -16).contains(row));
    QVERIFY(qAbs(row.center().x() - area.center().x()) <= 1);
    for (const QRect &button : { action, notNow }) {
        QVERIFY(row.contains(button));
        QCOMPARE(button.height(), int(BomNoticeRow::ButtonHeight));
    }
    QCOMPARE(action.top(), notNow.top());
    QVERIFY(notNow.left() > action.right());
    const QRect message = notice->messageRect().translated(row.topLeft());
    QVERIFY(!message.isEmpty());
    QVERIFY(!message.intersects(action));
    if (message.right() < action.left()) {
        QCOMPARE(action.left() - (message.right() + 1), int(BomNoticeRow::MessageToButton));
    } else {
        QVERIFY(message.bottom() < action.top());
        QVERIFY(qAbs(message.center().x() - row.center().x()) <= 1);
    }
    if (size.width() >= 760)
        QVERIFY(message.right() < action.left());

    QList<QRect> parts = { guide->openButton()->geometry(), guide->recentButton()->geometry() };
    for (const QRect &part : { guide->iconRect(), guide->sentenceRect(), guide->formatsRect() }) {
        if (!part.isNull())
            parts << part.translated(guide->pos());
    }
    int guideBottom = 0;
    for (const QRect &part : parts) {
        QVERIFY(!part.intersects(row));
        guideBottom = qMax(guideBottom, part.bottom());
    }
    QCOMPARE(row.top(), guideBottom + 1 + BomNoticeRow::BlockToRow);
    closeWindow(window);
}

void UpdateNoticeTests::buttonsWorkThroughTheCanvas()
{
    // Its buttons take their clicks through the canvas like the guide's pills; the line is canvas
    UpdateNotice::instance()->setLatestVersion(QVersionNumber(99, 0));
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *graphicsView = new QVGraphicsView(&host);
    layout->addWidget(graphicsView);
    auto *guide = new BomEmptyView(graphicsView);
    guide->setCanvas(graphicsView->viewport());
    host.resize(800, 600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    BomUpdateNotice *notice = guide->updateNotice();
    QVERIFY(QTest::qWaitFor([&]() { return notice->isVisible(); }, 2000));
    QWindow *window = host.windowHandle();

    const QPoint linePoint = notice->mapTo(&host, notice->messageRect().center());
    QCOMPARE(host.childAt(linePoint), graphicsView->viewport());
    const QPoint actionPoint =
            graphicsView->mapTo(&host, notice->actionButton()->geometry().center());
    QCOMPARE(host.childAt(actionPoint), graphicsView->viewport());

    // The pill: the releases page, as the About window's link; the notice stays
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, actionPoint);
    QCOMPARE(urlSpy.urls, QList<QUrl>{ QVAboutDialog::releasesUrl() });
    QVERIFY(notice->isVisible());

    // Not Now: gone
    const QPoint notNowPoint =
            graphicsView->mapTo(&host, notice->notNowButton()->geometry().center());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, notNowPoint);
    QCOMPARE(UpdateNotice::instance()->dismissedVersion(), QVersionNumber(99, 0));
    QVERIFY(!notice->isVisible());
}

void UpdateNoticeTests::koreanWords()
{
    QTranslator translator;
    if (!loadKorean(translator))
        QSKIP("No Korean catalog in this build");
    QCoreApplication::installTranslator(&translator);
    const QString message = UpdateNotice::messageText();
    const QString action = UpdateNotice::actionText(QVersionNumber(1, 1));
    const QString notNow = UpdateNotice::notNowText();
    QCoreApplication::removeTranslator(&translator);
    QCOMPARE(message, QString::fromUtf8("새 버전이 나왔어요."));
    QCOMPARE(action, QString::fromUtf8("새 버전 1.1 받기"));
    QCOMPARE(notNow, QString::fromUtf8("나중에"));
}

void UpdateNoticeTests::renderPreviews()
{
    // Off by default: BOM_UPDATENOTICE_RENDER_DIR=<folder> writes the empty window with the notice,
    // in English and Korean (the catalog the tests build, or BOM_RENDER_QM), light and dark. Run
    // with QT_FONT_DPI=72, as the design's points are pixels on macOS.
    const QString outputDir = qEnvironmentVariable("BOM_UPDATENOTICE_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_UPDATENOTICE_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    const auto save = [&](QWidget *widget, const QString &name) {
        QImage image(widget->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        widget->render(&image);
        return image.save(QDir(outputDir).filePath(name));
    };

    // Version 1.1 is out, after this 1.0
    UpdateNotice::instance()->setLatestVersion(QVersionNumber(1, 1));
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
                MainWindow *window = emptyWindow(size);
                QVERIFY(shows(noticeOf(window)));
                QVERIFY(save(window,
                             QStringLiteral("update-%1-%2-%3x%4.png")
                                     .arg(language, theme)
                                     .arg(size.width())
                                     .arg(size.height())));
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
    // Every request goes to a closed port, so no test can reach GitHub
    QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 9));
    qunsetenv("BOM_TEST_UPDATE");
    // An earlier launch found 99.0 a moment ago, and asked then: the app's checker starts from that
    // (aboutAsksEvenWhenAnEarlierLaunchFound). Named, so the settings are the app's from the start.
    QCoreApplication::setOrganizationName(QStringLiteral("dartworklabs-test"));
    QCoreApplication::setApplicationName(QStringLiteral("BomUpdateNoticeTests"));
    {
        QSettings settings;
        const qint64 now = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
        settings.setValue("lastupdatecheck", now);
        settings.setValue("lastupdaterelease", "99.0");
        settings.setValue("lastupdatereleasefound", now);
    }

    QVApplication app(argc, argv);
    UpdateNoticeTests updateNoticeTests;
    return QTest::qExec(&updateNoticeTests, argc, argv);
}

#include "tst_updatenoticetests.moc"
