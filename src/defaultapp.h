#ifndef DEFAULTAPP_H
#define DEFAULTAPP_H

#include <QObject>
#include <QStringList>

class QTimer;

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

} // namespace DefaultApp

// What the controller asks of the system: LaunchServices on macOS, nothing anywhere else, and a
// stand-in in tests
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

    // The three questions may take a while (LaunchServices reads its database and the apps'
    // bundles), so the controller asks them on a worker thread, never the GUI's: they must be safe
    // to call from any thread.

    // This app's identifier as the system knows it (the bundle identifier on macOS), or empty
    // where it can't be a default app: on other systems, or a program outside an app bundle
    virtual QString appIdentifier() const = 0;

    // Whether the system knows the type (macOS 12 doesn't know AVIF or JPEG XL)
    virtual bool knowsType(const QString &type) const = 0;

    // The identifier of the app that opens files of the type, or empty if none does
    virtual QString defaultViewer(const QString &type) const = 0;

    // Asks the system to make this app the default viewer of the type; the system may ask the user
    // first. Called on the main thread, it returns at once and does any work that may block
    // elsewhere. Calls done once, on the main thread, after it has returned.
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

// Where a check's worker leaves its answer: the controller while it exists, nothing after
struct DefaultAppMailbox;

// Whether Bom opens photos, and making it: one for the whole app, so every window shows the same.
// It knows nothing until asked to check(), which asks the system on a thread of its own and emits
// changed() when the answer is in. It checks again when the app comes to the front, as the user
// may have changed the default app meanwhile.
//
// Nothing waits for a check's thread: a read LaunchServices never answers holds up neither quitting
// (the controller goes at once, and an answer after that is dropped) nor the action (a check a
// click or a run's end waits for gives up after phaseTimeout()).
class DefaultAppController : public QObject
{
    Q_OBJECT

public:
    static DefaultAppController *instance();

    explicit DefaultAppController(std::unique_ptr<DefaultAppBackend> backend,
                                  QObject *parent = nullptr);
    ~DefaultAppController() override;

    // Puts another backend in place (tests) and forgets what the old one said; a check of the old
    // one is given up
    void setBackend(std::unique_ptr<DefaultAppBackend> backend);

    // How long the action waits for the check a click starts with, or a run ends with, before it
    // gives the action back as it was: 10 s, shorter in tests
    void setPhaseTimeout(int msec) { phaseTimeout = msec; }

    // Asks the system again, off the GUI thread; the last answer stands until the new one is in.
    // A check already on the way is followed by one more.
    void check();

    // Asks the system unless an answer is in, and waits at most this long for the answer, so a
    // window can lay out once with it; true if it is in. The GUI waits at most that long.
    bool waitForAnswer(int msecs);

    // Warms the answer for the app's session: checks once, in the background, delayMsec after the
    // window first paints (whether it opened empty or with a photo), so Settings opens knowing
    static void checkAfterFirstPaint(QObject *window, int delayMsec = 2000);

    // Whether an answer is in since the backend was set, and whether a check is on the way (one
    // given up doesn't count)
    bool hasAnswer() const { return answered; }
    bool isChecking() const { return checking; }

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
    // says they are now: it checks again first (working meanwhile, so the windows show it busy) and
    // runs from that answer, never from an older one. The first type the user declines ends the
    // run. Afterwards it checks again and says how many types are left (statusText()). Does nothing
    // while working, or when the last answer left nothing to change.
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
    // On the GUI thread: the answer of a check; one given up since is dropped
    void answer(quint64 serial, const QStringList &types);
    void setNext();
    // Gives up the check on the way: its answer will be dropped, and the next check starts afresh
    void abandonCheck();
    // The check a click or a run's end waits for didn't answer in time
    void phaseTimedOut();

    // Shared with the check's thread, which may outlive a backend swap and the controller
    std::shared_ptr<DefaultAppBackend> backend;
    std::shared_ptr<DefaultAppMailbox> mailbox;
    bool answered = false;
    bool checking = false;
    // The check on the way, or the last one
    quint64 checkSerial = 0;
    bool checkAgain = false;
    QTimer *phaseTimer;
    int phaseTimeout = 10000;
    QStringList pending;
    bool promptDismissed = false;

    bool working = false;
    // The run: whether the check it starts from is on the way, the types still to ask for, whether
    // the user declined one, and whether its last check is on the way
    bool starting = false;
    QStringList runQueue;
    bool runDeclined = false;
    bool finishing = false;
    // Types other apps still open after the last run, or -1 before any
    int typesLeft = -1;
    // Tells a late answer from a backend that has since been replaced
    quint64 generation = 0;
};

#endif // DEFAULTAPP_H
