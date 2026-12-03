#ifndef DEFAULTAPP_H
#define DEFAULTAPP_H

#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

// Making Bom the app that opens photos (spec §6.9): the photo types it asks for, what it asks the
// system through, and the state the Settings window and the empty window show.
namespace DefaultApp {

// The photo types (uniform type identifiers) Bom asks to be the default viewer of: the concrete
// types Info.plist declares Bom a viewer of (dist/mac/Info.plist.in), never the broad public.image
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

    // This app's identifier as the system knows it (the bundle identifier on macOS), or empty
    // where it can't be a default app: on other systems, or a program outside an app bundle
    virtual QString appIdentifier() const = 0;

    // Whether the system knows the type (macOS 12 doesn't know AVIF or JPEG XL)
    virtual bool knowsType(const QString &type) const = 0;

    // The identifier of the app that opens files of the type, or empty if none does
    virtual QString defaultViewer(const QString &type) const = 0;

    // Asks the system to make this app the default viewer of the type. The system may ask the user
    // first. Calls done once, on the main thread, after this has returned.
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

// Whether Bom opens photos, and making it: one for the whole app, so every window shows the same.
// It asks the system the first time something wants to know, and again when the app comes to the
// front, as the user may have changed the default app meanwhile.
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

    // The photo types the system knows whose default viewer isn't this app; a type the system
    // doesn't know is left out. Nothing where the app can't be a default app.
    QStringList typesToChange();

    // Whether the Settings window offers "Open Photos with Bom": there is something to change, or
    // it is being changed
    bool offersAction();

    // Whether the empty window asks too: the same, unless the user said Not Now there
    bool offersPrompt();

    bool isWorking() const { return working; }

    // Whether it has asked the system since the last refresh, so the questions above answer at once
    bool hasAnswer() const { return queried; }

    // Starts making this app the default viewer of each type to change, one after the other, and
    // never public.image. The first type the user declines ends the run. Afterwards it asks the
    // system again and says how many types are left (statusText()). Does nothing while working.
    void makeDefault();

    // The user said Not Now in the empty window, which then never asks again; kept in the settings
    void dismissPrompt();
    bool isPromptDismissed() const { return promptDismissed; }

    // Forgets what the system said and reads Not Now from the settings again
    void refresh();

    // The words the Settings window and the empty window share
    static QString actionText();
    static QString promptText();
    static QString notNowText();

    // After a run that left types to other apps: how many, in words; else empty
    QString statusText() const;

    // Where Not Now is kept, outside the options that Restore Defaults puts back
    static QString dismissedKey();

signals:
    // What the windows show may be different
    void changed();

private:
    // Asks the system unless it has since the last refresh
    void ensureQueried();
    // Asks the system now; true if the answer differs from the last one
    bool query();
    void setNext();
    void finishRun();

    std::unique_ptr<DefaultAppBackend> backend;
    bool queried = false;
    QStringList pending;
    bool promptDismissed = false;

    bool working = false;
    // The run: the types still to ask for, and whether the user declined one
    QStringList runQueue;
    bool runDeclined = false;
    // Types other apps still open after the last run, or -1 before any
    int typesLeft = -1;
    // Tells a late answer from a run a new backend has replaced
    quint64 generation = 0;
};

#endif // DEFAULTAPP_H
