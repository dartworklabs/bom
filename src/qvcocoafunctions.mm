#include "actionmanager.h"
#include "qvcocoafunctions.h"

#include <QCoreApplication>
#include <QUrl>
#include <QDebug>
#include <QFileIconProvider>
#include <QCollator>
#include <QHash>
#include <QWidget>

#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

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
        // Hide shortcuts from menu as is typical for context menus: macOS's own (Finder's,
        // Preview's) show no key equivalents. Windows and Linux context menus keep showing them.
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

static NSImage *systemSymbol(NSString *name) API_AVAILABLE(macos(11.0))
{
    return [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
}

static char menuImageOwnerKey;

static void setImageOwner(NSMenuItem *item, MenuSymbols::ImageOwner owner)
{
    objc_setAssociatedObject(item, &menuImageOwnerKey, @(int(owner)),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

// Puts the first of these SF Symbols that this macOS has on a native item, unless the item had an
// image before Bom's first write (MenuSymbols::writesSymbol: such an item, AppKit's default image
// for a standard command included, is never written to). What Bom found is remembered on the item,
// and that Bom wrote only once it has. True if it wrote.
static bool writeSymbol(NSMenuItem *item, const QStringList &names) API_AVAILABLE(macos(11.0))
{
    NSNumber *recorded = objc_getAssociatedObject(item, &menuImageOwnerKey);
    auto owner = recorded ? MenuSymbols::ImageOwner(recorded.intValue)
                          : MenuSymbols::ImageOwner::Unknown;
    if (!MenuSymbols::writesSymbol(item.image != nil, owner)) {
        setImageOwner(item, owner);
        return false;
    }
    for (const QString &name : names) {
        if (NSImage *image = systemSymbol(name.toNSString())) {
            item.image = image;
            setImageOwner(item, MenuSymbols::ImageOwner::Bom);
            return true;
        }
    }
    return false;
}

// The items AppKit and Qt add to the menu bar by themselves: by their action, or in the
// application menu (whose About, Settings and Quit Qt can take over) by place and key.
// Services gets none: macOS 26's own apps (Finder, Preview) show none there, and AppKit's own table
// of images for standard actions has none for it. The Window menu's rows for open windows are left
// exactly as AppKit draws them (a check for the key window, a diamond for a minimized one): they
// are the window list, not commands, and their marks carry state. Where AppKit gives these
// commands an image of its own (macOS 26), it stays (writeSymbol); these symbols fill the rows that
// have none, Qt's About, Settings and Quit among them.
static void setStandardMenuSymbols(NSMenu *mainMenu) API_AVAILABLE(macos(11.0))
{
    if (!mainMenu || mainMenu.numberOfItems == 0)
        return;
    NSDictionary<NSString *, NSString *> *bySelector = @{
        @"orderFrontStandardAboutPanel:" : @"info.circle",
        @"hide:" : @"eye.slash",
        @"hideOtherApplications:" : @"rectangle.stack",
        @"unhideAllApplications:" : @"macwindow.on.rectangle",
        @"terminate:" : @"power",
        @"performMiniaturize:" : @"minus.rectangle",
        @"performZoom:" : @"plus.rectangle",
        @"arrangeInFront:" : @"macwindow.on.rectangle",
    };
    NSMenu *appMenu = [mainMenu itemAtIndex:0].submenu;
    for (NSMenuItem *topItem in mainMenu.itemArray) {
        NSMenu *submenu = topItem.submenu;
        for (NSMenuItem *item in submenu.itemArray) {
            if (item.separatorItem)
                continue;
            NSString *symbol = item.action ? bySelector[NSStringFromSelector(item.action)] : nil;
            if (!symbol && submenu == appMenu) {
                const bool command = item.keyEquivalentModifierMask & NSEventModifierFlagCommand;
                if (command && [item.keyEquivalent isEqualToString:@","])
                    symbol = @"gearshape";
                else if (command && [item.keyEquivalent isEqualToString:@"q"])
                    symbol = @"power";
                else if (item == [appMenu itemAtIndex:0])
                    symbol = @"info.circle";
            }
            if (symbol)
                writeSymbol(item, { QString::fromNSString(symbol) });
        }
    }
}

void QVCocoaFunctions::setMenuSymbols(QMenu *menu, bool recursive)
{
    if (@available(macOS 11.0, *)) {
        NSMenu *nativeMenu = menu->toNSMenu();
        if (!nativeMenu)
            return;
        // Which item is which action's is told by order, kind, visibility and title together
        // (MenuSymbols::match), never by title alone
        NSArray<NSMenuItem *> *nativeItems = nativeMenu.itemArray;
        QVector<MenuSymbols::Entry> items;
        items.reserve(int(nativeItems.count));
        for (NSMenuItem *item in nativeItems) {
            MenuSymbols::Entry entry;
            entry.separator = item.separatorItem;
            entry.visible = !item.hidden;
            if (!entry.separator)
                entry.title = QString::fromNSString(item.title);
            items << entry;
        }
        const QList<QAction *> actions = menu->actions();
        const QVector<QStringList> symbols = ActionManager::nativeMenuSymbols(actions, items);
        for (int i = 0; i < items.size(); ++i) {
            // An item with none keeps its image (a recent file's, an app's)
            if (!symbols.at(i).isEmpty())
                writeSymbol([nativeItems objectAtIndex:NSUInteger(i)], symbols.at(i));
        }
        if (recursive) {
            for (const QAction *action : actions) {
                if (action->menu())
                    setMenuSymbols(action->menu(), true);
            }
        }
    }
}

void QVCocoaFunctions::watchStandardMenuSymbols()
{
    if (@available(macOS 11.0, *)) {
        static bool watching = false;
        if (!watching) {
            watching = true;
            // Qt may update its items in the application menu at any time, and the menu bar
            // changes with the active window, so whenever the menu bar is used. Not before: Bom
            // looks at an item first when it is about to show, by when Qt has taken over the
            // application menu's About, Settings and Quit (until then Quit is AppKit's terminate:
            // row, whose default image on macOS 26 would have Bom leave the row alone for good).
            [[NSNotificationCenter defaultCenter]
                    addObserverForName:NSMenuDidBeginTrackingNotification
                                object:nil
                                 queue:nil
                            usingBlock:^(NSNotification *notification) {
                                NSMenu *mainMenu = NSApp.mainMenu;
                                if (notification.object == mainMenu)
                                    setStandardMenuSymbols(mainMenu);
                            }];
        }
    }
}

bool QVCocoaFunctions::hasSystemSymbol(const QString &name)
{
    if (@available(macOS 11.0, *))
        return systemSymbol(name.toNSString()) != nil;
    return false;
}

void QVCocoaFunctions::showMenu(QMenu *menu, const QPoint &point, QWindow *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());

    NSMenu *nativeMenu = menu->toNSMenu();
    fixNativeMenuEccentricities(menu, nativeMenu);
    setMenuSymbols(menu, true);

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

void QVCocoaFunctions::setWindowMenu(QMenu *menu, const QString &minimizeText,
                                     const QString &zoomText)
{
    NSMenu *nativeMenu = menu->toNSMenu();
    NSMenuItem *minimizeItem = [nativeMenu addItemWithTitle:minimizeText.toNSString()
                                                     action:@selector(performMiniaturize:)
                                              keyEquivalent:@"m"];

    NSMenuItem *zoomItem = [nativeMenu addItemWithTitle:zoomText.toNSString()
                                                 action:@selector(performZoom:)
                                          keyEquivalent:@""];
    if (@available(macOS 11.0, *)) {
        writeSymbol(minimizeItem, { QStringLiteral("minus.rectangle") });
        writeSymbol(zoomItem, { QStringLiteral("plus.rectangle") });
    }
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
            // Off the GUI thread, where translate() is safe to call
            openWithItem.name += QCoreApplication::translate("QVCocoaFunctions", " (default)");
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
