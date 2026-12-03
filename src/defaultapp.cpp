#include "defaultapp.h"

#include <QCoreApplication>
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

const QString broadImageType = QStringLiteral("public.image");

} // namespace

QStringList DefaultApp::photoContentTypes()
{
    // The order is the order of the requests: the common photos first. Keep it the same as the
    // concrete types in dist/mac/Info.plist.in (InfoPlistTests compares them). Apple's PICT
    // (com.apple.pict) isn't one: Bom reads Softimage's PIC, which macOS takes for PICT by the
    // .pic extension, so that one stays with the extensions.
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
        QStringLiteral("public.camera-raw-image"),
        QStringLiteral("com.microsoft.bmp"),
        QStringLiteral("public.svg-image"),
        QStringLiteral("com.adobe.photoshop-image"),
        QStringLiteral("com.truevision.tga-image"),
        QStringLiteral("com.sgi.sgi-image"),
        QStringLiteral("com.microsoft.ico"),
        QStringLiteral("com.apple.icns"),
        QStringLiteral("com.ilm.openexr-image"),
        QStringLiteral("public.radiance"),
        QStringLiteral("public.pbm"),
        QStringLiteral("public.xbitmap-image"),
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

    // The user may have picked another app in Finder while Bom was in the back
    if (auto *application = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(application, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive && queried && !working && query())
                        emit changed();
                });
    }
}

DefaultAppController::~DefaultAppController() = default;

void DefaultAppController::setBackend(std::unique_ptr<DefaultAppBackend> newBackend)
{
    // A run of the old backend ends here; its late answers are dropped
    ++generation;
    backend = std::move(newBackend);
    queried = false;
    pending.clear();
    working = false;
    runQueue.clear();
    runDeclined = false;
    typesLeft = -1;
    emit changed();
}

QStringList DefaultAppController::typesToChange()
{
    ensureQueried();
    return pending;
}

bool DefaultAppController::offersAction()
{
    return working || !typesToChange().isEmpty();
}

bool DefaultAppController::offersPrompt()
{
    return !promptDismissed && offersAction();
}

void DefaultAppController::makeDefault()
{
    if (working)
        return;
    ensureQueried();
    if (pending.isEmpty())
        return;
    working = true;
    runQueue = pending;
    runDeclined = false;
    typesLeft = -1;
    emit changed();
    setNext();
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
    queried = false;
    emit changed();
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

QString DefaultAppController::statusText() const
{
    if (working || typesLeft <= 0 || pending.isEmpty())
        return {};
    // Two sentences rather than a plural form: English has no catalog of its own to supply one
    if (typesLeft == 1)
        return tr("1 photo type still opens in another app.");
    return tr("%1 photo types still open in another app.").arg(typesLeft);
}

QString DefaultAppController::dismissedKey()
{
    return QStringLiteral("defaultapp/promptdismissed");
}

void DefaultAppController::ensureQueried()
{
    if (!queried)
        query();
}

bool DefaultAppController::query()
{
    QStringList types;
    const QString app = backend ? backend->appIdentifier() : QString();
    if (!app.isEmpty()) {
        const QStringList photoTypes = DefaultApp::photoContentTypes();
        for (const QString &type : photoTypes) {
            if (type == broadImageType || !backend->knowsType(type))
                continue;
            if (backend->defaultViewer(type).compare(app, Qt::CaseInsensitive) != 0)
                types << type;
        }
    }
    queried = true;
    const bool differs = types != pending;
    pending = types;
    // What a run left behind follows what the system says now
    if (differs && typesLeft >= 0)
        typesLeft = pending.size();
    return differs;
}

void DefaultAppController::setNext()
{
    if (runQueue.isEmpty() || runDeclined || !backend) {
        finishRun();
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

void DefaultAppController::finishRun()
{
    working = false;
    runQueue.clear();
    // What the system says now, whatever each request answered
    query();
    typesLeft = pending.size();
    emit changed();
}
