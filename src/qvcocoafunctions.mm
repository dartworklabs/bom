#include "actionmanager.h"
#include "qvcocoafunctions.h"

#include <QUrl>
#include <QDebug>
#include <QFileIconProvider>
#include <QCollator>
#include <QWidget>

#import <Cocoa/Cocoa.h>

static void fixNativeMenuEccentricities(QMenu *menu, NSMenu *nativeMenu)
{
    // Stop menu items with no actions being disabled automatically
    [nativeMenu setAutoenablesItems:false];
    int i = 0;
    for (NSMenuItem *item in nativeMenu.itemArray) {
        // Set menu items as disabled again (setAutoenablesItems resets them all to enabled)
        [item setEnabled:menu->actions().value(i)->isEnabled()];
        // Update each item so the submenus actually show up
        [nativeMenu.delegate menu:nativeMenu updateItem:item atIndex:0 shouldCancel:false];
        // Hide shortcuts from menu as is typical for context menus
        [item setKeyEquivalent:@""];
        if (item.hasSubmenu) {
            // Stop items with submenus from being clickable
            [item setAction:nil];

            // Do all this stuff for all items within submenu
            fixNativeMenuEccentricities(menu->actions().value(i)->menu(), item.submenu);
        }
        i++;
    }
}

void QVCocoaFunctions::showMenu(QMenu *menu, const QPoint &point, QWindow *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());

    NSMenu *nativeMenu = menu->toNSMenu();
    fixNativeMenuEccentricities(menu, nativeMenu);

    NSPoint transposedPoint =
            QPoint(point.x(), static_cast<int>(view.frame.size.height) - point.y()).toCGPoint();
    NSGraphicsContext *graphicsContext = [NSGraphicsContext currentContext];

    // Synthesize event to open menu
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown
                                        location:transposedPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:view.window.windowNumber
                                         context:graphicsContext
                                     eventNumber:0
                                      clickCount:0
                                        pressure:1];
    [NSMenu popUpContextMenu:nativeMenu withEvent:event forView:view];

    // Send left and right up events to replace ones that aren't sent automatically
    NSEvent *eventRightUp = [NSEvent mouseEventWithType:NSEventTypeRightMouseUp
                                               location:transposedPoint
                                          modifierFlags:0
                                              timestamp:0
                                           windowNumber:view.window.windowNumber
                                                context:graphicsContext
                                            eventNumber:0
                                             clickCount:0
                                               pressure:1];
    [view rightMouseUp:eventRightUp];

    NSEvent *eventLeftUp = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                                              location:transposedPoint
                                         modifierFlags:0
                                             timestamp:0
                                          windowNumber:view.window.windowNumber
                                               context:graphicsContext
                                           eventNumber:0
                                            clickCount:0
                                              pressure:1];
    [view mouseUp:eventLeftUp];
}

void QVCocoaFunctions::setUserDefaults()
{
    [[NSUserDefaults standardUserDefaults] setBool:NO forKey:@"NSFullScreenMenuItemEverywhere"];
}

// This function should only be enabled once because it sets observers
void QVCocoaFunctions::setFullSizeContentView(QWindow *window, const bool enable)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());

    // Make sure the requested state isn't already in effect
    if (enable == (view.window.styleMask & NSWindowStyleMaskFullSizeContentView))
        return;

    // Changing the style mask causes the window to resize, so snapshot the original size
    NSRect originalFrame = view.window.frame;

    if (enable) {
        // Proceed only if this Qt and macOS version combination is already using layer-backed view
        if (!view.wantsLayer)
            return;
        view.window.styleMask |= NSWindowStyleMaskFullSizeContentView;
    } else {
        view.window.styleMask &= ~NSWindowStyleMaskFullSizeContentView;
    }

    // Restore original size after style mask change
    [view.window setFrame:originalFrame display:YES];

#if QT_VERSION < QT_VERSION_CHECK(6, 2, 0)
    // workaround for QTBUG-69975
    if (enable) {
        [[NSNotificationCenter defaultCenter]
                addObserverForName:NSWindowDidExitFullScreenNotification
                            object:view.window
                             queue:nil
                        usingBlock:^(NSNotification *notification) {
                            auto *window = reinterpret_cast<NSWindow *>(notification.object);
                            window.styleMask |= NSWindowStyleMaskFullSizeContentView;
                        }];

        [[NSNotificationCenter defaultCenter]
                addObserverForName:NSWindowDidEnterFullScreenNotification
                            object:view.window
                             queue:nil
                        usingBlock:^(NSNotification *notification) {
                            auto *window = reinterpret_cast<NSWindow *>(notification.object);
                            window.styleMask |= NSWindowStyleMaskFullSizeContentView;
                        }];
    }
#endif
}

void QVCocoaFunctions::setTitlebarHidden(bool isHidden, QWindow *window)
{
    if (!window)
        return;

    auto *view = reinterpret_cast<NSView *>(window->winId());

    if (isHidden) {
        view.window.titleVisibility = NSWindowTitleHidden;
        view.window.titlebarAppearsTransparent = true;
    } else {
        view.window.titleVisibility = NSWindowTitleVisible;
        view.window.titlebarAppearsTransparent = false;
    }
}

void QVCocoaFunctions::setAppAppearance(int mode)
{
    NSAppearance *appearance = nil;
    if (mode == 1) {
        appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    } else if (mode == 2) {
        if (@available(macOS 10.14, *))
            appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        else
            appearance = [NSAppearance appearanceNamed:NSAppearanceNameVibrantDark];
    }

    // Leave an unchanged appearance alone: setting it notifies Qt, which then reloads its theme
    NSAppearance *current = NSApp.appearance;
    if (current == appearance
        || (current && appearance && [current.name isEqualToString:appearance.name]))
        return;

    [NSApp setAppearance:appearance];
}

bool QVCocoaFunctions::isEffectiveAppearanceDark()
{
    if (@available(macOS 10.14, *)) {
        NSAppearanceName name = [NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[
            NSAppearanceNameAqua, NSAppearanceNameDarkAqua
        ]];
        return [name isEqualToString:NSAppearanceNameDarkAqua];
    }
    return false;
}

bool QVCocoaFunctions::startSystemMove(QWidget *widget)
{
    if (!widget)
        return false;

    NSView *view = (NSView *)widget->winId();
    NSEvent *event = NSApp.currentEvent;
    if (!view || !view.window || !event)
        return false;

    [view.window performWindowDragWithEvent:event];
    return true;
}

void QVCocoaFunctions::performWindowDrag(QWidget *widget)
{
    NSView *view = (NSView *)widget->winId();
    [view.window performWindowDragWithEvent:[NSApp currentEvent]];
}

int QVCocoaFunctions::getTitlebarHeight(QWindow *window)
{
    if (!window)
        return 0;

    auto *view = reinterpret_cast<NSView *>(window->winId());

    int visibleHeight = view.window.contentLayoutRect.size.height;
    int totalHeight = view.window.contentView.frame.size.height;

    return totalHeight - visibleHeight;
}

int QVCocoaFunctions::getObscuredHeight(QWindow *window)
{
    if (!window)
        return 0;

    auto *view = reinterpret_cast<NSView *>(window->winId());

    if (view.window.titlebarAppearsTransparent)
        return 0;

    return getTitlebarHeight(window);
}

void QVCocoaFunctions::closeWindow(QWindow *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    [view.window close];
}

void QVCocoaFunctions::setWindowMenu(QMenu *menu)
{
    NSMenu *nativeMenu = menu->toNSMenu();
    [nativeMenu addItemWithTitle:@"Minimize"
                          action:@selector(performMiniaturize:)
                   keyEquivalent:@"m"];

    [nativeMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [[NSApplication sharedApplication] setWindowsMenu:nativeMenu];
}

void QVCocoaFunctions::setAlternate(QMenu *menu, int index)
{
    NSMenu *nativeMenu = menu->toNSMenu();
    [[nativeMenu.itemArray objectAtIndex:index] setAlternate:true];
}

void QVCocoaFunctions::setDockRecents(const QStringList &recentPathsList)
{
    NSDocumentController *documentController = [NSDocumentController sharedDocumentController];
    [documentController clearRecentDocuments:documentController];
    for (int i = recentPathsList.size() - 1; i >= 0; i--) {
        const auto &path = recentPathsList[i];
        auto url = QUrl::fromLocalFile(path);
        [documentController noteNewRecentDocumentURL:url.toNSURL()];
    }
}

QList<OpenWith::OpenWithItem> QVCocoaFunctions::getOpenWithItems(const QString &filePath)
{
    // Build the URL from the path itself: parsing the path as a URL would treat characters such as
    // '#' or '?' in file names as URL syntax and look up the wrong file.
    NSURL *fileUrl = [NSURL fileURLWithPath:filePath.toNSString()];

    NSString *utiType = nil;
    NSError *error = nil;
    BOOL success = [fileUrl getResourceValue:&utiType forKey:NSURLTypeIdentifierKey error:&error];

    if (!success) {
        NSLog(@"getResourceValue:forKey:error: returned error == %@", error);
        return QList<OpenWith::OpenWithItem>();
    }

    NSArray *supportedApplications =
            [(NSArray *)LSCopyAllRoleHandlersForContentType((CFStringRef)utiType, kLSRolesAll)
                    autorelease];
    NSString *defaultApplication =
            [(NSString *)LSCopyDefaultRoleHandlerForContentType((CFStringRef)utiType, kLSRolesAll)
                    autorelease];

    QList<OpenWith::OpenWithItem> listOfOpenWithItems;
    NSString *ownAppId = [[NSBundle mainBundle] bundleIdentifier];
    for (NSString *appId in supportedApplications) {
        // Don't offer this app itself
        if (ownAppId && [appId caseInsensitiveCompare:ownAppId] == NSOrderedSame)
            continue;

        OpenWith::OpenWithItem openWithItem;
        openWithItem.exec = "open";
        openWithItem.args.append({ "-b", QString::fromNSString(appId) });

        NSString *absolutePath =
                [[NSWorkspace sharedWorkspace] absolutePathForAppBundleWithIdentifier:appId];

        NSString *appName = [[NSFileManager defaultManager] displayNameAtPath:absolutePath];
        openWithItem.name = QString::fromNSString(appName);

        QFileIconProvider fiProvider;
        QIcon icon = fiProvider.icon(QFileInfo(QString::fromNSString(absolutePath)));
        openWithItem.icon = ActionManager::getCacheableMenuIcon(
                "application:" + QString::fromNSString(appId), icon);

        // If the program is the default program, save it to add to the beginning after sorting
        if ([appId isEqualToString:defaultApplication]) {
            openWithItem.isDefault = true;
            openWithItem.name += QT_TR_NOOP(" (default)");
        }

        listOfOpenWithItems.append(openWithItem);
    }

    return listOfOpenWithItems;
}

static bool isPermissionError(NSError *error)
{
    if ([error.domain isEqualToString:NSCocoaErrorDomain]) {
        switch (error.code) {
        case NSFileReadNoPermissionError:
        case NSFileWriteNoPermissionError:
        case NSFileWriteVolumeReadOnlyError:
            return true;
        }
    } else if ([error.domain isEqualToString:NSPOSIXErrorDomain]) {
        switch (error.code) {
        case EACCES:
        case EPERM:
        case EROFS:
            return true;
        }
    }
    return false;
}

QVCocoaFunctions::TrashResult QVCocoaFunctions::moveToTrash(const QString &filePath)
{
    TrashResult result;

    NSURL *fileUrl = [NSURL fileURLWithPath:filePath.toNSString()];
    NSURL *resultUrl = nil;
    NSError *error = nil;
    if ([[NSFileManager defaultManager] trashItemAtURL:fileUrl
                                      resultingItemURL:&resultUrl
                                                 error:&error]) {
        result.success = true;
        if (resultUrl)
            result.pathInTrash = QString::fromNSString(resultUrl.path);
        return result;
    }

    NSLog(@"trashItemAtURL:resultingItemURL:error: returned error == %@", error);
    // File provider extensions that don't implement trashing, like Synology Drive's, refuse the
    // move with this error. Finder then offers to delete the item immediately.
    result.trashUnsupported = [error.domain isEqualToString:NSCocoaErrorDomain]
            && error.code == NSFeatureUnsupportedError;
    result.permissionDenied = isPermissionError(error);
    if (error) {
        result.errorDescription =
                QStringLiteral("%1 (%2 %3)")
                        .arg(QString::fromNSString(error.localizedDescription),
                             QString::fromNSString(error.domain), QString::number(error.code));
    }
    return result;
}

// Keeps the share picker showing alive until it closes: AppKit tells its delegate when the person
// picks a service or dismisses it (with no service), and only then is it let go
@interface BomSharePickerOwner : NSObject <NSSharingServicePickerDelegate>
@property (nonatomic, retain) NSSharingServicePicker *picker;
@end

@implementation BomSharePickerOwner
- (void)sharingServicePicker:(NSSharingServicePicker *)sharingServicePicker
        didChooseSharingService:(NSSharingService *)service
{
    Q_UNUSED(service)
    if (sharingServicePicker != self.picker)
        return;
    // Let go once AppKit is done with this call
    [[self.picker retain] autorelease];
    self.picker.delegate = nil;
    self.picker = nil;
}
- (void)dealloc
{
    self.picker.delegate = nil;
    [_picker release];
    [super dealloc];
}
@end

void QVCocoaFunctions::showSharePicker(const QString &path, QWidget *window, const QRect &anchor)
{
    if (!window || path.isEmpty())
        return;
    QWidget *topLevel = window->window();
    QWindow *windowHandle = topLevel->windowHandle();
    if (!windowHandle)
        return;
    auto *view = reinterpret_cast<NSView *>(windowHandle->winId());
    if (!view)
        return;

    // The anchor in the view, whose origin is at the top left like Qt's when it is flipped (Qt's
    // views are), else at the bottom left
    const QPoint topLeft = window->mapTo(topLevel, anchor.topLeft());
    NSRect rect = NSMakeRect(topLeft.x(), topLeft.y(), anchor.width(), anchor.height());
    if (!view.isFlipped)
        rect.origin.y = view.bounds.size.height - topLeft.y() - anchor.height();

    // The picker shows above the anchor. Its owner (one for the app: one picker shows at a time)
    // keeps it until it closes; a new one replaces any still open.
    static BomSharePickerOwner *owner = [[BomSharePickerOwner alloc] init];
    NSSharingServicePicker *picker = [[[NSSharingServicePicker alloc]
            initWithItems:@[ [NSURL fileURLWithPath:path.toNSString()] ]] autorelease];
    owner.picker.delegate = nil;
    owner.picker = picker;
    picker.delegate = owner;
    [picker showRelativeToRect:rect
                        ofView:view
                 preferredEdge:view.isFlipped ? NSRectEdgeMinY : NSRectEdgeMaxY];
}

QByteArray QVCocoaFunctions::getIccProfileForWindow(const QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    NSColorSpace *nsColorSpace = view.window.colorSpace;
    if (nsColorSpace) {
        NSData *iccProfileData = nsColorSpace.ICCProfileData;
        if (iccProfileData) {
            return QByteArray::fromNSData(iccProfileData);
        }
    }
    return {};
}

void QVCocoaFunctions::observeColorProfileChanges(QWindow *window,
                                                  const std::function<void()> &callback)
{
    NSWindow *nsWindow = reinterpret_cast<NSView *>(window->winId()).window;
    if (!nsWindow)
        return;

    // Moving to a display with another profile posts this too, along with QWindow::screenChanged
    std::function<void()> handler = callback;
    id observer = [[NSNotificationCenter defaultCenter]
            addObserverForName:NSWindowDidChangeScreenProfileNotification
                        object:nsWindow
                         queue:nil
                    usingBlock:^(NSNotification *) { handler(); }];
    QObject::connect(window, &QObject::destroyed, [observer]() {
        [[NSNotificationCenter defaultCenter] removeObserver:observer];
    });
}
