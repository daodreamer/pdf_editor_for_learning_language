#include "appiconmenu.h"
#include <QtGlobal>
#import <AppKit/AppKit.h>

@interface LinguaDockTarget : NSObject
@property (nonatomic, assign) std::function<void()>* action;
- (void)newWindow:(id)sender;
@end
@implementation LinguaDockTarget
- (void)newWindow:(id)sender { (void)sender; if (_action && *_action) (*_action)(); }
@end

namespace {
LinguaDockTarget* dockTarget = nil;
NSMenu* dockMenu = nil;
std::function<void()> dockAction;
}

bool installAppIconMenu(const QString& newWindowTitle, std::function<void()> newWindow) {
    // Qt's application delegate answers -applicationDockMenu: with its dockMenu property (what
    // QMenu::setAsDockMenu sets); this app has no Qt Widgets, so set it here. Checked at run time.
    id delegate = NSApp.delegate;
    if (!delegate || ![delegate respondsToSelector:@selector(setDockMenu:)]) {
        qWarning("dock_menu unavailable: application delegate has no dockMenu");
        return false;
    }
    dockAction = std::move(newWindow);
    dockTarget = [[LinguaDockTarget alloc] init];
    dockTarget.action = &dockAction;
    dockMenu = [[NSMenu alloc] init];
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:newWindowTitle.toNSString()
                                                  action:@selector(newWindow:) keyEquivalent:@""];
    item.target = dockTarget;
    [dockMenu addItem:item];
    [delegate performSelector:@selector(setDockMenu:) withObject:dockMenu];
    // What macOS gets on a right-click (startup log; packaging and support can check it).
    NSMenu* shown = [delegate respondsToSelector:@selector(applicationDockMenu:)]
        ? [delegate performSelector:@selector(applicationDockMenu:) withObject:NSApp] : nil;
    qInfo("dock_menu items=%d first=%s", shown ? int(shown.numberOfItems) : -1,
          shown && shown.numberOfItems > 0 ? shown.itemArray.firstObject.title.UTF8String : "");
    return shown == dockMenu;
}
