#ifndef DEFAULTAPP_H
#define DEFAULTAPP_H

#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

// Making Bom the app that opens photos (spec §6.9): the photo types it asks for, what it asks the
// system through, and the state the Settings window and the empty window show.
namespace DefaultApp {

// The photo types (uniform type identifiers) Bom asks to be the default viewer of: the common
// photo formats and each camera's RAW type it reads, all of them concrete types Info.plist declares
// (dist/mac/Info.plist.in). Never public.image, nor the RAW family public.camera-raw-image: macOS
// keeps the default app per concrete type, so a family's default doesn't say what opens a file.
QStringList photoContentTypes();

// Whether this build may change which app opens photos. A build for manual testing
// (QV_TEST_IDENTITY) is a bundle that must never become the user's photo viewer, so it may only
// with BOM_TEST_ALLOW_DEFAULT_APP=1 in its environment.
bool mayChangeDefaults();
bool mayChangeDefaults(bool testBuild, const QByteArray &allowValue);

// Whether the app is about to quit (set by the app's controller on aboutToQuit), for the macOS
// setter's last step on the main queue
bool isQuitting();

} // namespace DefaultApp

// What the controller asks of the system: LaunchServices on macOS, nothing anywhere else, and a
// stand-in in tests. The controller calls all four on its worker thread, never the GUI's, one at a
// time: LaunchServices reads its database and the apps' bundles, and its older setter blocks.
class DefaultAppBackend
{
public:
    struct Result
    {
        bool ok = false;
        // The system asked the user, who said no
        bool declined = false;
        QString error;
    };
    using Callback = std::function<void(const Result &result)>;

    virtual ~DefaultAppBackend() = default;

    // This app's identifier as the system knows it (the bundle identifier on macOS), or empty
    // where it can't be a default app: on other systems, or a program outside an app bundle
    virtual QString appIdentifier() const = 0;

    // Whether the system knows the type (macOS 12 doesn't know AVIF or JPEG XL)
    virtual bool knowsType(const QString &type) const = 0;

    // The identifier of the app that opens files of the type, or empty if none does
    virtual QString defaultViewer(const QString &type) const = 0;

    // Asks the system to make this app the default viewer of the type; the system may ask the user
    // first. Calls done once, on the main thread.
    virtual void setDefaultViewer(const QString &type, const Callback &done) = 0;
};

// The backend of this platform: LaunchServices in builds with the Cocoa functions, else one under
// which the app is never a default app
std::unique_ptr<DefaultAppBackend> createPlatformDefaultAppBackend();

#ifdef COCOA_LOADED
// LaunchServices (defaultappmac.mm). It changes nothing unless the app runs from an app bundle and
// DefaultApp::mayChangeDefaults() allows it.
std::unique_ptr<DefaultAppBackend> createMacDefaultAppBackend();
#endif

class DefaultAppWorker;
class QThread;

// Whether Bom opens photos, and making it: one for the whole app, so every window shows the same.
// It knows nothing until asked to check(). Everything it asks the system goes to one worker thread,
// started on first use, one request at a time; checks asked for while one runs come down to one
// more after it. Answers come back as queued signals, and changed() says what the windows show may
// be different. It checks again when the app comes to the front, as the user may have changed the
// default app meanwhile.
//
// When the app is about to quit it stops asking: jobs queued on the worker don't start, answers on
// their way are dropped, and the worker's thread gets 100 ms to finish; one still inside
// LaunchServices is left behind, not waited for.
class DefaultAppController : public QObject
{
    Q_OBJECT

public:
    static DefaultAppController *instance();

    explicit DefaultAppController(std::unique_ptr<DefaultAppBackend> backend,
                                  QObject *parent = nullptr);
    ~DefaultAppController() override;

    // Puts another backend in place (tests) and forgets what the old one said
    void setBackend(std::unique_ptr<DefaultAppBackend> backend);

    // Asks the system again, on the worker; the last answer stands until the new one is in
    void check();

    // Warms the answer for the app's session: checks once, in the background, delayMsec after the
    // window first paints (whether it opened empty or with a photo), so Settings opens knowing
    static void checkAfterFirstPaint(QObject *window, int delayMsec = 2000);

    // What the app does as it is about to quit (and the controller as it goes): stops asking and
    // gives the worker 100 ms, never more
    void shutDown();

    // Whether an answer is in since the backend was set, and whether a check of this backend is
    // running or waiting (one of a backend since replaced doesn't count)
    bool hasAnswer() const { return answered; }
    bool isChecking() const
    {
        return (scanRunning && runningGeneration == generation) || scanQueued;
    }

    // By the last answer: the photo types the system knows whose default viewer isn't this app (a
    // type the system doesn't know is left out). Nothing where the app can't be a default app.
    QStringList typesToChange() const { return pending; }

    // Whether the Settings window offers "Open Photos with Bom": there is something to change, or
    // it is being changed
    bool offersAction() const { return working || !pending.isEmpty(); }

    // Whether the empty window asks too: the same, unless the user said Not Now there
    bool offersPrompt() const { return !promptDismissed && offersAction(); }

    bool isWorking() const { return working; }

    // Makes this app the default viewer of each type to change, one after the other, as the system
    // says they are now: the run starts from the first check that begins after the click (working
    // meanwhile, so the windows show it busy), never from an older one. The first type the user
    // declines ends the run. Afterwards it checks again and says how many types are left
    // (statusText()). Does nothing while working, or when the last answer left nothing to change.
    void makeDefault();

    // The user said Not Now in the empty window, which then never asks again; kept in the settings
    void dismissPrompt();
    bool isPromptDismissed() const { return promptDismissed; }

    // Reads Not Now from the settings again and checks again
    void refresh();

    // The words the Settings window and the empty window share
    static QString actionText();
    static QString promptText();
    static QString notNowText();
    // How many photo types other apps still open, in words
    static QString typesLeftText(int count);

    // After a run that left types to other apps: how many, in words; else empty
    QString statusText() const;

    // Where Not Now is kept, outside the options that Restore Defaults puts back
    static QString dismissedKey();

signals:
    // What the windows show may be different
    void changed();

private:
    // A run waits for a check to begin it, and for another to end it
    enum class Phase { None, Starting, Finishing };

    // Starts the worker's thread the first time
    void ensureWorker();
    void startScan();
    // Makes sure a check begins on the worker after now (one asked for that hasn't begun yet, else
    // one more after the one running, else a new one) and returns the stamp it will begin with
    quint64 scanAfterNow();
    // On the GUI thread: the worker's answer, stamped with when its check began
    void answer(quint64 scanGeneration, quint64 stamp, const QStringList &types);
    void setNext();

    std::shared_ptr<DefaultAppBackend> backend;
    QThread *thread = nullptr;
    DefaultAppWorker *worker = nullptr;
    bool shuttingDown = false;

    bool answered = false;
    bool scanRunning = false;
    quint64 runningGeneration = 0;
    bool scanQueued = false;
    // How many checks were sent to the worker
    quint64 scansSubmitted = 0;
    QStringList pending;
    bool promptDismissed = false;

    bool working = false;
    Phase phase = Phase::None;
    // The stamp of the first check whose answer the phase takes
    quint64 awaitedStamp = 0;
    // The run: the types still to ask for, and whether the user declined one
    QStringList runQueue;
    bool runDeclined = false;
    // Types other apps still open after the last run, or -1 before any
    int typesLeft = -1;
    // Tells answers from a backend that has since been replaced
    quint64 generation = 0;
};

#endif // DEFAULTAPP_H
