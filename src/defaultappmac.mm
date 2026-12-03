#include "defaultapp.h"

#include <thread>

#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <dispatch/dispatch.h>

namespace {

// Hands the result to the main thread through the main queue, so nothing of Qt's is touched on the
// thread the answer came on; the controller there checks that it is still around
void deliverOnMain(const DefaultAppBackend::Callback &done, const DefaultAppBackend::Result &result)
{
    dispatch_async(dispatch_get_main_queue(), ^{ done(result); });
}

DefaultAppBackend::Result failure(const QString &error)
{
    DefaultAppBackend::Result result;
    result.error = error;
    return result;
}

// The app's bundle identifier, or empty outside an app bundle: only an app bundle can be a default
// app, so not a program built for tests
QString bundleIdentifier()
{
    @autoreleasepool {
        NSBundle *bundle = [NSBundle mainBundle];
        if (![bundle.bundlePath.pathExtension.lowercaseString isEqualToString:@"app"]
            || !bundle.bundleIdentifier)
            return {};
        return QString::fromNSString(bundle.bundleIdentifier);
    }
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
// older LaunchServices calls before it. The questions run on the controller's worker thread and
// the change on a thread of its own, each in its own autorelease pool.
class MacDefaultAppBackend : public DefaultAppBackend
{
public:
    QString appIdentifier() const override { return bundleIdentifier(); }

    bool knowsType(const QString &type) const override
    {
        @autoreleasepool {
            if (@available(macOS 11.0, *)) {
                UTType *contentType = [UTType typeWithIdentifier:type.toNSString()];
                return contentType && contentType.declared;
            }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            return UTTypeIsDeclared((CFStringRef)type.toNSString());
#pragma clang diagnostic pop
        }
    }

    QString defaultViewer(const QString &type) const override
    {
        @autoreleasepool {
            if (@available(macOS 12.0, *)) {
                UTType *contentType = [UTType typeWithIdentifier:type.toNSString()];
                if (!contentType)
                    return {};
                NSURL *appUrl = [[NSWorkspace sharedWorkspace]
                        URLForApplicationToOpenContentType:contentType];
                if (!appUrl)
                    return {};
                return QString::fromNSString([NSBundle bundleWithURL:appUrl].bundleIdentifier);
            }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            CFStringRef handler = LSCopyDefaultRoleHandlerForContentType(
                    (CFStringRef)type.toNSString(), kLSRolesViewer);
#pragma clang diagnostic pop
            if (!handler)
                return {};
            const QString identifier = QString::fromCFString(handler);
            CFRelease(handler);
            return identifier;
        }
    }

    void setDefaultViewer(const QString &type, const Callback &done) override
    {
        // Off the GUI thread: the type and bundle lookups, and before macOS 12 the change itself. A
        // thread nothing joins (not Qt's pool, which the app waits for when it quits), so a slow
        // LaunchServices never holds up quitting.
        std::thread([type, done]() {
            @autoreleasepool {
                change(type, done);
            }
        }).detach();
    }

private:
    // On the change's own thread
    static void change(const QString &type, const Callback &done)
    {
        const QString app = bundleIdentifier();
        if (app.isEmpty()) {
            deliverOnMain(done, failure(QStringLiteral("Bom isn't running from an app bundle")));
            return;
        }
        // A build for manual testing must not become the user's photo viewer
        if (!DefaultApp::mayChangeDefaults()) {
            deliverOnMain(done,
                          failure(QStringLiteral("Builds for manual testing don't change default "
                                                 "apps (set BOM_TEST_ALLOW_DEFAULT_APP=1 to let "
                                                 "them)")));
            return;
        }

        if (@available(macOS 12.0, *)) {
            UTType *contentType = [UTType typeWithIdentifier:type.toNSString()];
            if (!contentType) {
                deliverOnMain(done, failure(QStringLiteral("macOS doesn't know this type")));
                return;
            }
            NSURL *appUrl = [NSBundle mainBundle].bundleURL;
            // Asked from the main queue (the blocks keep the type and URL); macOS may ask the user
            // first, and answers on a queue of its own
            dispatch_async(dispatch_get_main_queue(), ^{
                [[NSWorkspace sharedWorkspace]
                        setDefaultApplicationAtURL:appUrl
                                 toOpenContentType:contentType
                                 completionHandler:^(NSError *error) {
                                     Result result;
                                     result.ok = error == nil;
                                     if (error) {
                                         result.declined = isDeclined(error);
                                         result.error =
                                                 QString::fromNSString(error.localizedDescription);
                                     }
                                     deliverOnMain(done, result);
                                 }];
            });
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
        deliverOnMain(done, result);
    }
};

} // namespace

std::unique_ptr<DefaultAppBackend> createMacDefaultAppBackend()
{
    return std::unique_ptr<DefaultAppBackend>(new MacDefaultAppBackend);
}
