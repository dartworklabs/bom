#include "defaultapp.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QPointer>
#include <QSettings>
#include <QThread>
#include <QTimer>

// Lives on the controller's thread and does all it asks of the system there, one request at a time
class DefaultAppWorker : public QObject
{
    Q_OBJECT

public:
    // The photo types the system knows that this app isn't the default viewer of
    void scan(quint64 generation, quint64 serial, const std::shared_ptr<DefaultAppBackend> &backend)
    {
        QStringList types;
        const QString app = backend ? backend->appIdentifier() : QString();
        if (!app.isEmpty()) {
            const QStringList photoTypes = DefaultApp::photoContentTypes();
            for (const QString &type : photoTypes) {
                if (!backend->knowsType(type))
                    continue;
                if (backend->defaultViewer(type).compare(app, Qt::CaseInsensitive) != 0)
                    types << type;
            }
        }
        emit scanned(generation, serial, types);
    }

signals:
    void scanned(quint64 generation, quint64 serial, const QStringList &types);
};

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
        QMetaObject::invokeMethod(
                QCoreApplication::instance(), [done, result]() { done(result); },
                Qt::QueuedConnection);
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

// How long quitting waits for the worker's thread
constexpr unsigned long QuitWaitMsec = 100;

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
    promptDismissed = QSettings().value(dismissedKey(), false).toBool();

    if (auto *application = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        // The user may have picked another app in Finder while Bom was in the back
        connect(application, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive && answered && !working)
                        check();
                });
        // Before Qt tears the application down, so nothing posts to it after
        connect(application, &QCoreApplication::aboutToQuit, this, &DefaultAppController::shutDown);
    }
}

DefaultAppController::~DefaultAppController()
{
    shutDown();
}

void DefaultAppController::shutDown()
{
    if (shuttingDown)
        return;
    shuttingDown = true;
    scanRunning = false;
    scanQueued = false;
    if (!thread)
        return;
    // The worker's answers reach nothing from now on, and requests not begun are dropped
    disconnect(worker, nullptr, this, nullptr);
    thread->quit();
    if (thread->wait(QuitWaitMsec)) {
        delete worker;
        delete thread;
    } else {
        // Still inside LaunchServices: leave it to finish on its own. Deleting a running thread
        // would abort, so it and its worker are let go, never deleted.
        thread->setParent(nullptr);
    }
    worker = nullptr;
    thread = nullptr;
}

void DefaultAppController::setBackend(std::unique_ptr<DefaultAppBackend> newBackend)
{
    // A run or check of the old backend ends here; its late answers are dropped
    ++generation;
    backend = std::move(newBackend);
    answered = false;
    pending.clear();
    working = false;
    phase = Phase::None;
    runQueue.clear();
    runDeclined = false;
    typesLeft = -1;
    emit changed();
}

void DefaultAppController::checkAfterFirstPaint(QObject *window, int delayMsec)
{
    if (window)
        window->installEventFilter(new FirstPaintWatcher(delayMsec, window));
}

void DefaultAppController::ensureWorker()
{
    if (thread)
        return;
    thread = new QThread(this);
    thread->setObjectName(QStringLiteral("Bom default app"));
    worker = new DefaultAppWorker;
    worker->moveToThread(thread);
    connect(worker, &DefaultAppWorker::scanned, this, &DefaultAppController::answer);
    thread->start();
}

void DefaultAppController::check()
{
    if (shuttingDown)
        return;
    if (scanRunning) {
        scanQueued = true;
        return;
    }
    startScan();
}

void DefaultAppController::startScan()
{
    if (shuttingDown)
        return;
    ensureWorker();
    scanRunning = true;
    runningGeneration = generation;
    const quint64 serial = ++lastSerial;
    const quint64 scanGeneration = generation;
    const std::shared_ptr<DefaultAppBackend> asked = backend;
    DefaultAppWorker *onThread = worker;
    QMetaObject::invokeMethod(
            onThread,
            [onThread, scanGeneration, serial, asked]() {
                onThread->scan(scanGeneration, serial, asked);
            },
            Qt::QueuedConnection);
}

quint64 DefaultAppController::scanAfterNow()
{
    if (scanRunning) {
        scanQueued = true;
        return lastSerial + 1;
    }
    startScan();
    return lastSerial;
}

void DefaultAppController::answer(quint64 scanGeneration, quint64 serial, const QStringList &types)
{
    scanRunning = false;
    if (scanQueued && !shuttingDown) {
        scanQueued = false;
        startScan();
    }
    if (scanGeneration != generation)
        return;

    bool notify = !answered || types != pending;
    if (typesLeft >= 0 && types != pending)
        typesLeft = types.size();
    answered = true;
    pending = types;
    // A run starts from, and ends with, the first check that began after the click and after its
    // last request
    bool startRun = false;
    if (phase != Phase::None && serial >= awaitedSerial) {
        if (phase == Phase::Finishing) {
            working = false;
            typesLeft = pending.size();
        } else if (pending.isEmpty()) {
            // Done elsewhere meanwhile
            working = false;
            typesLeft = 0;
        } else {
            startRun = true;
        }
        phase = Phase::None;
        notify = true;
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
    if (shuttingDown || working || !answered || pending.isEmpty() || !backend)
        return;
    working = true;
    runQueue.clear();
    runDeclined = false;
    typesLeft = -1;
    phase = Phase::Starting;
    awaitedSerial = scanAfterNow();
    emit changed();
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
    // Quitting: nothing more is asked
    if (shuttingDown)
        return;
    if (runQueue.isEmpty() || runDeclined || !backend) {
        // What the system says now, whatever each request answered
        phase = Phase::Finishing;
        awaitedSerial = scanAfterNow();
        return;
    }
    const QString type = runQueue.takeFirst();
    const quint64 run = generation;
    const QPointer<DefaultAppController> self(this);
    // Comes on the main thread
    const DefaultAppBackend::Callback done = [self, run,
                                              type](const DefaultAppBackend::Result &result) {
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
    };
    // On the worker too, after any check before it: before macOS 12 the change blocks
    ensureWorker();
    const std::shared_ptr<DefaultAppBackend> asked = backend;
    QMetaObject::invokeMethod(
            worker, [asked, type, done]() { asked->setDefaultViewer(type, done); },
            Qt::QueuedConnection);
}

#include "defaultapp.moc"
