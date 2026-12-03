#include <QtTest>

#include "bomcontrols.h"
#include "bomdefaultappprompt.h"
#include "bomemptyview.h"
#include "bompillbutton.h"
#include "bomsettingswindow.h"
#include "defaultapp.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"

#include <QHash>
#include <QImage>
#include <QLayout>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QTranslator>
#include <QVBoxLayout>

#include <functional>

namespace {

const QString TestApp = QStringLiteral("com.dartworklabs-test.Bom");
const QString OtherApp = QStringLiteral("com.apple.Preview");

// LaunchServices as the tests make it: which app opens each type, the types the system doesn't
// know, and the answer to each request. Every request is recorded; none reaches the system.
class FakeBackend : public DefaultAppBackend
{
public:
    QString app = TestApp;
    QHash<QString, QString> defaults;
    QSet<QString> unknownTypes;
    // What a request for the type answers; one not listed succeeds
    QHash<QString, Result> answers;
    // Keeps the answers until release() instead of giving them on the next turn of the event loop
    bool holdAnswers = false;

    QStringList requests;
    int lookups = 0;
    QList<std::function<void()>> held;

    QString appIdentifier() const override { return app; }

    bool knowsType(const QString &type) const override { return !unknownTypes.contains(type); }

    QString defaultViewer(const QString &type) const override
    {
        ++const_cast<FakeBackend *>(this)->lookups;
        return defaults.value(type, OtherApp);
    }

    void setDefaultViewer(const QString &type, const Callback &done) override
    {
        requests << type;
        Result result;
        result.ok = true;
        if (answers.contains(type))
            result = answers.value(type);
        if (result.ok)
            defaults.insert(type, app);
        const auto answer = [done, result]() { done(result); };
        if (holdAnswers)
            held << answer;
        else
            QTimer::singleShot(0, answer);
    }

    void release()
    {
        const auto answers = held;
        held.clear();
        for (const auto &answer : answers)
            answer();
    }

    // Bom opens every photo type
    void makeAllDefault()
    {
        const QStringList types = DefaultApp::photoContentTypes();
        for (const QString &type : types)
            defaults.insert(type, app);
    }
};

DefaultAppBackend::Result failure(const QString &error, bool declined = false)
{
    DefaultAppBackend::Result result;
    result.error = error;
    result.declined = declined;
    return result;
}

} // namespace

// "Open Photos with Bom" (spec §6.9): what the app asks the system, and where the Settings window
// and the empty window offer it. LaunchServices is always a stand-in here.
class DefaultAppTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void photoTypesAreConcrete();
    void testBuildsKeepTheirHandsOff();
    void candidateFromEnvironment();
    void hiddenWhenAlreadyDefault();
    void unknownTypesAreSkipped();
    void shownWhenOneTypeDiffers();
    void pressingSetsEachConcreteType();
    void promptButtonRunsTheAction();
    void failureKeepsTheRowAndSaysSo();
    void declineEndsTheRun();
    void workingDisablesTheButtons();
    void notNowIsForGood();
    void notShownWhereBomCantBeDefault();
    void windowOpenedWithPhotoNeverAsks();
    void otherAppTakesOverWhileAway();
    void promptPlacement_data();
    void promptPlacement();
    void promptClicksGoThroughTheCanvas();
    void settingsRowLooksLikeItsCards();
    void renderPreviews();

private:
    // A stand-in the controller now uses; the controller owns it
    static FakeBackend *useFake();
    static DefaultAppController *controller() { return DefaultAppController::instance(); }

    static BomSettingsWindow *openSettings();
    static void closeSettings();
    static BomRowButton *settingsRow(BomSettingsWindow *settingsWindow);
    static bool rowShows(BomSettingsWindow *settingsWindow);

    // A window that is never shown (showing it would call into Cocoa), laid out at this size
    static MainWindow *emptyWindow(const QSize &size);
    static void closeWindow(MainWindow *window);
    static BomDefaultAppPrompt *promptOf(MainWindow *window);
    static bool promptShows(MainWindow *window);

    // Waits for a run to end
    static bool waitForRun();

    static bool loadKorean(QTranslator &translator);

    QString makePhoto(const QString &name);

    QTemporaryDir dataDir;
};

FakeBackend *DefaultAppTests::useFake()
{
    auto *fake = new FakeBackend;
    controller()->setBackend(std::unique_ptr<DefaultAppBackend>(fake));
    return fake;
}

BomSettingsWindow *DefaultAppTests::openSettings()
{
    qvApp->openSettingsWindow();
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *settingsWindow = qobject_cast<BomSettingsWindow *>(widget))
            return settingsWindow;
    }
    return nullptr;
}

void DefaultAppTests::closeSettings()
{
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (qobject_cast<BomSettingsWindow *>(widget))
            widget->close();
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

BomRowButton *DefaultAppTests::settingsRow(BomSettingsWindow *settingsWindow)
{
    return settingsWindow->findChild<BomRowButton *>("defaultAppButton");
}

bool DefaultAppTests::rowShows(BomSettingsWindow *settingsWindow)
{
    BomRowButton *row = settingsRow(settingsWindow);
    return row && row->isVisibleTo(settingsWindow);
}

MainWindow *DefaultAppTests::emptyWindow(const QSize &size)
{
    auto *window = new MainWindow;
    window->resize(size);
    window->layout()->activate();
    window->centralWidget()->layout()->activate();
    // The prompt asks the system after this turn of the event loop
    QCoreApplication::processEvents();
    window->findChild<BomEmptyView *>()->relayout();
    return window;
}

void DefaultAppTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

BomDefaultAppPrompt *DefaultAppTests::promptOf(MainWindow *window)
{
    return window->findChild<BomEmptyView *>()->defaultAppPrompt();
}

bool DefaultAppTests::promptShows(MainWindow *window)
{
    BomDefaultAppPrompt *prompt = promptOf(window);
    QWidget *host = prompt->parentWidget();
    return !prompt->isHidden() && prompt->isVisibleTo(host)
            && prompt->actionButton()->isVisibleTo(host)
            && prompt->notNowButton()->isVisibleTo(host);
}

bool DefaultAppTests::waitForRun()
{
    return QTest::qWaitFor([]() { return !DefaultAppController::instance()->isWorking(); }, 5000);
}

bool DefaultAppTests::loadKorean(QTranslator &translator)
{
    QString catalog = qEnvironmentVariable("BOM_RENDER_QM");
#ifdef KO_CATALOG_QM
    if (catalog.isEmpty())
        catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    return !catalog.isEmpty() && translator.load(catalog);
}

QString DefaultAppTests::makePhoto(const QString &name)
{
    const QString folder = dataDir.filePath(QFileInfo(name).completeBaseName());
    QDir().mkpath(folder);
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(Qt::darkCyan);
    const QString path = QDir(folder).filePath(name);
    return image.save(path) ? path : QString();
}

void DefaultAppTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QVERIFY(!QSettings().fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
    // The look comes from the test, not the environment
    qunsetenv("BOM_DEFAULT_APP_POC");
    qunsetenv("BOM_TEST_ALLOW_DEFAULT_APP");
}

void DefaultAppTests::init()
{
    QSettings().remove(DefaultAppController::dismissedKey());
    controller()->refresh();
}

void DefaultAppTests::cleanup()
{
    closeSettings();
    // Back to the platform's: nothing to offer in a build without the Cocoa functions
    controller()->setBackend(createPlatformDefaultAppBackend());
    QSettings().remove(DefaultAppController::dismissedKey());
    controller()->refresh();
}

void DefaultAppTests::photoTypesAreConcrete()
{
    const QStringList types = DefaultApp::photoContentTypes();
    // The ones the spec names (§6.9), and never the broad public.image
    const QStringList named = { "public.jpeg",
                                "public.png",
                                "public.heic",
                                "public.heif",
                                "public.tiff",
                                "com.compuserve.gif",
                                "org.webmproject.webp",
                                "public.avif",
                                "public.jpeg-xl",
                                "com.microsoft.bmp",
                                "public.camera-raw-image",
                                "public.svg-image",
                                "com.adobe.photoshop-image" };
    for (const QString &type : named)
        QVERIFY2(types.contains(type), qPrintable(type));
    QVERIFY(!types.contains("public.image"));
    // Bom reads Softimage PIC, not Apple's PICT that macOS takes .pic for
    QVERIFY(!types.contains("com.apple.pict"));
    QCOMPARE(QSet<QString>(types.cbegin(), types.cend()).size(), types.size());
}

void DefaultAppTests::testBuildsKeepTheirHandsOff()
{
    // A build for manual testing changes nothing unless told to with exactly 1
    QVERIFY(DefaultApp::mayChangeDefaults(false, QByteArray()));
    QVERIFY(!DefaultApp::mayChangeDefaults(true, QByteArray()));
    QVERIFY(!DefaultApp::mayChangeDefaults(true, "0"));
    QVERIFY(!DefaultApp::mayChangeDefaults(true, "yes"));
    QVERIFY(DefaultApp::mayChangeDefaults(true, "1"));

    // These tests are built as one (QV_TEST_IDENTITY)
    QVERIFY(!DefaultApp::mayChangeDefaults());
    qputenv("BOM_TEST_ALLOW_DEFAULT_APP", "1");
    QVERIFY(DefaultApp::mayChangeDefaults());
    qunsetenv("BOM_TEST_ALLOW_DEFAULT_APP");
    QVERIFY(!DefaultApp::mayChangeDefaults());
}

void DefaultAppTests::candidateFromEnvironment()
{
    using Candidate = BomDefaultAppPrompt::Candidate;
    QCOMPARE(BomDefaultAppPrompt::candidateFrom(false, "B"), Candidate::Row);
    QCOMPARE(BomDefaultAppPrompt::candidateFrom(true, QByteArray()), Candidate::Row);
    QCOMPARE(BomDefaultAppPrompt::candidateFrom(true, "A"), Candidate::Row);
    QCOMPARE(BomDefaultAppPrompt::candidateFrom(true, "B"), Candidate::Card);
    QCOMPARE(BomDefaultAppPrompt::candidateFrom(true, " b "), Candidate::Card);

    // A new window reads it (these tests are built for manual testing)
    qputenv("BOM_DEFAULT_APP_POC", "B");
    MainWindow *window = emptyWindow(QSize(760, 540));
    QCOMPARE(promptOf(window)->candidate(), Candidate::Card);
    closeWindow(window);
    qunsetenv("BOM_DEFAULT_APP_POC");
    window = emptyWindow(QSize(760, 540));
    QCOMPARE(promptOf(window)->candidate(), Candidate::Row);
    closeWindow(window);
}

void DefaultAppTests::hiddenWhenAlreadyDefault()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    // The system may give the identifier in another case
    fake->defaults.insert("public.png", TestApp.toUpper());

    QVERIFY(controller()->typesToChange().isEmpty());
    QVERIFY(!controller()->offersAction());
    QVERIFY(!controller()->offersPrompt());

    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    QVERIFY(!rowShows(settingsWindow));
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(!promptShows(window));

    // Pressing nothing asks nothing
    controller()->makeDefault();
    QVERIFY(!controller()->isWorking());
    QVERIFY(fake->requests.isEmpty());
    closeWindow(window);
}

void DefaultAppTests::unknownTypesAreSkipped()
{
    // macOS 12 has no AVIF or JPEG XL type: those don't keep the offer up, nor get asked for
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->unknownTypes = { "public.avif", "public.jpeg-xl" };
    fake->defaults.insert("public.avif", OtherApp);
    fake->defaults.insert("public.jpeg-xl", QString());
    QVERIFY(!controller()->offersAction());

    fake->defaults.insert("public.heic", OtherApp);
    controller()->refresh();
    QCOMPARE(controller()->typesToChange(), QStringList("public.heic"));
    controller()->makeDefault();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests, QStringList("public.heic"));
    QVERIFY(!controller()->offersAction());
}

void DefaultAppTests::shownWhenOneTypeDiffers()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->defaults.insert("public.png", OtherApp);

    QCOMPARE(controller()->typesToChange(), QStringList("public.png"));
    QVERIFY(controller()->offersAction());
    QVERIFY(controller()->offersPrompt());

    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(rowShows(settingsWindow));
    BomRowButton *row = settingsRow(settingsWindow);
    QCOMPARE(row->text(), QString("Open Photos with Bom"));
    QCOMPARE(row->accessibleName(), row->text());
    // Why the row is there, muted on the right
    QCOMPARE(row->trailingText(), QString("Photos open in another app."));
    QCOMPARE(row->accessibleDescription(), row->trailingText());
    QVERIFY(row->isEnabled());

    for (const auto candidate :
         { BomDefaultAppPrompt::Candidate::Row, BomDefaultAppPrompt::Candidate::Card }) {
        MainWindow *window = emptyWindow(QSize(760, 540));
        BomDefaultAppPrompt *prompt = promptOf(window);
        prompt->setCandidate(candidate);
        QVERIFY(promptShows(window));
        QCOMPARE(prompt->message(), QString("Photos open in another app."));
        QCOMPARE(prompt->actionButton()->text(), QString("Open Photos with Bom"));
        QCOMPARE(prompt->notNowButton()->text(), QString("Not Now"));
        QCOMPARE(prompt->accessibleName(), prompt->message());
        QVERIFY(prompt->actionButton()->focusPolicy() & Qt::TabFocus);
        QVERIFY(prompt->notNowButton()->focusPolicy() & Qt::TabFocus);
        closeWindow(window);
    }
    // No request until pressed
    QVERIFY(fake->requests.isEmpty());
}

void DefaultAppTests::pressingSetsEachConcreteType()
{
    FakeBackend *fake = useFake();
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(rowShows(settingsWindow));
    const int heightWithRow = settingsWindow->height();
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(promptShows(window));

    settingsRow(settingsWindow)->click();
    QVERIFY(controller()->isWorking());
    QVERIFY(waitForRun());

    // Every concrete type, one at a time in the list's order, and never public.image
    QCOMPARE(fake->requests, DefaultApp::photoContentTypes());
    QVERIFY(!fake->requests.contains("public.image"));

    // Bom opens them all now: the row and the prompt go, and the window closes up under the
    // switches card
    QVERIFY(!controller()->offersAction());
    QVERIFY(!rowShows(settingsWindow));
    QVERIFY(settingsWindow->height() < heightWithRow);
    QCOMPARE(heightWithRow - settingsWindow->height(), BomControls::RowHeight + 14);
    QCOMPARE(settingsWindow->minimumSize(), settingsWindow->maximumSize());
    QVERIFY(!promptShows(window));
    closeWindow(window);
}

void DefaultAppTests::promptButtonRunsTheAction()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->defaults.insert("public.jpeg", OtherApp);
    fake->defaults.insert("org.webmproject.webp", OtherApp);
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(promptShows(window));
    promptOf(window)->actionButton()->click();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests, QStringList({ "public.jpeg", "org.webmproject.webp" }));
    QVERIFY(!promptShows(window));
    closeWindow(window);
}

void DefaultAppTests::failureKeepsTheRowAndSaysSo()
{
    FakeBackend *fake = useFake();
    fake->answers.insert("public.heic", failure("The operation couldn't be completed."));
    fake->answers.insert("public.svg-image", failure("The operation couldn't be completed."));
    BomSettingsWindow *settingsWindow = openSettings();
    MainWindow *window = emptyWindow(QSize(760, 540));

    settingsRow(settingsWindow)->click();
    QVERIFY(waitForRun());
    // A failure doesn't stop the others
    QCOMPARE(fake->requests, DefaultApp::photoContentTypes());
    QCOMPARE(controller()->typesToChange(), QStringList({ "public.heic", "public.svg-image" }));

    // Both places stay, and say what is left
    const QString two = QStringLiteral("2 photo types still open in another app.");
    QCOMPARE(controller()->statusText(), two);
    QVERIFY(rowShows(settingsWindow));
    QVERIFY(settingsRow(settingsWindow)->isEnabled());
    QCOMPARE(settingsRow(settingsWindow)->trailingText(), two);
    QCOMPARE(settingsRow(settingsWindow)->toolTip(), two);
    QVERIFY(promptShows(window));
    QCOMPARE(promptOf(window)->message(), two);
    QVERIFY(promptOf(window)->actionButton()->isEnabled());

    // Trying again asks only for what is left; one more goes through
    fake->requests.clear();
    fake->answers.remove("public.heic");
    settingsRow(settingsWindow)->click();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests, QStringList({ "public.heic", "public.svg-image" }));
    QCOMPARE(controller()->statusText(), QString("1 photo type still opens in another app."));
    QCOMPARE(promptOf(window)->message(), controller()->statusText());

    // Fixed elsewhere (Finder's Get Info): the next look finds nothing left
    fake->defaults.insert("public.svg-image", TestApp);
    controller()->refresh();
    QVERIFY(!controller()->offersAction());
    QVERIFY(controller()->statusText().isEmpty());
    QVERIFY(!rowShows(settingsWindow));
    QVERIFY(!promptShows(window));
    closeWindow(window);
}

void DefaultAppTests::declineEndsTheRun()
{
    // macOS asked the user about PNG, who kept the other app: the rest isn't asked
    FakeBackend *fake = useFake();
    fake->answers.insert("public.png", failure("The user declined.", true));
    controller()->makeDefault();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests, QStringList({ "public.jpeg", "public.heic", "public.png" }));
    const int left = DefaultApp::photoContentTypes().size() - 2;
    QCOMPARE(controller()->typesToChange().size(), left);
    QCOMPARE(controller()->statusText(),
             QStringLiteral("%1 photo types still open in another app.").arg(left));
    QVERIFY(controller()->offersAction());
}

void DefaultAppTests::workingDisablesTheButtons()
{
    FakeBackend *fake = useFake();
    fake->holdAnswers = true;
    BomSettingsWindow *settingsWindow = openSettings();
    MainWindow *window = emptyWindow(QSize(760, 540));
    QSignalSpy changes(controller(), &DefaultAppController::changed);

    promptOf(window)->actionButton()->click();
    QVERIFY(controller()->isWorking());
    QVERIFY(changes.count() >= 1);
    QVERIFY(!settingsRow(settingsWindow)->isEnabled());
    QVERIFY(!promptOf(window)->actionButton()->isEnabled());
    // Still there while the system answers (and maybe asks the user), and nothing blocks
    QVERIFY(rowShows(settingsWindow));
    QVERIFY(promptShows(window));
    QCOMPARE(fake->requests.size(), 1);
    // Pressing again meanwhile starts nothing
    controller()->makeDefault();
    settingsRow(settingsWindow)->click();
    QCOMPARE(fake->requests.size(), 1);

    // One answer at a time, until the last
    while (controller()->isWorking()) {
        QVERIFY(!fake->held.isEmpty());
        fake->release();
    }
    QCOMPARE(fake->requests, DefaultApp::photoContentTypes());
    QVERIFY(!rowShows(settingsWindow));
    QVERIFY(!promptShows(window));

    // An answer that comes after a new backend replaced the old one changes nothing
    FakeBackend *late = useFake();
    late->holdAnswers = true;
    controller()->makeDefault();
    QCOMPARE(late->requests.size(), 1);
    FakeBackend *next = useFake();
    late->release();
    QVERIFY(!controller()->isWorking());
    QVERIFY(next->requests.isEmpty());
    closeWindow(window);
}

void DefaultAppTests::notNowIsForGood()
{
    useFake();
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(promptShows(window));
    MainWindow *second = emptyWindow(QSize(760, 540));
    QVERIFY(promptShows(second));

    promptOf(window)->notNowButton()->click();
    QVERIFY(controller()->isPromptDismissed());
    QVERIFY(!controller()->offersPrompt());
    // Gone from every window, and stored
    QVERIFY(!promptShows(window));
    QVERIFY(!promptShows(second));
    QCOMPARE(QSettings().value(DefaultAppController::dismissedKey()).toBool(), true);

    // A new window doesn't ask either
    MainWindow *third = emptyWindow(QSize(1440, 900));
    QVERIFY(!promptShows(third));

    // Nor after a restart: the settings read again, or a new controller
    controller()->refresh();
    QVERIFY(controller()->isPromptDismissed());
    MainWindow *fourth = emptyWindow(QSize(760, 540));
    QVERIFY(!promptShows(fourth));
    {
        DefaultAppController restarted(std::unique_ptr<DefaultAppBackend>(new FakeBackend));
        QVERIFY(restarted.isPromptDismissed());
        QVERIFY(restarted.offersAction());
        QVERIFY(!restarted.offersPrompt());
    }

    // Settings keeps offering it: Not Now was about the empty window
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(rowShows(settingsWindow));
    for (MainWindow *each : { window, second, third, fourth })
        closeWindow(each);
}

void DefaultAppTests::notShownWhereBomCantBeDefault()
{
    // The platform's backend in a build without the Cocoa functions, as on Linux and Windows
    controller()->setBackend(createPlatformDefaultAppBackend());
    QVERIFY(!controller()->offersAction());
    QVERIFY(!controller()->offersPrompt());
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(!rowShows(settingsWindow));
    MainWindow *window = emptyWindow(QSize(1440, 900));
    QVERIFY(!promptShows(window));
    controller()->makeDefault();
    QVERIFY(!controller()->isWorking());
    closeWindow(window);

    // A program outside an app bundle has no identifier: nothing either
    FakeBackend *fake = useFake();
    fake->app.clear();
    controller()->refresh();
    QVERIFY(!controller()->offersAction());
    controller()->makeDefault();
    QVERIFY(fake->requests.isEmpty());
}

void DefaultAppTests::windowOpenedWithPhotoNeverAsks()
{
    FakeBackend *fake = useFake();
    const QString photo = makePhoto("opened.png");
    QVERIFY(!photo.isEmpty());

    // As the app opens a photo from Finder: the window, then the photo, before the event loop
    auto *window = new MainWindow;
    QVGraphicsView *view = window->findChild<QVGraphicsView *>();
    QVERIFY(view);
    window->openFile(photo);
    QCoreApplication::processEvents();
    QCOMPARE(fake->lookups, 0);
    QVERIFY(!controller()->hasAnswer());
    QVERIFY(!promptShows(window));
    QTest::qWait(50);
    closeWindow(window);
    QCOMPARE(fake->lookups, 0);

    // An empty window asks once it is up (laid out here, as it is never shown)
    auto *empty = new MainWindow;
    empty->resize(760, 540);
    empty->layout()->activate();
    empty->centralWidget()->layout()->activate();
    empty->findChild<BomEmptyView *>()->relayout();
    QCOMPARE(fake->lookups, 0);
    QVERIFY(!promptShows(empty));
    QVERIFY(QTest::qWaitFor([&]() { return promptShows(empty); }, 2000));
    QVERIFY(fake->lookups >= DefaultApp::photoContentTypes().size());
    closeWindow(empty);
}

void DefaultAppTests::otherAppTakesOverWhileAway()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(!rowShows(settingsWindow));

    // Another app made itself the JPEG viewer; Bom looks again when it comes to the front
    fake->defaults.insert("public.jpeg", OtherApp);
    QSignalSpy changes(controller(), &DefaultAppController::changed);
    emit qApp->applicationStateChanged(Qt::ApplicationInactive);
    emit qApp->applicationStateChanged(Qt::ApplicationActive);
    QCOMPARE(changes.count(), 1);
    QVERIFY(rowShows(settingsWindow));

    // Nothing new: no change signalled
    emit qApp->applicationStateChanged(Qt::ApplicationActive);
    QCOMPARE(changes.count(), 1);
}

void DefaultAppTests::promptPlacement_data()
{
    QTest::addColumn<int>("candidate");
    QTest::addColumn<QSize>("size");
    QTest::addColumn<bool>("shows");
    for (const int candidate : { 0, 1 }) {
        const char *name = candidate == 0 ? "A" : "B";
        QTest::newRow(qPrintable(QStringLiteral("%1 1440x900").arg(name)))
                << candidate << QSize(1440, 900) << true;
        QTest::newRow(qPrintable(QStringLiteral("%1 760x540").arg(name)))
                << candidate << QSize(760, 540) << true;
        // Too narrow for one line: the line above the buttons
        QTest::newRow(qPrintable(QStringLiteral("%1 480x600").arg(name)))
                << candidate << QSize(480, 600) << true;
        // Too short for the guide and the prompt, or too narrow for the buttons side by side: the
        // guide keeps its room and the prompt waits for a bigger window
        QTest::newRow(qPrintable(QStringLiteral("%1 480x300").arg(name)))
                << candidate << QSize(480, 300) << false;
        QTest::newRow(qPrintable(QStringLiteral("%1 240x600").arg(name)))
                << candidate << QSize(240, 600) << false;
    }
}

void DefaultAppTests::promptPlacement()
{
    QFETCH(int, candidate);
    QFETCH(QSize, size);
    QFETCH(bool, shows);

    useFake();
    MainWindow *window = emptyWindow(size);
    auto *guide = window->findChild<BomEmptyView *>();
    BomDefaultAppPrompt *prompt = promptOf(window);
    prompt->setCandidate(candidate == 0 ? BomDefaultAppPrompt::Candidate::Row
                                        : BomDefaultAppPrompt::Candidate::Card);
    guide->relayout();
    QCOMPARE(promptShows(window), shows);
    if (!shows) {
        closeWindow(window);
        return;
    }

    QWidget *host = prompt->parentWidget();
    const QRect area = host->rect();
    const QRect promptRect = prompt->geometry();
    const QRect action = prompt->actionButton()->geometry();
    const QRect notNow = prompt->notNowButton()->geometry();
    // Inside the window with room to spare, centred across
    QVERIFY(area.adjusted(16, 16, -16, -16).contains(promptRect));
    QVERIFY(qAbs(promptRect.center().x() - area.center().x()) <= 1);
    // The buttons inside the prompt, 28 high, on the line's middle or under it
    for (const QRect &button : { action, notNow }) {
        QVERIFY(promptRect.contains(button));
        QCOMPARE(button.height(), int(BomDefaultAppPrompt::ButtonHeight));
    }
    QCOMPARE(action.top(), notNow.top());
    QVERIFY(notNow.left() > action.right());
    const QRect message = prompt->messageRect().translated(promptRect.topLeft());
    QVERIFY(!message.isEmpty());
    QVERIFY(!message.intersects(action));
    // One line where it fits, else the line above the buttons, both centred
    if (message.right() < action.left()) {
        QCOMPARE(action.left() - (message.right() + 1), int(BomDefaultAppPrompt::MessageToButton));
    } else {
        QVERIFY(message.bottom() < action.top());
        QVERIFY(qAbs(message.center().x() - promptRect.center().x()) <= 1);
        QVERIFY(qAbs((action.left() + notNow.right()) / 2 - promptRect.center().x()) <= 1);
    }
    if (size.width() >= 760)
        QVERIFY(message.right() < action.left());

    // Clear of everything the guide shows
    QList<QRect> parts = { guide->openButton()->geometry(), guide->recentButton()->geometry() };
    for (const QRect &part : { guide->iconRect(), guide->sentenceRect(), guide->formatsRect() }) {
        if (!part.isNull())
            parts << part.translated(guide->pos());
    }
    for (const QRect &part : parts)
        QVERIFY(!part.intersects(promptRect));
    int guideBottom = 0;
    for (const QRect &part : parts)
        guideBottom = qMax(guideBottom, part.bottom());

    if (candidate == 0) {
        // A: a quiet row 28 under the guide
        QCOMPARE(promptRect.top(), guideBottom + 1 + BomDefaultAppPrompt::BlockToRow);
    } else {
        // B: a card 20 above the bottom
        QCOMPARE(promptRect.bottom(), area.bottom() - BomDefaultAppPrompt::CardBottomMargin);
        QVERIFY(promptRect.top() >= guideBottom + 1 + BomDefaultAppPrompt::Clearance);
    }
    closeWindow(window);
}

void DefaultAppTests::promptClicksGoThroughTheCanvas()
{
    // The prompt's buttons take their clicks through the canvas like the guide's pills; the line
    // and the card's blank parts are canvas
    useFake();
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
    BomDefaultAppPrompt *prompt = guide->defaultAppPrompt();
    prompt->setCandidate(BomDefaultAppPrompt::Candidate::Card);
    QVERIFY(QTest::qWaitFor([&]() { return prompt->isVisible(); }, 2000));
    QWindow *window = host.windowHandle();

    const QPoint linePoint = prompt->mapTo(&host, prompt->messageRect().center());
    QCOMPARE(host.childAt(linePoint), graphicsView->viewport());
    const QPoint notNowPoint =
            graphicsView->mapTo(&host, prompt->notNowButton()->geometry().center());
    QCOMPARE(host.childAt(notNowPoint), graphicsView->viewport());

    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, notNowPoint);
    QVERIFY(controller()->isPromptDismissed());
    QVERIFY(!prompt->isVisible());
}

void DefaultAppTests::settingsRowLooksLikeItsCards()
{
    useFake();
    BomSettingsWindow *settingsWindow = openSettings();
    BomRowButton *row = settingsRow(settingsWindow);
    QVERIFY(rowShows(settingsWindow));
    // A card row like Advanced Settings', 14 above it, the same width
    auto *advanced = settingsWindow->findChild<BomRowButton *>("advancedButton");
    QCOMPARE(row->height(), BomControls::RowHeight);
    QCOMPARE(row->font().pointSizeF(), 13.0);
    QCOMPARE(row->mapTo(settingsWindow, QPoint()).x(), advanced->x());
    QCOMPARE(row->width(), advanced->width());
    QCOMPARE(advanced->y() - (row->mapTo(settingsWindow, QPoint()).y() + row->height()), 14);
    QVERIFY(!row->isDefault());
    QVERIFY(!row->autoDefault());

    // Tab reaches it between the switches and Advanced Settings
    QWidget *next = row->nextInFocusChain();
    while (next && (!(next->focusPolicy() & Qt::TabFocus) || !next->isVisibleTo(settingsWindow)))
        next = next->nextInFocusChain();
    QCOMPARE(next, advanced);
}

void DefaultAppTests::renderPreviews()
{
    // Off by default: BOM_DEFAULTAPP_RENDER_DIR=<folder> writes both candidates of the empty window
    // and the Settings row, in English and Korean (the catalog the tests build, or BOM_RENDER_QM)
    const QString outputDir = qEnvironmentVariable("BOM_DEFAULTAPP_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_DEFAULTAPP_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    const auto save = [&](QWidget *widget, const QString &name) {
        QImage image(widget->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        widget->render(&image);
        return image.save(QDir(outputDir).filePath(name));
    };
    const auto setAppearance = [](int appearance) {
        {
            QSettings settings;
            settings.beginGroup("options");
            settings.setValue("appearance", appearance);
        }
        qvApp->getSettingsManager().loadSettings();
    };

    for (const QString &language : { QStringLiteral("en"), QStringLiteral("ko") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            if (!loadKorean(translator))
                continue;
            QCoreApplication::installTranslator(&translator);
        }
        for (const int appearance : { 1, 2 }) {
            setAppearance(appearance);
            const QString theme = appearance == 1 ? "light" : "dark";
            for (const QSize &size : { QSize(1440, 900), QSize(760, 540) }) {
                for (const QString &candidate : { QStringLiteral("A"), QStringLiteral("B") }) {
                    useFake();
                    MainWindow *window = emptyWindow(size);
                    promptOf(window)->setCandidate(candidate == QLatin1String("A")
                                                           ? BomDefaultAppPrompt::Candidate::Row
                                                           : BomDefaultAppPrompt::Candidate::Card);
                    window->findChild<BomEmptyView *>()->relayout();
                    QVERIFY(promptShows(window));
                    QVERIFY(save(window,
                                 QStringLiteral("empty-%1-%2-%3-%4x%5.png")
                                         .arg(candidate, language, theme)
                                         .arg(size.width())
                                         .arg(size.height())));
                    // After a run that left two types, at the usual size
                    if (size.width() == 760) {
                        FakeBackend *fake = useFake();
                        fake->answers.insert("public.heic", failure("no"));
                        fake->answers.insert("public.svg-image", failure("no"));
                        controller()->makeDefault();
                        QVERIFY(waitForRun());
                        window->findChild<BomEmptyView *>()->relayout();
                        QVERIFY(save(window,
                                     QStringLiteral("empty-%1-%2-%3-760x540-left.png")
                                             .arg(candidate, language, theme)));
                    }
                    closeWindow(window);
                }
            }

            // Settings with the row, and after a run that left two types
            useFake();
            BomSettingsWindow *settingsWindow = openSettings();
            QCoreApplication::processEvents();
            QVERIFY(save(settingsWindow,
                         QStringLiteral("settings-%1-%2.png").arg(language, theme)));
            closeSettings();
            FakeBackend *fake = useFake();
            fake->answers.insert("public.heic", failure("no"));
            fake->answers.insert("public.svg-image", failure("no"));
            controller()->makeDefault();
            QVERIFY(waitForRun());
            settingsWindow = openSettings();
            QCoreApplication::processEvents();
            QVERIFY(save(settingsWindow,
                         QStringLiteral("settings-%1-%2-left.png").arg(language, theme)));
            closeSettings();
            // And without it, once Bom opens every type
            fake = useFake();
            fake->makeAllDefault();
            settingsWindow = openSettings();
            QCoreApplication::processEvents();
            QVERIFY(save(settingsWindow,
                         QStringLiteral("settings-%1-%2-default.png").arg(language, theme)));
            closeSettings();
        }
        if (language == QLatin1String("ko"))
            QCoreApplication::removeTranslator(&translator);
    }
    setAppearance(0);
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
    DefaultAppTests defaultAppTests;
    return QTest::qExec(&defaultAppTests, argc, argv);
}

#include "tst_defaultapptests.moc"
