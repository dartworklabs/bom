#include "defaultapp.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QGuiApplication>
#include <QPointer>
#include <QSettings>
#include <QTimer>

namespace {

// Where the app can't be a default app: other systems, and macOS builds without the Cocoa
// functions
class NullDefaultAppBackend : public DefaultAppBackend
{
public:
    QString appIdentifier() const override { return {}; }
    bool knowsType(const QString &type) const override
    {
        Q_UNUSED(type)
        return false;
    }
    QString defaultViewer(const QString &type) const override
    {
        Q_UNUSED(type)
        return {};
    }
    void setDefaultViewer(const QString &type, const Callback &done) override
    {
        Q_UNUSED(type)
        Result result;
        result.error = QStringLiteral("This system has no default apps Bom can set");
        QTimer::singleShot(0, QCoreApplication::instance(), [done, result]() { done(result); });
    }
};

// Checks once, a while after the window it watches first paints, if nothing has asked yet
class FirstPaintWatcher : public QObject
{
public:
    FirstPaintWatcher(int delayMsec, QObject *window) : QObject(window), delay(delayMsec) { }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Paint) {
            watched->removeEventFilter(this);
            // On the application, so closing the window doesn't call it off
            QTimer::singleShot(delay, QCoreApplication::instance(), []() {
                auto *controller = DefaultAppController::instance();
                if (!controller->hasAnswer() && !controller->isChecking())
                    controller->check();
            });
            deleteLater();
        }
        return false;
    }

private:
    int delay;
};

// On a worker thread: the photo types the system knows that this app isn't the default viewer of
QStringList typesNotOpenedBy(const DefaultAppBackend &backend)
{
    QStringList types;
    const QString app = backend.appIdentifier();
    if (app.isEmpty())
        return types;
    const QStringList photoTypes = DefaultApp::photoContentTypes();
    for (const QString &type : photoTypes) {
        if (!backend.knowsType(type))
            continue;
        if (backend.defaultViewer(type).compare(app, Qt::CaseInsensitive) != 0)
            types << type;
    }
    return types;
}

} // namespace

QStringList DefaultApp::photoContentTypes()
{
    // The owner's choice (2026-12-03): photo formats and RAW, not SVG, PSD, icons, EXR, HDR, DDS
    // or the netpbm and X11 formats, which Info.plist declares for Open With only. The order is
    // the order of the requests, the common ones first. The RAW types are the system's types for
    // the extensions Bom's RAW reader (kimg_raw, LibRaw) declares; extensions macOS has no type
    // for, or another type (.sti), are left out. Keep it the same as the first document type in
    // dist/mac/Info.plist.in; InfoPlistTests checks both against the readers.
    return {
        QStringLiteral("public.jpeg"),
        QStringLiteral("public.heic"),
        QStringLiteral("public.png"),
        QStringLiteral("public.heif"),
        QStringLiteral("com.compuserve.gif"),
        QStringLiteral("org.webmproject.webp"),
        QStringLiteral("public.avif"),
        QStringLiteral("public.jpeg-xl"),
        QStringLiteral("public.tiff"),
        QStringLiteral("com.microsoft.bmp"),
        QStringLiteral("public.jpeg-2000"),
        // RAW
        QStringLiteral("com.adobe.raw-image"),
        QStringLiteral("com.canon.cr2-raw-image"),
        QStringLiteral("com.canon.cr3-raw-image"),
        QStringLiteral("com.canon.crw-raw-image"),
        QStringLiteral("com.nikon.raw-image"),
        QStringLiteral("com.nikon.nrw-raw-image"),
        QStringLiteral("com.sony.arw-raw-image"),
        QStringLiteral("com.sony.sr2-raw-image"),
        QStringLiteral("com.sony.raw-image"),
        QStringLiteral("com.fuji.raw-image"),
        QStringLiteral("com.olympus.raw-image"),
        QStringLiteral("com.panasonic.rw2-raw-image"),
        QStringLiteral("com.panasonic.raw-image"),
        QStringLiteral("com.pentax.raw-image"),
        QStringLiteral("com.leica.rwl-raw-image"),
        QStringLiteral("com.samsung.raw-image"),
        QStringLiteral("com.hasselblad.3fr-raw-image"),
        QStringLiteral("com.hasselblad.fff-raw-image"),
        QStringLiteral("com.phaseone.raw-image"),
        QStringLiteral("com.leafamerica.raw-image"),
        QStringLiteral("com.konicaminolta.raw-image"),
        QStringLiteral("com.kodak.raw-image"),
        QStringLiteral("com.epson.raw-image"),
    };
}

bool DefaultApp::mayChangeDefaults(bool testBuild, const QByteArray &allowValue)
{
    return !testBuild || allowValue == "1";
}

bool DefaultApp::mayChangeDefaults()
{
#ifdef QV_TEST_IDENTITY
    return mayChangeDefaults(true, qgetenv("BOM_TEST_ALLOW_DEFAULT_APP"));
#else
    return mayChangeDefaults(false, QByteArray());
#endif
}

std::unique_ptr<DefaultAppBackend> createPlatformDefaultAppBackend()
{
#ifdef COCOA_LOADED
    return createMacDefaultAppBackend();
#else
    return std::unique_ptr<DefaultAppBackend>(new NullDefaultAppBackend);
#endif
}

DefaultAppController *DefaultAppController::instance()
{
    static QPointer<DefaultAppController> controller;
    if (!controller) {
        controller = new DefaultAppController(createPlatformDefaultAppBackend(),
                                              QCoreApplication::instance());
    }
    return controller;
}

DefaultAppController::DefaultAppController(std::unique_ptr<DefaultAppBackend> newBackend,
                                           QObject *parent)
    : QObject(parent), backend(std::move(newBackend))
{
    // One question at a time
    pool.setMaxThreadCount(1);
    promptDismissed = QSettings().value(dismissedKey(), false).toBool();

    // The user may have picked another app in Finder while Bom was in the back
    if (auto *application = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(application, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive && answered && !working)
                        check();
                });
    }
}

DefaultAppController::~DefaultAppController()
{
    // A worker still asking posts its answer to this object, so it must finish first
    pool.waitForDone();
}

void DefaultAppController::setBackend(std::unique_ptr<DefaultAppBackend> newBackend)
{
    // A run or check of the old backend ends here; its late answers are dropped
    ++generation;
    backend = std::move(newBackend);
    answered = false;
    pending.clear();
    working = false;
    starting = false;
    runQueue.clear();
    runDeclined = false;
    finishing = false;
    typesLeft = -1;
    emit changed();
}

bool DefaultAppController::waitForAnswer(int msecs)
{
    if (answered)
        return true;
    check();
    // Without an event loop: wait for the worker, then take the answer it posted
    QElapsedTimer timer;
    timer.start();
    while (!answered && checking) {
        const qint64 left = msecs - timer.elapsed();
        if (left <= 0)
            break;
        pool.waitForDone(int(left));
        QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    }
    return answered;
}

void DefaultAppController::checkAfterFirstPaint(QObject *window, int delayMsec)
{
    if (window)
        window->installEventFilter(new FirstPaintWatcher(delayMsec, window));
}

void DefaultAppController::check()
{
    if (checking) {
        checkAgain = true;
        return;
    }
    checking = true;
    checkingGeneration = generation;
    const std::shared_ptr<DefaultAppBackend> asked = backend;
    const quint64 checkGeneration = generation;
    pool.start([this, asked, checkGeneration]() {
        const QStringList types = asked ? typesNotOpenedBy(*asked) : QStringList();
        // The controller waits for this worker before it goes, so it is still there
        QMetaObject::invokeMethod(
                this, [this, checkGeneration, types]() { answer(checkGeneration, types); },
                Qt::QueuedConnection);
    });
}

void DefaultAppController::answer(quint64 checkGeneration, const QStringList &types)
{
    checking = false;
    const bool again = checkAgain;
    checkAgain = false;
    if (again)
        check();
    if (checkGeneration != generation)
        return;

    bool notify = !answered || types != pending;
    if (typesLeft >= 0 && types != pending)
        typesLeft = types.size();
    answered = true;
    pending = types;
    // The checks a run starts and ends with began after the click and after its last request; one
    // asked for meanwhile comes after them, so wait for that
    bool startRun = false;
    if (finishing && !again) {
        finishing = false;
        working = false;
        typesLeft = pending.size();
        notify = true;
    } else if (starting && !again) {
        starting = false;
        if (pending.isEmpty()) {
            // Done elsewhere meanwhile
            working = false;
            typesLeft = 0;
            notify = true;
        } else {
            startRun = true;
        }
    }
    if (notify)
        emit changed();
    if (startRun) {
        runQueue = pending;
        runDeclined = false;
        setNext();
    }
}

void DefaultAppController::makeDefault()
{
    if (working || !answered || pending.isEmpty() || !backend)
        return;
    working = true;
    starting = true;
    finishing = false;
    runQueue.clear();
    runDeclined = false;
    typesLeft = -1;
    emit changed();
    // From what the system says now: a check already on the way may have begun before the user
    // changed something, so the run waits for one that begins after the click
    check();
}

void DefaultAppController::dismissPrompt()
{
    QSettings().setValue(dismissedKey(), true);
    if (promptDismissed)
        return;
    promptDismissed = true;
    emit changed();
}

void DefaultAppController::refresh()
{
    promptDismissed = QSettings().value(dismissedKey(), false).toBool();
    emit changed();
    check();
}

QString DefaultAppController::actionText()
{
    return tr("Open Photos with Bom");
}

QString DefaultAppController::promptText()
{
    return tr("Photos open in another app.");
}

QString DefaultAppController::notNowText()
{
    return tr("Not Now");
}

QString DefaultAppController::typesLeftText(int count)
{
    // Two sentences rather than a plural form: English has no catalog of its own to supply one
    if (count == 1)
        return tr("1 photo type still opens in another app.");
    return tr("%1 photo types still open in another app.").arg(count);
}

QString DefaultAppController::statusText() const
{
    if (working || typesLeft <= 0 || pending.isEmpty())
        return {};
    return typesLeftText(typesLeft);
}

QString DefaultAppController::dismissedKey()
{
    return QStringLiteral("defaultapp/promptdismissed");
}

void DefaultAppController::setNext()
{
    if (runQueue.isEmpty() || runDeclined || !backend) {
        // What the system says now, whatever each request answered
        finishing = true;
        if (checking)
            checkAgain = true;
        else
            check();
        return;
    }
    const QString type = runQueue.takeFirst();
    const quint64 run = generation;
    const QPointer<DefaultAppController> self(this);
    backend->setDefaultViewer(type, [self, run, type](const DefaultAppBackend::Result &result) {
        if (!self || self->generation != run || !self->working)
            return;
        if (!result.ok) {
            qInfo("Bom didn't become the default viewer of %s%s: %s", qPrintable(type),
                  result.declined ? " (declined)" : "", qPrintable(result.error));
        }
        // The user said no: asking about the rest would only ask again
        if (result.declined)
            self->runDeclined = true;
        self->setNext();
    });
}
