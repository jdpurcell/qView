#include "actionmanager.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"
#include "qvgraphicsview.h"
#include <QPointer>
#include <QPlatformSurfaceEvent>

#include <QUrl>
#include <QDebug>
#include <QFileIconProvider>
#include <QCollator>

#import <Cocoa/Cocoa.h>
#include <notify.h>

#if defined(COCOA_LOADED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000
// Single taps and pinch keep their existing Qt paths.
@interface QVTouchDragRecognizer : NSPanGestureRecognizer <NSGestureRecognizerDelegate>
{
    QPointer<QVGraphicsView> graphicsView;
    QPoint lastScreenPosition;
    bool dragging;
}
- (instancetype)initWithGraphicsView:(QVGraphicsView *)view;
- (void)handlePan:(NSPanGestureRecognizer *)gesture;
- (void)cancelDrag;
- (void)handleDoubleTap:(NSClickGestureRecognizer *)gesture;
- (void)handlePress:(NSPressGestureRecognizer *)gesture;
@end

@implementation QVTouchDragRecognizer
- (instancetype)initWithGraphicsView:(QVGraphicsView *)view
{
    self = [super initWithTarget:nil action:nil];
    if (self) {
        graphicsView = view;
        dragging = false;
        self.target = self;
        self.action = @selector(handlePan:);
        self.delegate = self;
        self.buttonMask = 0;
        self.allowedTouchTypes = NSTouchTypeMaskDirect;
        if (@available(macOS 27.0, *)) {
            self.minimumNumberOfTouches = 1;
            self.maximumNumberOfTouches = 1;
        }
    }
    return self;
}

- (BOOL)gestureRecognizer:(NSGestureRecognizer *)gesture shouldAttemptToRecognizeWithEvent:(NSEvent *)event
{
    Q_UNUSED(gesture);
    Q_UNUSED(event);
    return NO; // Physical mouse and trackpad events stay with Qt.
}

- (BOOL)gestureRecognizer:(NSGestureRecognizer *)gesture shouldReceiveTouch:(NSTouch *)touch
{
    if (!graphicsView || !graphicsView->isVisible() || touch.type != NSTouchTypeDirect)
        return NO;
    if (dragging)
        return YES; // Receive a second finger even outside the viewport so it cancels the pan.
    NSPoint point = [touch locationInView:self.view];
    if (!self.view.isFlipped)
        point.y = NSHeight(self.view.bounds) - point.y;
    const QPoint windowPoint = QPointF(point.x, point.y).toPoint();
    if (graphicsView->window()->childAt(windowPoint) != graphicsView->viewport())
        return NO;
    // Navigation taps have no double-click action, so don't delay their mouse emulation.
    if ([gesture isKindOfClass:[NSClickGestureRecognizer class]]) {
        const QPoint position = graphicsView->viewport()->mapFrom(graphicsView->window(), windowPoint);
        if (graphicsView->isNavigationRegion(position, QGuiApplication::queryKeyboardModifiers()))
            return NO;
    }
    return YES;
}

- (BOOL)gestureRecognizer:(NSGestureRecognizer *)gesture shouldRecognizeSimultaneouslyWithGestureRecognizer:(NSGestureRecognizer *)other
{
    Q_UNUSED(gesture);
    return [other isKindOfClass:[NSMagnificationGestureRecognizer class]] ||
           [other isKindOfClass:[NSRotationGestureRecognizer class]];
}

- (void)handlePan:(NSPanGestureRecognizer *)gesture
{
    if (!graphicsView)
        return;
    if (gesture.state == NSGestureRecognizerStateCancelled || gesture.state == NSGestureRecognizerStateFailed) {
        [self cancelDrag];
        return;
    }

    // Screen-space logical points avoid Retina scaling and jumps when moving the window.
    const NSPoint screenPoint = [self.view.window convertPointToScreen:[gesture locationInView:nil]];
    const QPoint position = QPointF(screenPoint.x, -screenPoint.y).toPoint();
    if (gesture.state == NSGestureRecognizerStateBegan) {
        const NSPoint translation = [gesture translationInView:nil];
        lastScreenPosition = QPointF(screenPoint.x - translation.x, -screenPoint.y + translation.y).toPoint();
        graphicsView->beginTouchDrag(QGuiApplication::queryKeyboardModifiers());
        dragging = true;
    }
    if (dragging) {
        graphicsView->updateTouchDrag(position - lastScreenPosition);
        lastScreenPosition = position;
    }
    if (gesture.state == NSGestureRecognizerStateEnded)
        [self cancelDrag];
}

- (void)handleDoubleTap:(NSClickGestureRecognizer *)gesture
{
    if (!graphicsView || gesture.state != NSGestureRecognizerStateRecognized)
        return;
    NSPoint point = [gesture locationInView:self.view];
    if (!self.view.isFlipped)
        point.y = NSHeight(self.view.bounds) - point.y;
    const QPoint position = graphicsView->viewport()->mapFrom(graphicsView->window(), QPointF(point.x, point.y).toPoint());
    graphicsView->executeDoubleClickAction(position, QGuiApplication::queryKeyboardModifiers());
}

- (void)handlePress:(NSPressGestureRecognizer *)gesture
{
    if (!graphicsView || gesture.state != NSGestureRecognizerStateBegan)
        return;
    [self cancelDrag];
    NSPoint point = [gesture locationInView:self.view];
    if (!self.view.isFlipped)
        point.y = NSHeight(self.view.bounds) - point.y;
    const QPoint position = graphicsView->viewport()->mapFrom(graphicsView->window(), QPointF(point.x, point.y).toPoint());
    // Open after AppKit finishes recognizing the press and cancels compatibility gestures.
    QTimer::singleShot(0, graphicsView, [view = graphicsView, position] {
        if (view)
            view->showTouchContextMenu(position);
    });
}

- (void)cancelDrag
{
    if (dragging && graphicsView)
        graphicsView->endTouchDrag();
    dragging = false;
}
@end

class QVTouchDragBridge : public QObject
{
public:
    explicit QVTouchDragBridge(QVGraphicsView *view) : QObject(view), graphicsView(view)
    {
        recognizer = [[QVTouchDragRecognizer alloc] initWithGraphicsView:view];
        doubleTapRecognizer = [[NSClickGestureRecognizer alloc] initWithTarget:recognizer action:@selector(handleDoubleTap:)];
        doubleTapRecognizer.numberOfClicksRequired = 2;
        doubleTapRecognizer.numberOfTouchesRequired = 1;
        doubleTapRecognizer.buttonMask = 0;
        doubleTapRecognizer.allowedTouchTypes = NSTouchTypeMaskDirect;
        doubleTapRecognizer.delegate = recognizer;
        pressRecognizer = [[NSPressGestureRecognizer alloc] initWithTarget:recognizer action:@selector(handlePress:)];
        pressRecognizer.numberOfTouchesRequired = 1;
        pressRecognizer.buttonMask = 0;
        pressRecognizer.allowedTouchTypes = NSTouchTypeMaskDirect;
        pressRecognizer.delegate = recognizer;
        view->installEventFilter(this);
    }

    ~QVTouchDragBridge() override
    {
        // The graphics-view members may already be destroyed; do not call back into it.
        pressRecognizer.target = nil;
        pressRecognizer.delegate = nil;
        [pressRecognizer.view removeGestureRecognizer:pressRecognizer];
        [pressRecognizer release];
        doubleTapRecognizer.target = nil;
        doubleTapRecognizer.delegate = nil;
        [doubleTapRecognizer.view removeGestureRecognizer:doubleTapRecognizer];
        [doubleTapRecognizer release];
        recognizer.target = nil;
        [recognizer.view removeGestureRecognizer:recognizer];
        [recognizer release];
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == graphicsView && event->type() == QEvent::Hide) {
            detach();
        } else if ((watched == graphicsView && (event->type() == QEvent::Show || event->type() == QEvent::ParentChange)) ||
                   (watched == nativeWindow && event->type() == QEvent::PlatformSurface)) {
            if (event->type() == QEvent::PlatformSurface &&
                static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
                detach();
            } else {
                QTimer::singleShot(0, this, [this] { attach(); });
            }
        }
        return false;
    }

private:
    void detach()
    {
        [recognizer cancelDrag];
        [pressRecognizer.view removeGestureRecognizer:pressRecognizer];
        [doubleTapRecognizer.view removeGestureRecognizer:doubleTapRecognizer];
        [recognizer.view removeGestureRecognizer:recognizer];
    }

    void attach()
    {
        if (!graphicsView->isVisible())
            return;
        QWindow *window = graphicsView->window()->windowHandle();
        if (!window)
            return;
        if (nativeWindow != window) {
            if (nativeWindow)
                nativeWindow->removeEventFilter(this);
            nativeWindow = window;
            window->installEventFilter(this);
        }
        NSView *view = reinterpret_cast<NSView *>(window->winId());
        if (recognizer.view != view) {
            detach();
            [view addGestureRecognizer:recognizer];
            [view addGestureRecognizer:doubleTapRecognizer];
            [view addGestureRecognizer:pressRecognizer];
        }
    }

    QVGraphicsView *graphicsView;
    QPointer<QWindow> nativeWindow;
    QVTouchDragRecognizer *recognizer;
    NSClickGestureRecognizer *doubleTapRecognizer;
    NSPressGestureRecognizer *pressRecognizer;
};
#endif

QObject *QVCocoaFunctions::installTouchDrag(QVGraphicsView *view)
{
#if defined(COCOA_LOADED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000
    if (@available(macOS 27.0, *))
        return new QVTouchDragBridge(view);
#else
    Q_UNUSED(view);
#endif
    return nullptr;
}

static void hideMenuShortcuts(NSMenu *nativeMenu)
{
    for (NSMenuItem *item in nativeMenu.itemArray)
    {
        [item setKeyEquivalent:@""];

        if (item.hasSubmenu)
            hideMenuShortcuts(item.submenu);
    }
}

void QVCocoaFunctions::showMenu(QMenu *menu, const QPoint &point, QWindow *window)
{
    NSView *view = reinterpret_cast<NSView*>(window->winId());
    NSMenu *nativeMenu = menu->toNSMenu();

    hideMenuShortcuts(nativeMenu);

    // Synthesize right mouse down event to open menu
    NSPoint downPoint = [view convertPoint:NSMakePoint(point.x(), point.y()) toView:nil];
    NSEvent *downEvent = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown location:downPoint modifierFlags:0
        timestamp:0 windowNumber:view.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1.0];
    [NSMenu popUpContextMenu:nativeMenu withEvent:downEvent forView:view];

    // Synthesize right mouse up event to avoid stuck button press
    NSPoint upPoint = view.window.mouseLocationOutsideOfEventStream;
    NSEvent *upEvent = [NSEvent mouseEventWithType:NSEventTypeRightMouseUp location:upPoint modifierFlags:0
        timestamp:0 windowNumber:view.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:0];
    [view rightMouseUp:upEvent];
}

void QVCocoaFunctions::configureMenuImageVisibility()
{
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000
    if (@available(macOS 27.0, *)) {
        // Qt already omits images when qView's menu-icon options disable them.
        // Override AppKit's new default only for images Qt actually supplies.
        auto showImage = ^(NSNotification *notification) {
            NSMenu *menu = notification.object;
            const NSInteger index = [notification.userInfo[@"NSMenuItemIndex"] integerValue];
            if (index < 0 || index >= menu.numberOfItems)
                return;
            NSMenuItem *item = [menu itemAtIndex:index];
            if (item.image && item.preferredImageVisibility != NSMenuItemImageVisibilityVisible)
                item.preferredImageVisibility = NSMenuItemImageVisibilityVisible;
        };
        // Observe additions and image changes, including lazily populated submenus.
        // These observers have application lifetime and capture no Qt objects.
        NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
        [center addObserverForName:NSMenuDidAddItemNotification object:nil queue:nil usingBlock:showImage];
        [center addObserverForName:NSMenuDidChangeItemNotification object:nil queue:nil usingBlock:showImage];
    }
#endif
}

void QVCocoaFunctions::setUserDefaults()
{
    [[NSUserDefaults standardUserDefaults] setBool:NO forKey:@"NSFullScreenMenuItemEverywhere"];
}

void QVCocoaFunctions::registerWillPowerOffObserver()
{
    [[[NSWorkspace sharedWorkspace] notificationCenter]
        addObserverForName:NSWorkspaceWillPowerOffNotification
        object:nil
        queue:[NSOperationQueue mainQueue]
        usingBlock:^(__unused NSNotification *notification) {
            if (qvApp)
                qvApp->onSystemInitiatedQuit();
        }];
}

int QVCocoaFunctions::registerSettingsReloadNotification()
{
    int token = -1;
    const uint32_t status = notify_register_dispatch(
        "com.interversehq.qView.ReloadSettings", &token, dispatch_get_main_queue(), ^(int) {
            // Inactive processes pick up external changes when activated instead.
            if (qvApp && !qvApp->getIsApplicationQuitting() &&
                qvApp->applicationState() == Qt::ApplicationActive)
                qvApp->getSettingsManager().loadSettings();
        });
    return status == NOTIFY_STATUS_OK ? token : -1;
}

void QVCocoaFunctions::unregisterSettingsReloadNotification(int token)
{
    if (token != -1)
        notify_cancel(token);
}

void QVCocoaFunctions::setFullSizeContentView(QWidget *window, const bool enable)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 12, 0)
    auto *view = reinterpret_cast<NSView*>(window->winId());

    // Make sure the requested state isn't already in effect
    if (enable == (view.window.styleMask & NSWindowStyleMaskFullSizeContentView))
        return;

    // Enable only if this Qt and macOS version combination is already using layer-backed view
    if (enable && !view.wantsLayer)
        return;

    // Changing the style mask causes the window to resize, so snapshot the original size
    NSRect originalFrame = view.window.frame;
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    Qv::alterWindowFlags(window, [&](Qt::WindowFlags f) { return f.setFlag(Qt::ExpandedClientAreaHint, enable); });
#else
    if (enable)
        view.window.styleMask |= NSWindowStyleMaskFullSizeContentView;
    else
        view.window.styleMask &= ~NSWindowStyleMaskFullSizeContentView;
#endif

#if QT_VERSION < QT_VERSION_CHECK(6, 12, 0)
    // Restore original size after style mask change
    [view.window setFrame:originalFrame display:YES];
#endif
}

bool QVCocoaFunctions::getTitlebarHidden(const QWidget *window)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return window->windowFlags().testFlags(Qt::NoTitleBarBackgroundHint);
#else
    auto *view = reinterpret_cast<NSView*>(window->winId());
    return view.window.titleVisibility == NSWindowTitleHidden;
#endif
}

void QVCocoaFunctions::setTitlebarHidden(QWidget *window, const bool hide)
{
    auto *view = reinterpret_cast<NSView*>(window->winId());
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    Qv::alterWindowFlags(window, [&](Qt::WindowFlags f) { return f.setFlag(Qt::NoTitleBarBackgroundHint, hide); });
#else
    view.window.titlebarAppearsTransparent = hide;
#endif
    view.window.titleVisibility = hide ? NSWindowTitleHidden : NSWindowTitleVisible;
}

void QVCocoaFunctions::setWindowCollectionBehaviorManaged(QWidget *window)
{
    auto *view = reinterpret_cast<NSView*>(window->winId());
    view.window.collectionBehavior =
        (view.window.collectionBehavior | NSWindowCollectionBehaviorManaged) &
        ~(NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorStationary);
}

void QVCocoaFunctions::setVibrancy(bool alwaysDark, QWindow *window)
{
    auto *view = reinterpret_cast<NSView*>(window->winId());

    if (alwaysDark)
    {
        [view.window setAppearance: [NSAppearance appearanceNamed:NSAppearanceNameVibrantDark]];
    }
    else
    {
        [view.window setAppearance: nil];
    }
}

int QVCocoaFunctions::getObscuredHeight(QWindow *window)
{
    if (!window)
        return 0;

    auto *view = reinterpret_cast<NSView*>(window->winId());

    if (view.window.titlebarAppearsTransparent)
        return 0;

    int visibleHeight = view.window.contentLayoutRect.size.height;
    int totalHeight = view.window.contentView.frame.size.height;

    return totalHeight - visibleHeight;
}

#if defined COCOA_LOADED && QT_VERSION < QT_VERSION_CHECK(6, 11, 3)
bool QVCocoaFunctions::startWindowDrag(QWindow *window)
{
    if ((NSEvent.pressedMouseButtons & 1) == 0)
        return false;
    NSView *view = reinterpret_cast<NSView*>(window->winId());
    NSPoint startPoint = view.window.mouseLocationOutsideOfEventStream;
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:startPoint modifierFlags:0
        timestamp:0 windowNumber:view.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
    [view.window performWindowDragWithEvent:event];
    return true;
}
#endif

void QVCocoaFunctions::setWindowMenu(QMenu *menu)
{
    NSMenu *nativeMenu = menu->toNSMenu();
    [nativeMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];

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

    [documentController clearRecentDocuments:nil];

    if (recentPathsList.length() == 0)
        return;

    // The dispatch_async wrapper is a workaround for the first document not getting added after a call
    // to clear the documents. We just introduce a slight processing delay which is enough to fix it.
    const QStringList paths = recentPathsList;
    dispatch_async(dispatch_get_main_queue(), ^{
        for (int i = paths.size() - 1; i >= 0; i--)
        {
            const auto &path = paths[i];
            auto url = QUrl::fromLocalFile(path);
            [documentController noteNewRecentDocumentURL:url.toNSURL()];
        }
    });
}

QList<OpenWith::OpenWithItem> QVCocoaFunctions::getOpenWithItems(const QString &filePath, const bool loadIcons, const QString &defaultSuffix)
{
    auto fileUrl = QUrl(filePath);
    fileUrl.setScheme("file");

    NSString *utiType = nil;
    NSError *error = nil;
    BOOL success = [fileUrl.toNSURL() getResourceValue:&utiType forKey:NSURLTypeIdentifierKey error:&error];

    if (!success)
    {
        NSLog(@"getResourceValue:forKey:error: returned error == %@", error);
        return QList<OpenWith::OpenWithItem>();
    }

    NSArray *supportedApplications = [(NSArray *)LSCopyAllRoleHandlersForContentType((CFStringRef)utiType, kLSRolesAll) autorelease];
    NSString *defaultApplication = [(NSString *)LSCopyDefaultRoleHandlerForContentType((CFStringRef)utiType, kLSRolesAll) autorelease];

    QList<OpenWith::OpenWithItem> listOfOpenWithItems;
    for (NSString *appId in supportedApplications)
    {
        if ([appId isEqualToString:@"com.qview.qView"] || [appId isEqualToString:@"com.interversehq.qView"] || [appId isEqualToString:@""])
            continue;

        OpenWith::OpenWithItem openWithItem;
        openWithItem.exec = "open";
        openWithItem.args.append({"-b", QString::fromNSString(appId)});

        NSURL *appURL = [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:appId];
        if (!appURL)
            continue;
        NSString *absolutePath = appURL.path;

        NSString *appName = [[NSFileManager defaultManager] displayNameAtPath:absolutePath];
        openWithItem.name = QString::fromNSString(appName);

        if (loadIcons)
        {
            QFileIconProvider fiProvider;
            QIcon icon = fiProvider.icon(QFileInfo(QString::fromNSString(absolutePath)));
            openWithItem.icon = ActionManager::getCacheableIcon("application:" + QString::fromNSString(appId), icon);
        }

        // If the program is the default program, save it to add to the beginning after sorting
        if ([appId isEqualToString:defaultApplication])
        {
            openWithItem.isDefault = true;
            openWithItem.name += defaultSuffix;
        }

        listOfOpenWithItems.append(openWithItem);
    }

    return listOfOpenWithItems;
}

QByteArray QVCocoaFunctions::getIccProfileForWindow(const QWindow *window)
{
    NSView *view = reinterpret_cast<NSView*>(window->winId());
    NSColorSpace *nsColorSpace = view.window.colorSpace;
    if (nsColorSpace)
    {
        NSData *iccProfileData = nsColorSpace.ICCProfileData;
        if (iccProfileData)
        {
            return QByteArray::fromNSData(iccProfileData);
        }
    }
    return {};
}
