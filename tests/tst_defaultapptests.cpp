#include <QtTest>

#include "bomcontrols.h"
#include "bomdefaultappprompt.h"
#include "bomemptyview.h"
#include "bompillbutton.h"
#include "bomsettingswindow.h"
#include "bomtheme.h"
#include "defaultapp.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QMutex>
#include <QPushButton>
#include <QSemaphore>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTranslator>
#include <QVBoxLayout>
#include <QtMath>

#include <functional>

namespace {

const QString TestApp = QStringLiteral("com.dartworklabs-test.Bom");
const QString OtherApp = QStringLiteral("com.apple.Preview");

// LaunchServices as the tests make it: which app opens each type, the types the system doesn't
// know, and the answer to each request. Every question and request is recorded; none reaches the
// system. Questions and requests come from the controller's worker thread, so everything is locked.
class FakeBackend : public DefaultAppBackend
{
public:
    // Keeps the answers to requests until release() instead of giving them on the next turn of
    // the main event loop
    void setHoldAnswers(bool hold)
    {
        QMutexLocker locker(&mutex);
        holdAnswers = hold;
    }

    // The requests so far, in order
    QStringList requests() const
    {
        QMutexLocker locker(&mutex);
        return requestList;
    }

    void clearRequests()
    {
        QMutexLocker locker(&mutex);
        requestList.clear();
    }

    int heldCount() const
    {
        QMutexLocker locker(&mutex);
        return held.size();
    }

    // Gives the held answers now, on the calling (main) thread
    void release()
    {
        for (const auto &answer : takeHeld())
            answer();
    }

    QList<std::function<void()>> takeHeld()
    {
        QMutexLocker locker(&mutex);
        const auto answers = held;
        held.clear();
        return answers;
    }

    // The threads requests were made on
    QSet<QThread *> requestThreads() const
    {
        QMutexLocker locker(&mutex);
        return setterThreads;
    }

    // How many checks had begun at each request
    QList<int> scansAtEachRequest() const
    {
        QMutexLocker locker(&mutex);
        return scansAtRequests;
    }

    void setApp(const QString &identifier)
    {
        QMutexLocker locker(&mutex);
        app = identifier;
    }

    void setDefault(const QString &type, const QString &identifier)
    {
        QMutexLocker locker(&mutex);
        defaults.insert(type, identifier);
    }

    void setUnknown(const QStringList &types)
    {
        QMutexLocker locker(&mutex);
        unknownTypes = QSet<QString>(types.cbegin(), types.cend());
    }

    // What a request for the type answers; one not listed succeeds
    void setAnswer(const QString &type, const Result &result)
    {
        QMutexLocker locker(&mutex);
        answers.insert(type, result);
    }

    void clearAnswer(const QString &type)
    {
        QMutexLocker locker(&mutex);
        answers.remove(type);
    }

    // Bom opens every photo type
    void makeAllDefault()
    {
        const QStringList types = DefaultApp::photoContentTypes();
        for (const QString &type : types)
            setDefault(type, TestApp);
    }

    // While set, each lookup waits for the gate, which the lookup shares, so it outlives the test
    void setGate(const std::shared_ptr<QSemaphore> &newGate)
    {
        QMutexLocker locker(&mutex);
        gate = newGate;
    }

    int lookupCount() const
    {
        QMutexLocker locker(&mutex);
        return lookups;
    }

    QStringList lookedUp() const
    {
        QMutexLocker locker(&mutex);
        return lookedUpTypes;
    }

    // The threads the three questions were asked on
    QSet<QThread *> questionThreads() const
    {
        QMutexLocker locker(&mutex);
        return threads;
    }

    // How many checks have begun (each asks for the app's identifier first)
    int scanCount() const
    {
        QMutexLocker locker(&mutex);
        return scans;
    }

    // A check reads the defaults as they were when it began, as a LaunchServices read that started
    // before a change wouldn't see it
    QString appIdentifier() const override
    {
        QMutexLocker locker(&mutex);
        threads.insert(QThread::currentThread());
        snapshots.insert(QThread::currentThread(), defaults);
        ++scans;
        return app;
    }

    bool knowsType(const QString &type) const override
    {
        QMutexLocker locker(&mutex);
        threads.insert(QThread::currentThread());
        return !unknownTypes.contains(type);
    }

    QString defaultViewer(const QString &type) const override
    {
        std::shared_ptr<QSemaphore> waitFor;
        {
            QMutexLocker locker(&mutex);
            threads.insert(QThread::currentThread());
            ++lookups;
            lookedUpTypes << type;
            waitFor = gate;
        }
        if (waitFor)
            waitFor->acquire();
        QMutexLocker locker(&mutex);
        return snapshots.value(QThread::currentThread(), defaults).value(type, OtherApp);
    }

    // On the worker; the answer comes on the main thread, as LaunchServices' does
    void setDefaultViewer(const QString &type, const Callback &done) override
    {
        Result result;
        result.ok = true;
        QMutexLocker locker(&mutex);
        setterThreads.insert(QThread::currentThread());
        requestList << type;
        scansAtRequests << scans;
        if (answers.contains(type))
            result = answers.value(type);
        if (result.ok)
            defaults.insert(type, app);
        const auto give = [done, result]() { done(result); };
        if (holdAnswers) {
            held << give;
            return;
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), give, Qt::QueuedConnection);
    }

private:
    mutable QMutex mutex;
    bool holdAnswers = false;
    QList<std::function<void()>> held;
    QStringList requestList;
    QSet<QThread *> setterThreads;
    QList<int> scansAtRequests;
    QString app = TestApp;
    QHash<QString, QString> defaults;
    QSet<QString> unknownTypes;
    QHash<QString, Result> answers;
    std::shared_ptr<QSemaphore> gate;
    mutable int lookups = 0;
    mutable int scans = 0;
    mutable QHash<QThread *, QHash<QString, QString>> snapshots;
    mutable QStringList lookedUpTypes;
    mutable QSet<QThread *> threads;
};

// Runs its function when the scope ends however it ends, a failed check included
class ScopeExit
{
public:
    explicit ScopeExit(std::function<void()> function) : function(std::move(function)) { }
    ~ScopeExit() { function(); }
    ScopeExit(const ScopeExit &) = delete;
    ScopeExit &operator=(const ScopeExit &) = delete;

private:
    std::function<void()> function;
};

// A gate for the fake's lookups, opened for good when the test's scope ends, so no worker is left
// waiting on it whatever the test did
struct Gate
{
    std::shared_ptr<QSemaphore> semaphore = std::make_shared<QSemaphore>();
    ScopeExit opener{ [semaphore = semaphore]() { semaphore->release(1000000); } };

    void open() { semaphore->release(1000000); }
};

// Waits without letting the GUI thread take any event, so answers posted to it stay queued
bool sleepUntil(const std::function<bool()> &condition, int msecs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition()) {
        if (timer.elapsed() > msecs)
            return false;
        QTest::qSleep(5);
    }
    return true;
}

DefaultAppBackend::Result failure(const QString &error, bool declined = false)
{
    DefaultAppBackend::Result result;
    result.error = error;
    result.declined = declined;
    return result;
}

// WCAG 2 contrast ratio of two opaque colours
qreal contrast(const QColor &first, const QColor &second)
{
    const auto luminance = [](const QColor &color) {
        const auto linear = [](qreal c) {
            return c <= 0.04045 ? c / 12.92 : qPow((c + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
                + 0.0722 * linear(color.blueF());
    };
    const qreal a = luminance(first);
    const qreal b = luminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

// The colour in a rectangle of the image (device pixels) least like the background: the text's
QColor stemColor(const QImage &image, const QRect &deviceRect, const QColor &background)
{
    QColor stem = background;
    int best = -1;
    const QRect area = deviceRect.intersected(image.rect());
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            const QColor color = image.pixelColor(x, y);
            const int distance = qAbs(color.red() - background.red())
                    + qAbs(color.green() - background.green())
                    + qAbs(color.blue() - background.blue());
            if (distance > best) {
                best = distance;
                stem = color;
            }
        }
    }
    return stem;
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

    void photoTypesAreTheOwnersList();
    void testBuildsKeepTheirHandsOff();
    void hiddenWhenAlreadyDefault();
    void unknownTypesAreSkipped();
    void rawIsAskedPerCamera();
    void lookupsStayOffTheGuiThread();
    void checksAreSerializedAndCoalesced();
    void clickDuringRefreshRunsTheFreshList();
    void quitDoesNotWaitForAHungRead();
    void answerOnItsWayIsDroppedAtQuit();
    void jobQueuedBeforeQuitDoesNotStart();
    void clickBeforeACheckBeginsUsesIt();
    void settingsUsesTheLastAnswer();
    void settingsWithoutAnAnswerAddsTheCardLater();
    void warmsUpAfterTheFirstPaint();
    void shownWhenOneTypeDiffers();
    void pressingSetsEachConcreteType();
    void promptButtonRunsTheAction();
    void failureKeepsTheCardAndSaysSo();
    void declineEndsTheRun();
    void workingDisablesTheButtons();
    void notNowIsForGood();
    void notNowReadsOnCustomBackground();
    void notShownWhereBomCantBeDefault();
    void windowOpenedWithPhotoNeverAsks();
    void otherAppTakesOverWhileAway();
    void promptPlacement_data();
    void promptPlacement();
    void promptClicksGoThroughTheCanvas();
    void settingsCardLooksLikeItsCards();
    void renderPreviews();

private:
    // A stand-in the controller now uses; the controller owns it
    static FakeBackend *useFake();
    static DefaultAppController *controller() { return DefaultAppController::instance(); }

    // Waits for the answer to the checks on the way
    static bool waitForAnswer();
    // Checks again and waits for the answer
    static bool recheck();
    // Waits for a run to end
    static bool waitForRun();

    static BomSettingsWindow *openSettings();
    static BomSettingsWindow *findSettings();
    // Checks again and waits until the fake's scan has begun
    static bool recheckStarted(FakeBackend *fake);
    static void closeSettings();
    static QPushButton *settingsButton(BomSettingsWindow *settingsWindow);
    static QLabel *settingsLabel(BomSettingsWindow *settingsWindow);
    static bool cardShows(BomSettingsWindow *settingsWindow);

    // A window that is never shown (showing it would call into Cocoa), laid out at this size, once
    // its first check is answered
    static MainWindow *emptyWindow(const QSize &size);
    static void closeWindow(MainWindow *window);
    static BomDefaultAppPrompt *promptOf(MainWindow *window);
    static bool promptShows(MainWindow *window);
    static void setOption(const QString &key, const QVariant &value);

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

bool DefaultAppTests::waitForAnswer()
{
    return QTest::qWaitFor(
            []() {
                auto *controller = DefaultAppController::instance();
                return controller->hasAnswer() && !controller->isChecking();
            },
            5000);
}

bool DefaultAppTests::recheck()
{
    controller()->check();
    return waitForAnswer();
}

bool DefaultAppTests::waitForRun()
{
    return QTest::qWaitFor([]() { return !DefaultAppController::instance()->isWorking(); }, 5000);
}

BomSettingsWindow *DefaultAppTests::findSettings()
{
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *settingsWindow = qobject_cast<BomSettingsWindow *>(widget))
            return settingsWindow;
    }
    return nullptr;
}

BomSettingsWindow *DefaultAppTests::openSettings()
{
    qvApp->openSettingsWindow();
    // Opening it checks again
    if (!waitForAnswer())
        return nullptr;
    return findSettings();
}

bool DefaultAppTests::recheckStarted(FakeBackend *fake)
{
    const int lookups = fake->lookupCount();
    DefaultAppController::instance()->check();
    return QTest::qWaitFor([&]() { return fake->lookupCount() > lookups; }, 2000);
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

QPushButton *DefaultAppTests::settingsButton(BomSettingsWindow *settingsWindow)
{
    return settingsWindow->findChild<QPushButton *>("defaultAppButton");
}

QLabel *DefaultAppTests::settingsLabel(BomSettingsWindow *settingsWindow)
{
    return settingsWindow->findChild<QLabel *>("defaultAppLabel");
}

bool DefaultAppTests::cardShows(BomSettingsWindow *settingsWindow)
{
    QPushButton *button = settingsButton(settingsWindow);
    return button && button->isVisibleTo(settingsWindow);
}

MainWindow *DefaultAppTests::emptyWindow(const QSize &size)
{
    auto *window = new MainWindow;
    window->resize(size);
    window->layout()->activate();
    window->centralWidget()->layout()->activate();
    auto *guide = window->findChild<BomEmptyView *>();
    guide->relayout();
    // The prompt asks the system after this turn of the event loop, and the answer comes back
    QCoreApplication::processEvents();
    waitForAnswer();
    QCoreApplication::processEvents();
    guide->relayout();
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

void DefaultAppTests::setOption(const QString &key, const QVariant &value)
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
    // A test that failed before closing its photo windows leaves none behind for the next one
    // (whose lookups they would make)
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *window = qobject_cast<MainWindow *>(widget))
            closeWindow(window);
    }
    // Back to the platform's: nothing to offer in a build without the Cocoa functions
    controller()->setBackend(createPlatformDefaultAppBackend());
    QSettings().remove(DefaultAppController::dismissedKey());
    controller()->refresh();
    QVERIFY(waitForAnswer());
}

void DefaultAppTests::photoTypesAreTheOwnersList()
{
    const QStringList types = DefaultApp::photoContentTypes();
    // The owner's photo formats (2026-12-03), JPEG 2000 among them
    for (const char *type :
         { "public.jpeg", "public.heic", "public.heif", "public.png", "com.compuserve.gif",
           "org.webmproject.webp", "public.avif", "public.jpeg-xl", "public.tiff",
           "com.microsoft.bmp", "public.jpeg-2000" })
        QVERIFY2(types.contains(QLatin1String(type)), type);
    // Each camera's RAW type, not the family
    for (const char *type :
         { "com.adobe.raw-image", "com.canon.cr2-raw-image", "com.canon.cr3-raw-image",
           "com.nikon.raw-image", "com.sony.arw-raw-image", "com.fuji.raw-image",
           "com.olympus.raw-image", "com.panasonic.rw2-raw-image", "com.pentax.raw-image" })
        QVERIFY2(types.contains(QLatin1String(type)), type);
    // Not these, which stay declared for Open With only
    for (const char *type : { "public.image", "public.camera-raw-image", "public.svg-image",
                              "com.adobe.photoshop-image", "com.microsoft.ico", "com.apple.icns",
                              "com.ilm.openexr-image", "public.radiance", "com.microsoft.dds",
                              "public.pbm", "public.xbitmap-image", "com.apple.pict" })
        QVERIFY2(!types.contains(QLatin1String(type)), type);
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

void DefaultAppTests::hiddenWhenAlreadyDefault()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    // The system may give the identifier in another case
    fake->setDefault("public.png", TestApp.toUpper());
    QVERIFY(recheck());

    QVERIFY(controller()->typesToChange().isEmpty());
    QVERIFY(!controller()->offersAction());
    QVERIFY(!controller()->offersPrompt());

    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    QVERIFY(!cardShows(settingsWindow));
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(!promptShows(window));

    // Pressing nothing asks nothing
    controller()->makeDefault();
    QVERIFY(!controller()->isWorking());
    QVERIFY(fake->requests().isEmpty());
    closeWindow(window);
}

void DefaultAppTests::unknownTypesAreSkipped()
{
    // macOS 12 has no AVIF or JPEG XL type: those don't keep the offer up, nor get asked for
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->setUnknown({ "public.avif", "public.jpeg-xl" });
    fake->setDefault("public.avif", OtherApp);
    fake->setDefault("public.jpeg-xl", QString());
    QVERIFY(recheck());
    QVERIFY(!controller()->offersAction());
    QVERIFY(!fake->lookedUp().contains("public.avif"));

    fake->setDefault("public.heic", OtherApp);
    QVERIFY(recheck());
    QCOMPARE(controller()->typesToChange(), QStringList("public.heic"));
    controller()->makeDefault();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests(), QStringList("public.heic"));
    QVERIFY(!controller()->offersAction());
}

void DefaultAppTests::rawIsAskedPerCamera()
{
    // macOS keeps the default app per camera type: Bom for the RAW family says nothing about
    // Canon's CR2, and Preview for the family nothing about the rest
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->setDefault("public.camera-raw-image", TestApp);
    fake->setDefault("com.canon.cr2-raw-image", QStringLiteral("YoungchangJo.SnapView.AppStore"));
    QVERIFY(recheck());
    QCOMPARE(controller()->typesToChange(), QStringList("com.canon.cr2-raw-image"));
    QVERIFY(controller()->offersAction());

    controller()->makeDefault();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests(), QStringList("com.canon.cr2-raw-image"));
    QVERIFY(!controller()->offersAction());

    // The other way round: Preview for the family, Bom for every camera
    fake->setDefault("public.camera-raw-image", OtherApp);
    QVERIFY(recheck());
    QVERIFY(!controller()->offersAction());

    // The family is never asked about, nor asked for
    QVERIFY(!fake->lookedUp().contains("public.camera-raw-image"));
    QVERIFY(!fake->requests().contains("public.camera-raw-image"));
}

void DefaultAppTests::lookupsStayOffTheGuiThread()
{
    FakeBackend *fake = useFake();
    Gate gate;
    fake->setGate(gate.semaphore);

    // A check returns at once, while its lookup waits
    QElapsedTimer timer;
    timer.start();
    controller()->check();
    QVERIFY(timer.elapsed() < 100);
    QVERIFY(QTest::qWaitFor([&]() { return fake->lookupCount() >= 1; }, 2000));
    QVERIFY(controller()->isChecking());

    // The GUI goes on meanwhile: timers fire and a window paints
    bool fired = false;
    QTimer::singleShot(10, [&fired]() { fired = true; });
    QVERIFY(QTest::qWaitFor([&]() { return fired; }, 2000));
    MainWindow *window = new MainWindow;
    const ScopeExit closing([window]() { closeWindow(window); });
    window->resize(760, 540);
    QImage image(window->size(), QImage::Format_ARGB32_Premultiplied);
    window->render(&image);
    QVERIFY(controller()->isChecking());
    QVERIFY(!controller()->hasAnswer());

    gate.open();
    QVERIFY(waitForAnswer());
    fake->setGate(nullptr);
    QVERIFY(controller()->offersAction());

    // Every question was asked off the GUI thread
    const QSet<QThread *> threads = fake->questionThreads();
    QVERIFY(!threads.isEmpty());
    QVERIFY(!threads.contains(QCoreApplication::instance()->thread()));

    // And so were the ones after a run
    controller()->makeDefault();
    QVERIFY(waitForRun());
    QVERIFY(!fake->questionThreads().contains(QCoreApplication::instance()->thread()));
}

void DefaultAppTests::clickDuringRefreshRunsTheFreshList()
{
    // The last answer: JPEG opens elsewhere
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->setDefault("public.jpeg", OtherApp);
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    QCOMPARE(controller()->typesToChange(), QStringList("public.jpeg"));
    MainWindow *window = emptyWindow(QSize(760, 540));
    const ScopeExit closing([window]() { closeWindow(window); });
    QVERIFY(promptShows(window));

    // A check on the way (Bom came back to the front), which began before the user, still in the
    // Finder, made Bom the JPEG viewer and gave PNG to another app: it will still say JPEG
    Gate gate;
    fake->setGate(gate.semaphore);
    const int lookupsBefore = fake->lookupCount();
    controller()->check();
    QVERIFY(QTest::qWaitFor([&]() { return fake->lookupCount() > lookupsBefore; }, 2000));
    QVERIFY(controller()->isChecking());
    fake->setDefault("public.jpeg", TestApp);
    fake->setDefault("public.png", OtherApp);
    QCOMPARE(controller()->typesToChange(), QStringList("public.jpeg"));
    const int scansAtClick = fake->scanCount();

    // A click now waits for what the system says, showing it is busy, and asks nothing yet
    settingsButton(settingsWindow)->click();
    QVERIFY(controller()->isWorking());
    QVERIFY(!settingsButton(settingsWindow)->isEnabled());
    QVERIFY(!promptOf(window)->actionButton()->isEnabled());
    QVERIFY(fake->requests().isEmpty());
    // The controller itself holds it, whoever presses
    controller()->makeDefault();
    promptOf(window)->actionButton()->click();
    QVERIFY(fake->requests().isEmpty());

    // The check on the way answers JPEG, but the run waits for one that began after the click,
    // which says PNG: PNG only
    gate.open();
    QVERIFY(waitForRun());
    fake->setGate(nullptr);
    QCOMPARE(fake->requests(), QStringList("public.png"));
    // The one on the way, the one after the click, and the run's last
    QCOMPARE(fake->scanCount(), scansAtClick + 2);
    QVERIFY(!controller()->offersAction());
    QVERIFY(!cardShows(settingsWindow));
    QVERIFY(!promptShows(window));
}

void DefaultAppTests::checksAreSerializedAndCoalesced()
{
    // One worker, one check at a time: however often the app asks while one runs (it comes to the
    // front again and again), one more check follows it, no more
    FakeBackend *fake = useFake();
    Gate gate;
    fake->setGate(gate.semaphore);
    QVERIFY(recheckStarted(fake));
    const int scansBefore = fake->scanCount();
    for (int i = 0; i < 10; ++i) {
        emit qApp->applicationStateChanged(Qt::ApplicationInactive);
        emit qApp->applicationStateChanged(Qt::ApplicationActive);
        controller()->check();
    }
    QCOMPARE(fake->scanCount(), scansBefore);
    gate.open();
    QVERIFY(waitForAnswer());
    fake->setGate(nullptr);
    QCOMPARE(fake->scanCount(), scansBefore + 1);

    // All on one thread, not the GUI's, and so are the requests of a run
    controller()->makeDefault();
    QVERIFY(waitForRun());
    const QSet<QThread *> threads = fake->questionThreads() + fake->requestThreads();
    QCOMPARE(threads.size(), 1);
    QVERIFY(!threads.contains(QCoreApplication::instance()->thread()));
}

void DefaultAppTests::quitDoesNotWaitForAHungRead()
{
    // LaunchServices never answers: as the app is about to quit the controller stops asking, gives
    // the worker 100 ms and lets it be; nothing it says afterwards is delivered
    struct Probe
    {
        std::shared_ptr<QSemaphore> gate = std::make_shared<QSemaphore>();
        QAtomicInt lookups = 0;
        QAtomicInt returned = 0;
    };
    class HungBackend : public DefaultAppBackend
    {
    public:
        explicit HungBackend(std::shared_ptr<Probe> probe) : probe(std::move(probe)) { }
        QString appIdentifier() const override { return TestApp; }
        bool knowsType(const QString &type) const override
        {
            Q_UNUSED(type)
            return true;
        }
        QString defaultViewer(const QString &type) const override
        {
            Q_UNUSED(type)
            probe->lookups.ref();
            probe->gate->acquire();
            probe->returned.ref();
            return OtherApp;
        }
        void setDefaultViewer(const QString &type, const Callback &done) override
        {
            Q_UNUSED(type)
            Q_UNUSED(done)
        }

    private:
        std::shared_ptr<Probe> probe;
    };

    const auto probe = std::make_shared<Probe>();
    const ScopeExit opener([probe]() { probe->gate->release(1000000); });
    auto *hung =
            new DefaultAppController(std::unique_ptr<DefaultAppBackend>(new HungBackend(probe)));
    QSignalSpy changes(hung, &DefaultAppController::changed);
    hung->check();
    QVERIFY(QTest::qWaitFor([&]() { return probe->lookups.loadAcquire() >= 1; }, 2000));

    QElapsedTimer timer;
    timer.start();
    hung->shutDown();
    const qint64 quitting = timer.elapsed();
    // 100 ms, and a little for a busy machine
    qInfo("Quitting with a hung read took %lld ms", quitting);
    QVERIFY2(quitting < 200, qPrintable(QString::number(quitting)));
    // It asks nothing more
    hung->check();
    QVERIFY(!hung->isChecking());

    // The read comes back in the end; its answer goes nowhere
    probe->gate->release(1000000);
    const int types = DefaultApp::photoContentTypes().size();
    QVERIFY(QTest::qWaitFor([&]() { return probe->returned.loadAcquire() == types; }, 5000));
    QTest::qWait(50);
    QCOMPARE(changes.count(), 0);
    QVERIFY(!hung->hasAnswer());
    QCOMPARE(probe->lookups.loadAcquire(), types);
    delete hung;
}

void DefaultAppTests::answerOnItsWayIsDroppedAtQuit()
{
    // The worker has posted its answer, and the app is about to quit before the GUI thread takes
    // it: it changes nothing
    auto *fake = new FakeBackend;
    auto *local = new DefaultAppController(std::unique_ptr<DefaultAppBackend>(fake));
    QSignalSpy changes(local, &DefaultAppController::changed);
    local->check();
    // Without letting the GUI thread take anything: the scan finishes and posts
    const int types = DefaultApp::photoContentTypes().size();
    QVERIFY(sleepUntil([&]() { return fake->lookupCount() == types; }));
    QTest::qSleep(100);

    local->shutDown();
    QCoreApplication::sendPostedEvents(local, QEvent::MetaCall);
    QCoreApplication::processEvents();
    QCOMPARE(changes.count(), 0);
    QVERIFY(!local->hasAnswer());
    delete local;
}

void DefaultAppTests::jobQueuedBeforeQuitDoesNotStart()
{
    // A check and the run's first request wait together on the worker behind a check that hangs;
    // the app quits; when the hung check comes back, the request after it doesn't run
    auto *fake = new FakeBackend;
    auto *local = new DefaultAppController(std::unique_ptr<DefaultAppBackend>(fake));
    const ScopeExit deleting([local]() { delete local; });
    local->check();
    QVERIFY(QTest::qWaitFor([&]() { return local->hasAnswer() && !local->isChecking(); }, 5000));
    auto *thread = local->findChild<QThread *>();
    QVERIFY(thread);
    const int types = DefaultApp::photoContentTypes().size();

    // The click: the check it starts from begins, and waits at the gate; one more check is wanted
    Gate gate;
    fake->setGate(gate.semaphore);
    const int lookups = fake->lookupCount();
    local->makeDefault();
    QVERIFY(sleepUntil([&]() { return fake->lookupCount() > lookups; }));
    local->check();

    // That check finishes, and its answer waits on the GUI thread while the worker is held
    gate.semaphore->release(types);
    QVERIFY(sleepUntil([&]() { return fake->lookupCount() == lookups + types; }));
    QTest::qSleep(50);
    Gate hold;
    const auto entered = std::make_shared<QSemaphore>();
    auto *blocker = new QObject;
    blocker->moveToThread(thread);
    const std::shared_ptr<QSemaphore> held = hold.semaphore;
    QMetaObject::invokeMethod(
            blocker,
            [entered, held]() {
                entered->release();
                held->acquire();
            },
            Qt::QueuedConnection);
    entered->acquire();
    // The answer starts the run: the next check and the first request go to the worker together
    QCoreApplication::sendPostedEvents(local, QEvent::MetaCall);
    QVERIFY(local->isWorking());
    QVERIFY(fake->requests().isEmpty());

    // The worker goes on: the check begins and hangs at the gate, the request waiting behind it
    hold.open();
    QVERIFY(sleepUntil([&]() { return fake->lookupCount() > lookups + types; }));
    local->shutDown();

    // The hung check comes back; the request queued behind it never runs
    gate.open();
    QVERIFY(QTest::qWaitFor([&]() { return fake->lookupCount() == lookups + 2 * types; }, 5000));
    QTest::qWait(200);
    QVERIFY(fake->requests().isEmpty());
}

void DefaultAppTests::clickBeforeACheckBeginsUsesIt()
{
    // A check asked for but not begun yet (the worker is busy) when the user clicks begins after
    // the click: the run starts from it, not from one more after it
    auto *fake = new FakeBackend;
    auto *local = new DefaultAppController(std::unique_ptr<DefaultAppBackend>(fake));
    const ScopeExit deleting([local]() { delete local; });
    local->check();
    QVERIFY(QTest::qWaitFor([&]() { return local->hasAnswer() && !local->isChecking(); }, 5000));
    auto *thread = local->findChild<QThread *>();
    QVERIFY(thread);

    Gate hold;
    const auto entered = std::make_shared<QSemaphore>();
    auto *blocker = new QObject;
    blocker->moveToThread(thread);
    const std::shared_ptr<QSemaphore> held = hold.semaphore;
    QMetaObject::invokeMethod(
            blocker,
            [entered, held]() {
                entered->release();
                held->acquire();
            },
            Qt::QueuedConnection);
    entered->acquire();

    const int scansAtClick = fake->scanCount();
    local->check();
    local->makeDefault();
    hold.open();
    QVERIFY(QTest::qWaitFor([&]() { return !fake->requests().isEmpty(); }, 5000));
    // The first request came after exactly one more check: the one asked for before the click
    QCOMPARE(fake->scansAtEachRequest().constFirst(), scansAtClick + 1);
    QVERIFY(QTest::qWaitFor([&]() { return !local->isWorking(); }, 5000));
    QCOMPARE(fake->requests(), DefaultApp::photoContentTypes());
    QMetaObject::invokeMethod(blocker, [blocker]() { delete blocker; }, Qt::QueuedConnection);
}

void DefaultAppTests::settingsUsesTheLastAnswer()
{
    // The app asked shortly after launch: Settings opens with the card in place, and its own check
    // in the background, which says the same, changes nothing
    FakeBackend *fake = useFake();
    QVERIFY(recheck());
    qvApp->openSettingsWindow();
    BomSettingsWindow *settingsWindow = findSettings();
    QVERIFY(settingsWindow);
    QVERIFY(cardShows(settingsWindow));
    auto *advanced = settingsWindow->findChild<BomRowButton *>("advancedButton");
    const QRect advancedAt = advanced->geometry();
    const QSize size = settingsWindow->size();
    QVERIFY(waitForAnswer());
    QTest::qWait(50);
    QCOMPARE(advanced->geometry(), advancedAt);
    QCOMPARE(settingsWindow->size(), size);
    QVERIFY(fake->scanCount() >= 2);
}

void DefaultAppTests::settingsWithoutAnAnswerAddsTheCardLater()
{
    // Nothing has asked yet (rare: Settings within a moment of launch): the window opens without
    // the card and puts it in when the answer comes, a little taller
    FakeBackend *fake = useFake();
    Gate gate;
    fake->setGate(gate.semaphore);
    QElapsedTimer timer;
    timer.start();
    qvApp->openSettingsWindow();
    QVERIFY(timer.elapsed() < 100);
    BomSettingsWindow *settingsWindow = findSettings();
    QVERIFY(settingsWindow);
    QVERIFY(!controller()->hasAnswer());
    QVERIFY(!cardShows(settingsWindow));
    const int heightWithout = settingsWindow->height();

    gate.open();
    QVERIFY(waitForAnswer());
    fake->setGate(nullptr);
    QVERIFY(cardShows(settingsWindow));
    QVERIFY(settingsWindow->height() > heightWithout);
    QCOMPARE(settingsWindow->minimumSize(), settingsWindow->maximumSize());
}

void DefaultAppTests::warmsUpAfterTheFirstPaint()
{
    // The app asks once in the background a while after its first window paints, empty or not
    FakeBackend *fake = useFake();
    QWidget window;
    window.resize(200, 100);
    DefaultAppController::checkAfterFirstPaint(&window, 20);
    QTest::qWait(100);
    QCOMPARE(fake->lookupCount(), 0);
    QVERIFY(!controller()->hasAnswer());

    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QTest::qWaitFor([]() { return DefaultAppController::instance()->hasAnswer(); }, 2000));
    QVERIFY(fake->lookupCount() > 0);
    QVERIFY(!fake->questionThreads().contains(QCoreApplication::instance()->thread()));

    // Once: the watcher is gone after the first paint
    QTest::qWait(50);
    QVERIFY(window.children().isEmpty());
}

void DefaultAppTests::shownWhenOneTypeDiffers()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->setDefault("public.png", OtherApp);
    QVERIFY(recheck());

    QCOMPARE(controller()->typesToChange(), QStringList("public.png"));
    QVERIFY(controller()->offersAction());
    QVERIFY(controller()->offersPrompt());

    // Settings: why on the left, the action as a pill on the right
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(cardShows(settingsWindow));
    QPushButton *button = settingsButton(settingsWindow);
    QCOMPARE(button->text(), QString("Open Photos with Bom"));
    QCOMPARE(button->accessibleName(), button->text());
    QCOMPARE(settingsLabel(settingsWindow)->text(), QString("Photos open in another app."));
    QCOMPARE(button->accessibleDescription(), settingsLabel(settingsWindow)->text());
    QVERIFY(button->isEnabled());

    // The empty window: the quiet row
    MainWindow *window = emptyWindow(QSize(760, 540));
    BomDefaultAppPrompt *prompt = promptOf(window);
    QVERIFY(promptShows(window));
    QCOMPARE(prompt->message(), QString("Photos open in another app."));
    QCOMPARE(prompt->actionButton()->text(), QString("Open Photos with Bom"));
    QCOMPARE(prompt->notNowButton()->text(), QString("Not Now"));
    QCOMPARE(prompt->accessibleName(), prompt->message());
    QVERIFY(prompt->actionButton()->focusPolicy() & Qt::TabFocus);
    QVERIFY(prompt->notNowButton()->focusPolicy() & Qt::TabFocus);
    closeWindow(window);
    // No request until pressed
    QVERIFY(fake->requests().isEmpty());
}

void DefaultAppTests::pressingSetsEachConcreteType()
{
    FakeBackend *fake = useFake();
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(cardShows(settingsWindow));
    const QSize sizeWithCard = settingsWindow->size();
    MainWindow *window = emptyWindow(QSize(760, 540));
    const ScopeExit closing([window]() { closeWindow(window); });
    QVERIFY(promptShows(window));

    settingsButton(settingsWindow)->click();
    QVERIFY(controller()->isWorking());
    QVERIFY(waitForRun());

    // Every type of the list, one at a time in its order, and never a broad one
    QCOMPARE(fake->requests(), DefaultApp::photoContentTypes());
    for (const char *broad : { "public.image", "public.camera-raw-image" })
        QVERIFY(!fake->requests().contains(QLatin1String(broad)));

    // Bom opens them all now: the card and the prompt go, and the window closes up under the
    // switches card
    QVERIFY(!controller()->offersAction());
    QVERIFY(!cardShows(settingsWindow));
    QVERIFY(settingsWindow->height() < sizeWithCard.height());
    // (at the offscreen platform's 96 dpi the card's words can make the window wider than 500;
    // then the caption wraps differently without it)
    if (settingsWindow->width() == sizeWithCard.width())
        QCOMPARE(sizeWithCard.height() - settingsWindow->height(), BomControls::RowHeight + 14);
    // As high as its rows need at its width, with nothing left under the last card (the size hint
    // is measured narrower without the card, where the caption wraps onto one more line)
    QCOMPARE(settingsWindow->height(),
             settingsWindow->layout()->heightForWidth(settingsWindow->width()));
    QCOMPARE(settingsWindow->minimumSize(), settingsWindow->maximumSize());
    QVERIFY(!promptShows(window));
}

void DefaultAppTests::promptButtonRunsTheAction()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    fake->setDefault("public.jpeg", OtherApp);
    fake->setDefault("org.webmproject.webp", OtherApp);
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(promptShows(window));
    promptOf(window)->actionButton()->click();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests(), QStringList({ "public.jpeg", "org.webmproject.webp" }));
    QVERIFY(!promptShows(window));
    closeWindow(window);
}

void DefaultAppTests::failureKeepsTheCardAndSaysSo()
{
    FakeBackend *fake = useFake();
    fake->setAnswer("public.heic", failure("The operation couldn't be completed."));
    fake->setAnswer("com.canon.cr3-raw-image", failure("The operation couldn't be completed."));
    BomSettingsWindow *settingsWindow = openSettings();
    const QSize sizeBefore = settingsWindow->size();
    MainWindow *window = emptyWindow(QSize(760, 540));

    settingsButton(settingsWindow)->click();
    QVERIFY(waitForRun());
    // A failure doesn't stop the others
    QCOMPARE(fake->requests(), DefaultApp::photoContentTypes());
    QCOMPARE(controller()->typesToChange(),
             QStringList({ "public.heic", "com.canon.cr3-raw-image" }));

    // Both places stay, and say what is left; the window keeps its size
    const QString two = QStringLiteral("2 photo types still open in another app.");
    QCOMPARE(controller()->statusText(), two);
    QVERIFY(cardShows(settingsWindow));
    QVERIFY(settingsButton(settingsWindow)->isEnabled());
    QCOMPARE(settingsLabel(settingsWindow)->text(), two);
    QCOMPARE(settingsButton(settingsWindow)->accessibleDescription(), two);
    QCOMPARE(settingsWindow->size(), sizeBefore);
    QVERIFY(promptShows(window));
    QCOMPARE(promptOf(window)->message(), two);
    QVERIFY(promptOf(window)->actionButton()->isEnabled());

    // Trying again asks only for what is left; one more goes through
    fake->clearRequests();
    fake->clearAnswer("public.heic");
    settingsButton(settingsWindow)->click();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests(), QStringList({ "public.heic", "com.canon.cr3-raw-image" }));
    QCOMPARE(controller()->statusText(), QString("1 photo type still opens in another app."));
    QCOMPARE(promptOf(window)->message(), controller()->statusText());
    QCOMPARE(settingsLabel(settingsWindow)->text(), controller()->statusText());

    // Fixed elsewhere (Finder's Get Info): the next check finds nothing left
    fake->setDefault("com.canon.cr3-raw-image", TestApp);
    controller()->refresh();
    QVERIFY(waitForAnswer());
    QVERIFY(!controller()->offersAction());
    QVERIFY(controller()->statusText().isEmpty());
    QVERIFY(!cardShows(settingsWindow));
    QVERIFY(!promptShows(window));
    closeWindow(window);
}

void DefaultAppTests::declineEndsTheRun()
{
    // macOS asked the user about PNG, who kept the other app: the rest isn't asked
    FakeBackend *fake = useFake();
    fake->setAnswer("public.png", failure("The user declined.", true));
    QVERIFY(recheck());
    controller()->makeDefault();
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests(), QStringList({ "public.jpeg", "public.heic", "public.png" }));
    const int left = DefaultApp::photoContentTypes().size() - 2;
    QCOMPARE(controller()->typesToChange().size(), left);
    QCOMPARE(controller()->statusText(),
             QStringLiteral("%1 photo types still open in another app.").arg(left));
    QVERIFY(controller()->offersAction());
}

void DefaultAppTests::workingDisablesTheButtons()
{
    FakeBackend *fake = useFake();
    fake->setHoldAnswers(true);
    BomSettingsWindow *settingsWindow = openSettings();
    MainWindow *window = emptyWindow(QSize(760, 540));
    const ScopeExit closing([window]() { closeWindow(window); });
    QSignalSpy changes(controller(), &DefaultAppController::changed);

    promptOf(window)->actionButton()->click();
    QVERIFY(controller()->isWorking());
    QVERIFY(changes.count() >= 1);
    QVERIFY(!settingsButton(settingsWindow)->isEnabled());
    QVERIFY(!promptOf(window)->actionButton()->isEnabled());
    // The run starts once the check it begins with is in
    QVERIFY(QTest::qWaitFor([&]() { return fake->requests().size() == 1; }, 2000));
    // Still there while the system answers (and maybe asks the user), and nothing blocks
    QVERIFY(cardShows(settingsWindow));
    QVERIFY(promptShows(window));
    // Pressing again meanwhile starts nothing
    controller()->makeDefault();
    settingsButton(settingsWindow)->click();
    QCOMPARE(fake->requests().size(), 1);

    // One answer at a time, until the last; then the check that ends the run
    for (int i = 0; i < DefaultApp::photoContentTypes().size(); ++i) {
        QVERIFY(QTest::qWaitFor([&]() { return fake->heldCount() == 1; }, 2000));
        QCOMPARE(fake->requests().size(), i + 1);
        fake->release();
    }
    QVERIFY(waitForRun());
    QCOMPARE(fake->requests(), DefaultApp::photoContentTypes());
    QVERIFY(!cardShows(settingsWindow));
    QVERIFY(!promptShows(window));

    // An answer that comes after a new backend replaced the old one changes nothing
    FakeBackend *late = useFake();
    late->setHoldAnswers(true);
    QVERIFY(recheck());
    controller()->makeDefault();
    QVERIFY(QTest::qWaitFor([&]() { return late->heldCount() == 1; }, 2000));
    // (the old backend goes with the swap; its held answer is kept here)
    const auto lateAnswers = late->takeHeld();
    FakeBackend *next = useFake();
    for (const auto &answer : lateAnswers)
        answer();
    QVERIFY(!controller()->isWorking());
    QVERIFY(next->requests().isEmpty());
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
    QVERIFY(waitForAnswer());
    QVERIFY(controller()->isPromptDismissed());
    MainWindow *fourth = emptyWindow(QSize(760, 540));
    QVERIFY(!promptShows(fourth));
    {
        DefaultAppController restarted(std::unique_ptr<DefaultAppBackend>(new FakeBackend));
        QVERIFY(restarted.isPromptDismissed());
        restarted.check();
        QVERIFY(QTest::qWaitFor([&]() { return restarted.hasAnswer(); }, 5000));
        QVERIFY(restarted.offersAction());
        QVERIFY(!restarted.offersPrompt());
    }

    // Settings keeps offering it: Not Now was about the empty window
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(cardShows(settingsWindow));
    for (MainWindow *each : { window, second, third, fourth })
        closeWindow(each);
}

void DefaultAppTests::notNowReadsOnCustomBackground()
{
    // On a background colour of the user's own, mid grey, the muted link would vanish: it takes the
    // guide's readable colour, as the line does
    setOption("bgcolor", "#858582");
    useFake();
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(promptShows(window));
    const QColor background("#858582");
    QImage image(window->size() * 2, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(2);
    image.fill(background);
    window->render(&image);
    BomDefaultAppPrompt *prompt = promptOf(window);
    QWidget *host = prompt->parentWidget();
    const auto deviceRect = [&](const QRect &rect) {
        const QRect inWindow(host->mapTo(window, rect.topLeft()), rect.size());
        return QRect(inWindow.topLeft() * 2, inWindow.size() * 2);
    };
    const QColor link =
            stemColor(image, deviceRect(prompt->notNowButton()->geometry()), background);
    QVERIFY2(contrast(link, background) >= 3.0, qPrintable(link.name()));
    const QColor line = stemColor(
            image, deviceRect(prompt->messageRect().translated(prompt->pos())), background);
    QVERIFY2(contrast(line, background) >= 3.0, qPrintable(line.name()));
    closeWindow(window);
    setOption("bgcolor", QVariant());
}

void DefaultAppTests::notShownWhereBomCantBeDefault()
{
    // The platform's backend in a build without the Cocoa functions, as on Linux and Windows
    controller()->setBackend(createPlatformDefaultAppBackend());
    QVERIFY(recheck());
    QVERIFY(!controller()->offersAction());
    QVERIFY(!controller()->offersPrompt());
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(!cardShows(settingsWindow));
    MainWindow *window = emptyWindow(QSize(1440, 900));
    QVERIFY(!promptShows(window));
    controller()->makeDefault();
    QVERIFY(!controller()->isWorking());
    closeWindow(window);

    // A program outside an app bundle has no identifier: nothing either
    FakeBackend *fake = useFake();
    fake->setApp(QString());
    QVERIFY(recheck());
    QVERIFY(!controller()->offersAction());
    controller()->makeDefault();
    QVERIFY(fake->requests().isEmpty());
}

void DefaultAppTests::windowOpenedWithPhotoNeverAsks()
{
    FakeBackend *fake = useFake();
    const QString photo = makePhoto("opened.png");
    QVERIFY(!photo.isEmpty());

    // As the app opens a photo from Finder: the window, then the photo, before the event loop
    auto *window = new MainWindow;
    window->openFile(photo);
    QCoreApplication::processEvents();
    QTest::qWait(50);
    QCOMPARE(fake->lookupCount(), 0);
    QVERIFY(!controller()->hasAnswer());
    QVERIFY(!controller()->isChecking());
    QVERIFY(!promptShows(window));
    closeWindow(window);
    QCOMPARE(fake->lookupCount(), 0);

    // An empty window asks once it is up, after the first turn of the event loop
    auto *empty = new MainWindow;
    empty->resize(760, 540);
    empty->layout()->activate();
    empty->centralWidget()->layout()->activate();
    empty->findChild<BomEmptyView *>()->relayout();
    QVERIFY(!controller()->isChecking());
    QVERIFY(!promptShows(empty));
    QVERIFY(QTest::qWaitFor([&]() { return promptShows(empty); }, 2000));
    QVERIFY(fake->lookupCount() >= DefaultApp::photoContentTypes().size());
    closeWindow(empty);
}

void DefaultAppTests::otherAppTakesOverWhileAway()
{
    FakeBackend *fake = useFake();
    fake->makeAllDefault();
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(!cardShows(settingsWindow));

    // Another app made itself the JPEG viewer; Bom checks again when it comes to the front
    fake->setDefault("public.jpeg", OtherApp);
    QSignalSpy changes(controller(), &DefaultAppController::changed);
    emit qApp->applicationStateChanged(Qt::ApplicationInactive);
    emit qApp->applicationStateChanged(Qt::ApplicationActive);
    QVERIFY(waitForAnswer());
    QCOMPARE(changes.count(), 1);
    QVERIFY(cardShows(settingsWindow));

    // Nothing new: no change signalled
    emit qApp->applicationStateChanged(Qt::ApplicationActive);
    QVERIFY(waitForAnswer());
    QCOMPARE(changes.count(), 1);
}

void DefaultAppTests::promptPlacement_data()
{
    QTest::addColumn<QSize>("size");
    // 1 shows, 0 waits, -1 shows where its row fits under the guide (which depends on the font
    // sizes: at macOS's 72 dpi it does at 480×300, at the offscreen platform's 96 it doesn't)
    QTest::addColumn<int>("shows");
    QTest::newRow("1440x900") << QSize(1440, 900) << 1;
    QTest::newRow("760x540") << QSize(760, 540) << 1;
    // Too narrow for one line: the line above the buttons
    QTest::newRow("480x600") << QSize(480, 600) << 1;
    // Short for the guide and the prompt, or too narrow for the buttons side by side: the guide
    // keeps its room and the prompt waits for a bigger window
    QTest::newRow("480x300") << QSize(480, 300) << -1;
    QTest::newRow("240x600") << QSize(240, 600) << 0;
}

void DefaultAppTests::promptPlacement()
{
    QFETCH(QSize, size);
    QFETCH(int, shows);

    useFake();
    // The bottom of everything the guide shows, in the prompt's parent
    const auto guideBottomOf = [](MainWindow *window) {
        auto *guide = window->findChild<BomEmptyView *>();
        QList<QRect> parts = { guide->openButton()->geometry(), guide->recentButton()->geometry() };
        for (const QRect &part :
             { guide->iconRect(), guide->sentenceRect(), guide->formatsRect() }) {
            if (!part.isNull())
                parts << part.translated(guide->pos());
        }
        int bottom = 0;
        for (const QRect &part : parts)
            bottom = qMax(bottom, part.bottom());
        return bottom;
    };
    int rowHeight = 0;
    if (shows < 0) {
        // The row's height at this width (it wraps by width alone), from a window tall enough
        MainWindow *tall = emptyWindow(QSize(size.width(), 900));
        const ScopeExit closingTall([tall]() { closeWindow(tall); });
        QVERIFY(promptShows(tall));
        rowHeight = promptOf(tall)->height();
    }

    MainWindow *window = emptyWindow(size);
    const ScopeExit closing([window]() { closeWindow(window); });
    auto *guide = window->findChild<BomEmptyView *>();
    BomDefaultAppPrompt *prompt = promptOf(window);
    if (shows < 0) {
        const int bottom = prompt->parentWidget()->height() - BomDefaultAppPrompt::Clearance;
        shows = guideBottomOf(window) + 1 + BomDefaultAppPrompt::BlockToRow + rowHeight <= bottom
                ? 1
                : 0;
    }
    QCOMPARE(promptShows(window), shows == 1);
    if (shows == 0)
        return;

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

    // Clear of everything the guide shows, 28 under it
    QList<QRect> parts = { guide->openButton()->geometry(), guide->recentButton()->geometry() };
    for (const QRect &part : { guide->iconRect(), guide->sentenceRect(), guide->formatsRect() }) {
        if (!part.isNull())
            parts << part.translated(guide->pos());
    }
    for (const QRect &part : parts)
        QVERIFY(!part.intersects(promptRect));
    QCOMPARE(promptRect.top(), guideBottomOf(window) + 1 + BomDefaultAppPrompt::BlockToRow);
}

void DefaultAppTests::promptClicksGoThroughTheCanvas()
{
    // The prompt's buttons take their clicks through the canvas like the guide's pills; the line
    // is canvas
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

void DefaultAppTests::settingsCardLooksLikeItsCards()
{
    useFake();
    BomSettingsWindow *settingsWindow = openSettings();
    QVERIFY(cardShows(settingsWindow));
    QPushButton *button = settingsButton(settingsWindow);
    QLabel *label = settingsLabel(settingsWindow);
    auto *card = settingsWindow->findChild<BomCard *>("defaultAppCard");
    auto *advanced = settingsWindow->findChild<BomRowButton *>("advancedButton");
    QVERIFY(card);

    // A card like the others, a 40-high row in it, 14 above Advanced Settings and as wide
    const QRect cardRect(card->mapTo(settingsWindow, QPoint()), card->size());
    QCOMPARE(cardRect.height(), BomControls::RowHeight);
    QCOMPARE(cardRect.x(), advanced->x());
    QCOMPARE(cardRect.width(), advanced->width());
    QCOMPARE(advanced->y() - (cardRect.bottom() + 1), 14);

    // On the left the muted line in the row's type; on the right a chip pill, 28 high, centred
    // vertically and as far from the card's right edge as the switches are in the other cards
    QCOMPARE(label->font().pointSizeF(), 13.0);
    QCOMPARE(label->mapTo(card, QPoint()).x(), BomControls::RowInset);
    QCOMPARE(label->palette().color(QPalette::WindowText), BomTheme::palette().muted);
    QCOMPARE(button->property("bomKind").toString(), QString("chip"));
    QCOMPARE(button->height(), 28);
    const QRect buttonRect(button->mapTo(card, QPoint()), button->size());
    const int topGap = buttonRect.top();
    const int bottomGap = card->height() - 1 - buttonRect.bottom();
    const int rightGap = card->width() - 1 - buttonRect.right();
    QCOMPARE(topGap, bottomGap);
    QCOMPARE(rightGap, BomControls::RowInset);
    QVERIFY(label->geometry().right() < button->geometry().left());
    QVERIFY(!button->isDefault());
    QVERIFY(!button->autoDefault());

    // Tab reaches the pill between the switches and Advanced Settings
    QWidget *next = button->nextInFocusChain();
    while (next && (!(next->focusPolicy() & Qt::TabFocus) || !next->isVisibleTo(settingsWindow)))
        next = next->nextInFocusChain();
    QCOMPARE(next, static_cast<QWidget *>(advanced));
}

void DefaultAppTests::renderPreviews()
{
    // Off by default: BOM_DEFAULTAPP_RENDER_DIR=<folder> writes the empty window's offer and the
    // Settings card, in English and Korean (the catalog the tests build, or BOM_RENDER_QM)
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
    const auto leaveTwo = []() {
        FakeBackend *fake = useFake();
        fake->setAnswer("public.heic", failure("no"));
        fake->setAnswer("com.canon.cr3-raw-image", failure("no"));
        DefaultAppController::instance()->check();
        waitForAnswer();
        DefaultAppController::instance()->makeDefault();
        return waitForRun();
    };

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
                useFake();
                MainWindow *window = emptyWindow(size);
                QVERIFY(promptShows(window));
                QVERIFY(save(window,
                             QStringLiteral("empty-%1-%2-%3x%4.png")
                                     .arg(language, theme)
                                     .arg(size.width())
                                     .arg(size.height())));
                // After a run that left two types, at the usual size
                if (size.width() == 760) {
                    QVERIFY(leaveTwo());
                    window->findChild<BomEmptyView *>()->relayout();
                    QVERIFY(save(
                            window,
                            QStringLiteral("empty-%1-%2-760x540-left.png").arg(language, theme)));
                }
                closeWindow(window);
            }

            // Settings with the card, after a run that left two types, and without it
            useFake();
            BomSettingsWindow *settingsWindow = openSettings();
            QCoreApplication::processEvents();
            QVERIFY(save(settingsWindow,
                         QStringLiteral("settings-%1-%2.png").arg(language, theme)));
            QVERIFY(leaveTwo());
            QCoreApplication::processEvents();
            QVERIFY(save(settingsWindow,
                         QStringLiteral("settings-%1-%2-left.png").arg(language, theme)));
            closeSettings();
            FakeBackend *fake = useFake();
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

    // A background colour of the user's own, where the link takes the readable colour
    setOption("appearance", 1);
    setOption("bgcolor", "#858582");
    useFake();
    MainWindow *window = emptyWindow(QSize(760, 540));
    QVERIFY(save(window, QStringLiteral("empty-en-custom858582-760x540.png")));
    closeWindow(window);
    setOption("bgcolor", QVariant());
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
    DefaultAppTests defaultAppTests;
    return QTest::qExec(&defaultAppTests, argc, argv);
}

#include "tst_defaultapptests.moc"
