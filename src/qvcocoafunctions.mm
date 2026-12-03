#include "actionmanager.h"
#include "qvcocoafunctions.h"

#include <QUrl>
#include <QDebug>
#include <QFileIconProvider>
#include <QCollator>
#include <QHash>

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

static NSImage *systemSymbol(NSString *name) API_AVAILABLE(macos(11.0))
{
    return [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
}

// The items AppKit and Qt add to the menu bar by themselves: by their action, or in the
// application menu (whose About, Settings and Quit Qt can take over) by place and key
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
            if (symbol) {
                if (NSImage *image = systemSymbol(symbol))
                    item.image = image;
            }
        }
    }
}

QString QVCocoaFunctions::nativeMenuTitle(const QString &text)
{
    QString title;
    title.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == u'&') {
            // Drop it, and keep what it marks (so "&&" is "&")
            if (++i < text.size())
                title += text.at(i);
            continue;
        }
        if (c == u'(' && i + 3 < text.size() && text.at(i + 1) == u'&' && text.at(i + 2) != u'&'
            && text.at(i + 3) == u')') {
            // "(&X)" as CJK translations write it, with the spaces before it
            while (!title.isEmpty() && title.at(title.size() - 1).isSpace())
                title.chop(1);
            i += 3;
            continue;
        }
        title += c;
    }
    return title;
}

void QVCocoaFunctions::setMenuSymbols(QMenu *menu, bool recursive)
{
    if (@available(macOS 11.0, *)) {
        NSMenu *nativeMenu = menu->toNSMenu();
        if (!nativeMenu)
            return;
        // A menu's native items are its actions' less the ones Qt moved to the application menu,
        // so they are found by title
        QHash<QString, QAction *> actionsByTitle;
        const auto actions = menu->actions();
        for (QAction *action : actions) {
            if (action->isSeparator())
                continue;
            const QString title = nativeMenuTitle(action->text());
            if (!actionsByTitle.contains(title))
                actionsByTitle.insert(title, action);
        }
        for (NSMenuItem *item in nativeMenu.itemArray) {
            if (item.separatorItem)
                continue;
            QAction *action = actionsByTitle.value(QString::fromNSString(item.title));
            if (!action)
                continue;
            const QString symbol = ActionManager::menuSymbolName(ActionManager::actionKey(action));
            if (!symbol.isEmpty()) {
                if (NSImage *image = systemSymbol(symbol.toNSString()))
                    item.image = image;
            }
            if (recursive && action->menu())
                setMenuSymbols(action->menu(), true);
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
            // changes with the active window, so again whenever the menu bar is used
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
        setStandardMenuSymbols(NSApp.mainMenu);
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

void QVCocoaFunctions::setWindowMenu(QMenu *menu)
{
    NSMenu *nativeMenu = menu->toNSMenu();
    NSMenuItem *minimizeItem = [nativeMenu addItemWithTitle:@"Minimize"
                                                     action:@selector(performMiniaturize:)
                                              keyEquivalent:@"m"];

    NSMenuItem *zoomItem = [nativeMenu addItemWithTitle:@"Zoom"
                                                 action:@selector(performZoom:)
                                          keyEquivalent:@""];
    if (@available(macOS 11.0, *)) {
        minimizeItem.image = systemSymbol(@"minus.rectangle");
        zoomItem.image = systemSymbol(@"plus.rectangle");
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
