#include "MacWindowHelper.h"

#include <QWidget>

#import <AppKit/AppKit.h>

namespace {

NSWindow *nativeWindow(QWidget *widget)
{
    if (!widget) {
        return nil;
    }
    // Qt 6 在 macOS 上的 WId 就是 NSView*。
    NSView *view = reinterpret_cast<NSView *>(widget->winId());
    if (!view || ![view isKindOfClass:[NSView class]]) {
        return nil;
    }
    return [view window];
}

} // namespace

namespace MacWindowHelper {

void prepareCoverFullscreen(QWidget *window)
{
    NSWindow *nsWindow = nativeWindow(window);
    if (!nsWindow) {
        return;
    }
    // 高于系统菜单栏（24）与 Dock（20）的窗口层级，覆盖整屏但不切换 Space。
    [nsWindow setLevel:NSStatusWindowLevel + 1];
    [nsWindow setHasShadow:NO];
    [nsWindow setOpaque:YES];
    [nsWindow setBackgroundColor:[NSColor blackColor]];
    if ([nsWindow respondsToSelector:@selector(setAnimationBehavior:)]) {
        nsWindow.animationBehavior = NSWindowAnimationBehaviorNone;
    }
}

void restoreWindowLevel(QWidget *window)
{
    NSWindow *nsWindow = nativeWindow(window);
    if (!nsWindow) {
        return;
    }
    [nsWindow setLevel:NSNormalWindowLevel];
    [nsWindow setHasShadow:YES];
}

} // namespace MacWindowHelper
