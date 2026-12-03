#include "defaultapp.h"

#include <QCoreApplication>
#include <QMetaObject>

#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace {

// Hands the result to the main thread, after the caller has returned; an answer that comes after
// the app has shut down is dropped
void deliver(const DefaultAppBackend::Callback &done, const DefaultAppBackend::Result &result)
{
    QCoreApplication *application = QCoreApplication::instance();
    if (!application)
        return;
    QMetaObject::invokeMethod(
            application, [done, result]() { done(result); }, Qt::QueuedConnection);
}

DefaultAppBackend::Result failure(const QString &error)
{
    DefaultAppBackend::Result result;
    result.error = error;
    return result;
}

// Whether the error says the user turned down the change when macOS asked
bool isDeclined(NSError *error)
{
    if ([error.domain isEqualToString:NSCocoaErrorDomain])
        return error.code == NSUserCancelledError;
    if ([error.domain isEqualToString:NSOSStatusErrorDomain])
        return error.code == userCanceledErr;
    return false;
}

// LaunchServices: NSWorkspace from macOS 12, which asks the user when macOS wants to, and the
// older LaunchServices calls before it
class MacDefaultAppBackend : public DefaultAppBackend
{
public:
    QString appIdentifier() const override
    {
        // Only an app bundle can be a default app, so not a program built for tests
        NSBundle *bundle = [NSBundle mainBundle];
        if (![bundle.bundlePath.pathExtension.lowercaseString isEqualToString:@"app"]
            || !bundle.bundleIdentifier)
            return {};
        return QString::fromNSString(bundle.bundleIdentifier);
    }

    bool knowsType(const QString &type) const override
    {
        if (@available(macOS 11.0, *)) {
            UTType *contentType = [UTType typeWithIdentifier:type.toNSString()];
            return contentType && contentType.declared;
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        return UTTypeIsDeclared((CFStringRef)type.toNSString());
#pragma clang diagnostic pop
    }

    QString defaultViewer(const QString &type) const override
    {
        if (@available(macOS 12.0, *)) {
            UTType *contentType = [UTType typeWithIdentifier:type.toNSString()];
            if (!contentType)
                return {};
            NSURL *appUrl =
                    [[NSWorkspace sharedWorkspace] URLForApplicationToOpenContentType:contentType];
            if (!appUrl)
                return {};
            return QString::fromNSString([NSBundle bundleWithURL:appUrl].bundleIdentifier);
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        CFStringRef handler = LSCopyDefaultRoleHandlerForContentType((CFStringRef)type.toNSString(),
                                                                     kLSRolesViewer);
#pragma clang diagnostic pop
        if (!handler)
            return {};
        const QString identifier = QString::fromCFString(handler);
        CFRelease(handler);
        return identifier;
    }

    void setDefaultViewer(const QString &type, const Callback &done) override
    {
        const QString app = appIdentifier();
        if (app.isEmpty()) {
            deliver(done, failure(QStringLiteral("Bom isn't running from an app bundle")));
            return;
        }
        // A build for manual testing must not become the user's photo viewer
        if (!DefaultApp::mayChangeDefaults()) {
            deliver(done,
                    failure(QStringLiteral("Builds for manual testing don't change default apps "
                                           "(set BOM_TEST_ALLOW_DEFAULT_APP=1 to let them)")));
            return;
        }

        if (@available(macOS 12.0, *)) {
            UTType *contentType = [UTType typeWithIdentifier:type.toNSString()];
            if (!contentType) {
                deliver(done, failure(QStringLiteral("macOS doesn't know this type")));
                return;
            }
            // macOS may ask the user first; the answer comes on another queue
            const Callback callback = done;
            [[NSWorkspace sharedWorkspace]
                    setDefaultApplicationAtURL:[NSBundle mainBundle].bundleURL
                             toOpenContentType:contentType
                             completionHandler:^(NSError *error) {
                                 Result result;
                                 result.ok = error == nil;
                                 if (error) {
                                     result.declined = isDeclined(error);
                                     result.error =
                                             QString::fromNSString(error.localizedDescription);
                                 }
                                 deliver(callback, result);
                             }];
            return;
        }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        const OSStatus status = LSSetDefaultRoleHandlerForContentType(
                (CFStringRef)type.toNSString(), kLSRolesViewer, (CFStringRef)app.toNSString());
#pragma clang diagnostic pop
        Result result;
        result.ok = status == noErr;
        if (!result.ok)
            result.error = QStringLiteral("LaunchServices error %1").arg(status);
        deliver(done, result);
    }
};

} // namespace

std::unique_ptr<DefaultAppBackend> createMacDefaultAppBackend()
{
    return std::unique_ptr<DefaultAppBackend>(new MacDefaultAppBackend);
}
