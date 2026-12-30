/*
 * QEMU Cocoa CG display driver
 *
 * Copyright (c) 2008 Mike Kronenberg
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <crt_externs.h>

#include "qemu/help-texts.h"
#include "qemu-main.h"
#include "standard-headers/linux/input-event-codes.h"
#include "ui/clipboard.h"
#include "ui/console.h"
#include "ui/cocoa-metal.h"
#include "ui/cocoa-modem-indicators.h"
#include "ui/cocoa-postcard.h"
#include "ui/display-brightness.h"
#include "ui/input.h"
#include "ui/kbd-state.h"
#include "system/system.h"
#include "system/runstate.h"
#include "system/runstate-action.h"
#include "system/cpu-throttle.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-block.h"
#include "qapi/qapi-commands-machine.h"
#include "qapi/qapi-commands-misc.h"
#include "system/blockdev.h"
#include "system/block-backend.h"
#include "qemu-version.h"
#include "qemu/cutils.h"
#include "qemu/main-loop.h"
#include "qemu/module.h"
#include "qemu/error-report.h"
#include <Carbon/Carbon.h>
#include "hw/core/cpu.h"

#ifndef MAC_OS_VERSION_12_0
#define MAC_OS_VERSION_12_0 120000
#endif

#ifndef MAC_OS_VERSION_14_0
#define MAC_OS_VERSION_14_0 140000
#endif

#ifndef MAC_OS_VERSION_26_0
#define MAC_OS_VERSION_26_0 260000
#endif

#if MAC_OS_X_VERSION_MAX_ALLOWED < MAC_OS_VERSION_12_0
@interface NSScreen (QEMUAppKit12Compat)
@property(readonly) NSEdgeInsets safeAreaInsets;
@property(readonly) NSTimeInterval minimumRefreshInterval;
@end
#endif

#if MAC_OS_X_VERSION_MAX_ALLOWED < MAC_OS_VERSION_14_0
@interface NSView (QEMUAppKit14Compat)
- (void)setClipsToBounds:(BOOL)clips;
@end
#endif

#if MAC_OS_X_VERSION_MAX_ALLOWED < MAC_OS_VERSION_26_0
@interface NSScreen (QEMUAppKit26Compat)
@property(readonly) CGDirectDisplayID CGDirectDisplayID;
@end
#endif

//#define DEBUG

#ifdef DEBUG
#define COCOA_DEBUG(...)  { (void) fprintf (stdout, __VA_ARGS__); }
#else
#define COCOA_DEBUG(...)  ((void) 0)
#endif

#define cgrect(nsrect) (*(CGRect *)&(nsrect))

#define UC_CTRL_KEY "\xe2\x8c\x83"
#define UC_ALT_KEY "\xe2\x8c\xa5"

typedef struct {
    int width;
    int height;
} QEMUScreen;

@class QemuCocoaPasteboardTypeOwner;
@class QemuCocoaView;

typedef struct CocoaConsole {
    DisplayChangeListener dcl;
    QKbdState *kbd;
    QemuConsole *con;
    QemuCocoaView *view;
    bool is_primary;
    NSString *windowTitle;
    Notifier mouse_mode_change_notifier;
} CocoaConsole;

static void cocoa_update(DisplayChangeListener *dcl,
                         int x, int y, int w, int h);

static void cocoa_switch(DisplayChangeListener *dcl,
                         DisplaySurface *surface);

static void cocoa_refresh(DisplayChangeListener *dcl);
static void cocoa_mouse_set(DisplayChangeListener *dcl, int x, int y, bool on);
static void cocoa_cursor_define(DisplayChangeListener *dcl, QEMUCursor *cursor);
static void cocoa_mouse_mode_change_notify(Notifier *notifier, void *data);

static const DisplayChangeListenerOps dcl_ops = {
    .dpy_name          = "cocoa",
    .dpy_gfx_update = cocoa_update,
    .dpy_gfx_switch = cocoa_switch,
    .dpy_refresh = cocoa_refresh,
    .dpy_mouse_set = cocoa_mouse_set,
    .dpy_cursor_define = cocoa_cursor_define,
};
static int cursor_hide = 1;
static int left_command_key_enabled = 1;
static bool swap_opt_cmd;

static CGInterpolationQuality zoom_interpolation = kCGInterpolationNone;
static NSTextField *pauseLabel;
/* Shutdown gate: AppKit's timer may outlive QEMU's device model. */
static bool cocoa_drive_activity_enabled;

/*
 * A running VM is ongoing user-requested work, even when none of its
 * windows is visible. Serialize the token with the VM state callbacks;
 * NSProcessInfo is thread-safe and does not need the AppKit main queue.
 */
static VMChangeStateEntry *cocoa_background_state;
static id cocoa_background_activity;

static void cocoa_background_vm_state(void *opaque, bool running,
                                      RunState state)
{
    @autoreleasepool {
        NSProcessInfo *process = [NSProcessInfo processInfo];

        if (running && !cocoa_background_activity) {
            cocoa_background_activity = [[process
                beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
                reason:@"Running QEMU virtual machine"] retain];
        } else if (!running && cocoa_background_activity) {
            [process endActivity:cocoa_background_activity];
            [cocoa_background_activity release];
            cocoa_background_activity = nil;
        }
    }
}

static void cocoa_background_init(void)
{
    cocoa_background_state = qemu_add_vm_change_state_handler(
        cocoa_background_vm_state, NULL);
    cocoa_background_vm_state(NULL, runstate_is_running(), runstate_get());
}

static void cocoa_background_cleanup(void)
{
    if (cocoa_background_state) {
        qemu_del_vm_change_state_handler(cocoa_background_state);
        cocoa_background_state = NULL;
        cocoa_background_vm_state(NULL, false, runstate_get());
    }
}

static bool allow_events;

static NSInteger cbchangecount = -1;
static QemuClipboardInfo *cbinfo;
static QemuEvent cbevent;
static QemuCocoaPasteboardTypeOwner *cbowner;

// Utility functions to run specified code block with the BQL held
typedef void (^CodeBlock)(void);
typedef bool (^BoolCodeBlock)(void);

static void with_bql(CodeBlock block)
{
    bool locked = bql_locked();
    if (!locked) {
        bql_lock();
    }
    block();
    if (!locked) {
        bql_unlock();
    }
}

static bool bool_with_bql(BoolCodeBlock block)
{
    bool locked = bql_locked();
    bool val;

    if (!locked) {
        bql_lock();
    }
    val = block();
    if (!locked) {
        bql_unlock();
    }
    return val;
}

static int cocoa_keycode_to_linux(int keycode)
{
    if (qemu_input_map_osx_to_linux_len <= keycode) {
        error_report("(cocoa) warning unknown keycode 0x%x", keycode);
        return 0;
    }
    return qemu_input_map_osx_to_linux[keycode];
}

/* Displays an alert dialog box with the specified message */
static void QEMU_Alert(NSString *message)
{
    NSAlert *alert;
    alert = [NSAlert new];
    [alert setMessageText: message];
    [alert runModal];
    [alert release];
}

/* Handles any errors that happen with a device transaction */
static void handleAnyDeviceErrors(Error * err)
{
    if (err) {
        QEMU_Alert([NSString stringWithCString: error_get_pretty(err)
                                      encoding: NSASCIIStringEncoding]);
        error_free(err);
    }
}

static NSEdgeInsets cocoa_screen_safe_area_insets(NSScreen *screen)
{
    NSEdgeInsets insets = { 0 };

#if MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_VERSION_12_0
    if (@available(macOS 12.0, *)) {
        return [screen safeAreaInsets];
    }
#else
    if ([screen respondsToSelector:@selector(safeAreaInsets)]) {
        return [screen safeAreaInsets];
    }
#endif

    return insets;
}

static void cocoa_set_clips_to_bounds(NSView *view, BOOL clips)
{
#if MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_VERSION_14_0
    if (@available(macOS 14.0, *)) {
        [view setClipsToBounds:clips];
        return;
    }
#else
    if ([view respondsToSelector:@selector(setClipsToBounds:)]) {
        [view setClipsToBounds:clips];
        return;
    }
#endif

    [[view layer] setMasksToBounds:clips];
}

static CGDirectDisplayID cocoa_screen_display_id(NSScreen *screen)
{
#if MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_VERSION_26_0
    if (@available(macOS 26.0, *)) {
        return [screen CGDirectDisplayID];
    }
#else
    if ([screen respondsToSelector:@selector(CGDirectDisplayID)]) {
        return [screen CGDirectDisplayID];
    }
#endif

    NSDictionary *description = [screen deviceDescription];
    return [[description objectForKey:@"NSScreenNumber"] unsignedIntValue];
}

#if MAC_OS_X_VERSION_MIN_REQUIRED < MAC_OS_VERSION_12_0
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static bool cocoa_legacy_refresh_rate(CGDirectDisplayID display, double *rate)
{
    CVDisplayLinkRef displayLink;
    CVTime period;

    if (CVDisplayLinkCreateWithCGDisplay(display, &displayLink) !=
        kCVReturnSuccess) {
        return false;
    }

    period = CVDisplayLinkGetNominalOutputVideoRefreshPeriod(displayLink);
    CVDisplayLinkRelease(displayLink);

    if ((period.flags & kCVTimeIsIndefinite) || period.timeValue <= 0 ||
        period.timeScale <= 0) {
        return false;
    }

    *rate = (double)period.timeScale / period.timeValue;
    return *rate > 0.0;
}

#pragma clang diagnostic pop
#endif

static bool cocoa_screen_refresh_rate(NSScreen *screen,
                                      CGDirectDisplayID display,
                                      double *rate)
{
    NSTimeInterval interval;

#if MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_VERSION_12_0
    if (@available(macOS 12.0, *)) {
        interval = [screen minimumRefreshInterval];
        if (interval > 0.0) {
            *rate = 1.0 / interval;
            return true;
        }
    }
#else
    if ([screen respondsToSelector:@selector(minimumRefreshInterval)]) {
        interval = [screen minimumRefreshInterval];
        if (interval > 0.0) {
            *rate = 1.0 / interval;
            return true;
        }
    }
#endif

#if MAC_OS_X_VERSION_MIN_REQUIRED < MAC_OS_VERSION_12_0
    return cocoa_legacy_refresh_rate(display, rate);
#else
    (void)display;
    return false;
#endif
}

/*
 ------------------------------------------------------
    QemuCocoaView
 ------------------------------------------------------
*/
@interface QemuCocoaView : NSView
{
    CocoaConsole *console;
    QEMUScreen screen;
    pixman_image_t *pixman_image;
    /*
     * Coalesce display updates while the AppKit main queue is busy.
     * Protected by @synchronized(self); coordinates are guest top-left.
     */
    NSRect pendingDisplayRects[8];
    NSUInteger pendingDisplayCount;
    BOOL displayFlushScheduled;
    /* The state surrounding mouse grabbing is potentially confusing.
     * isAbsoluteEnabled tracks qemu_input_is_absolute() [ie "is the emulated
     *   pointing device an absolute-position one?"], but is only updated on
     *   next refresh.
     * isMouseGrabbed tracks whether GUI events are directed to the guest;
     *   it controls whether special keys like Cmd get sent to the guest,
     *   and whether we capture the mouse when in non-absolute mode.
     */
    BOOL isMouseGrabbed;
    BOOL isAbsoluteEnabled;
    CFMachPortRef eventsTap;
    CGColorSpaceRef colorspace;
    CALayer *cursorLayer;
    CALayer *brightnessLayer;
    uint8_t brightnessLevel;
    QEMUCursor *cursor;
    int mouseX;
    int mouseY;
    bool mouseOn;
}
- (id)initWithFrame:(NSRect)frameRect console:(CocoaConsole *)givenConsole;
- (void) switchSurface:(pixman_image_t *)image;
- (BOOL) queueDisplayRect:(NSRect)rect;
- (void) flushDisplayRects;
- (void) grabMouse;
- (void) ungrabMouse;
- (void) setFullGrab:(id)sender;
- (void) toggleDisplayBrightness;
- (void) handleMonitorInput:(NSEvent *)event;
- (bool) handleEvent:(NSEvent *)event;
- (bool) handleEventLocked:(NSEvent *)event;
- (void) notifyMouseModeChange;
- (BOOL) isMouseGrabbed;
- (QEMUScreen) gscreen;
- (void) raiseAllKeys;
@end

static CGEventRef handleTapEvent(CGEventTapProxy proxy, CGEventType type, CGEventRef cgEvent, void *userInfo)
{
    QemuCocoaView *view = userInfo;
    NSEvent *event = [NSEvent eventWithCGEvent:cgEvent];
    if ([view isMouseGrabbed] && [view handleEvent:event]) {
        COCOA_DEBUG("Global events tap: qemu handled the event, capturing!\n");
        return NULL;
    }
    COCOA_DEBUG("Global events tap: qemu did not handle the event, letting it through...\n");

    return cgEvent;
}

@implementation QemuCocoaView
- (id)initWithFrame:(NSRect)frameRect console:(CocoaConsole *)givenConsole
{
    COCOA_DEBUG("QemuCocoaView: initWithFrame\n");

    self = [super initWithFrame:frameRect];
    if (self) {
        console = givenConsole;

        NSTrackingAreaOptions options = NSTrackingActiveInKeyWindow |
                                        NSTrackingMouseEnteredAndExited |
                                        NSTrackingMouseMoved |
                                        NSTrackingInVisibleRect;

        NSTrackingArea *trackingArea =
            [[NSTrackingArea alloc] initWithRect:CGRectZero
                                         options:options
                                           owner:self
                                        userInfo:nil];

        [self addTrackingArea:trackingArea];
        [trackingArea release];
        screen.width = frameRect.size.width;
        screen.height = frameRect.size.height;
        colorspace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        [self setWantsLayer:YES];
        cocoa_set_clips_to_bounds(self, YES);

        /*
         * The screen-light simulation is a host-side black layer.
         * It dims Core Graphics and Metal output while leaving guest
         * VRAM and the macOS display's hardware brightness unchanged.
         * Keep the host cursor above it.
         */
        brightnessLevel = QEMU_DISPLAY_BRIGHTNESS_FULL;
        brightnessLayer = [[CALayer alloc] init];
        [brightnessLayer setFrame:[self bounds]];
        [brightnessLayer setAutoresizingMask:kCALayerWidthSizable |
                                               kCALayerHeightSizable];
        [brightnessLayer setBackgroundColor:[[NSColor blackColor] CGColor]];
        [brightnessLayer setHidden:YES];
        [[self layer] addSublayer:brightnessLayer];

        cursorLayer = [[CALayer alloc] init];
        [cursorLayer setAnchorPoint:CGPointMake(0, 1)];
        [cursorLayer setAutoresizingMask:kCALayerMaxXMargin |
                                         kCALayerMinYMargin];
        [[self layer] addSublayer:cursorLayer];

    }
    return self;
}

- (void) dealloc
{
    COCOA_DEBUG("QemuCocoaView: dealloc\n");

    if (pixman_image) {
        pixman_image_unref(pixman_image);
    }

    if (eventsTap) {
        CFRelease(eventsTap);
    }

    [[NSNotificationCenter defaultCenter]
        removeObserver:self
                  name:NSWindowDidChangeOcclusionStateNotification
                object:nil];

    CGColorSpaceRelease(colorspace);
    [cursorLayer release];
    [brightnessLayer release];
    cursor_unref(cursor);
    [super dealloc];
}

- (BOOL) isOpaque
{
    return YES;
}

/* Per-window presentation only; do not darken unrelated host windows. */
- (void) toggleDisplayBrightness
{
    if (!console || !qemu_console_is_graphic(console->con)) {
        return;
    }

    brightnessLevel = qemu_display_brightness_next(brightnessLevel);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [brightnessLayer setOpacity:
        (float)(QEMU_DISPLAY_BRIGHTNESS_FULL - brightnessLevel) /
        QEMU_DISPLAY_BRIGHTNESS_FULL];
    [brightnessLayer setHidden:
        brightnessLevel == QEMU_DISPLAY_BRIGHTNESS_FULL];
    [CATransaction commit];
}

- (void) viewDidMoveToWindow
{
    NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
    NSWindow *window;

    [super viewDidMoveToWindow];

    [center removeObserver:self
                      name:NSWindowDidChangeOcclusionStateNotification
                    object:nil];
    window = [self window];
    if (window) {
        [center addObserver:self
                   selector:@selector(windowOcclusionStateChanged:)
                       name:NSWindowDidChangeOcclusionStateNotification
                     object:window];
        [self resizeWindow];
        [self setNeedsDisplay:YES];
    }
}

/* Catch up after skipping drawable acquisition for an occluded window. */
- (void) windowOcclusionStateChanged:(NSNotification *)notification
{
    (void)notification;

    if ([[self window] occlusionState] & NSWindowOcclusionStateVisible) {
        [self setNeedsDisplay:YES];
    }
}

- (void) viewDidChangeBackingProperties
{
    NSWindow *window;

    [super viewDidChangeBackingProperties];
    window = [self window];

    /*
     * A change in Retina backing scale also changes the number of physical
     * pixels available to the guest. Keep fixed-size windows at native pixel
     * dimensions without moving them. AppKit owns fullscreen placement and
     * user-resizable windows keep their current point dimensions.
     */
    if (window && !([window styleMask] &
                    (NSWindowStyleMaskResizable | NSWindowStyleMaskFullScreen))) {
        [self resizeWindow];
    }

    [self updateUIInfo];
    [self setNeedsDisplay:YES];
}

- (void) selectConsoleLocked:(unsigned int)index
{
    QemuConsole *con = qemu_console_lookup_by_index(index);

    if (!con) {
        return;
    }

    /*
     * Every graphical head has its own Cocoa window. Selecting it from the
     * View menu or via Ctrl+Alt+1..9 must focus that window, not steal its
     * display listener and show the same guest head in two windows.
     */
    for (NSWindow *window in [NSApp windows]) {
        QemuCocoaView *view = (QemuCocoaView *)[window contentView];

        if ([view isKindOfClass:[QemuCocoaView class]] &&
            view->console->con == con) {
            [window makeKeyAndOrderFront:self];
            return;
        }
    }

    /*
     * Console switching for unbound or text consoles belongs to the main
     * window. In particular, never repurpose a secondary graphical window
     * when a guest requests QEMU's monitor console.
     */
    if (!console->is_primary) {
        for (NSWindow *window in [NSApp windows]) {
            QemuCocoaView *view = (QemuCocoaView *)[window contentView];

            if ([view isKindOfClass:[QemuCocoaView class]] &&
                view->console->is_primary) {
                [view selectConsoleLocked:index];
                [window makeKeyAndOrderFront:self];
                return;
            }
        }
        return;
    }

    qemu_console_unregister_listener(&console->dcl);
    qkbd_state_switch_console(console->kbd, con);
    console->con = con;
    qemu_console_register_listener(con, &console->dcl, &dcl_ops);
    [self notifyMouseModeChange];
    [self updateUIInfo];
}

- (void) hideCursor
{
    if (!cursor_hide) {
        return;
    }
    [NSCursor hide];
}

- (void) unhideCursor
{
    if (!cursor_hide) {
        return;
    }
    [NSCursor unhide];
}

- (void)setMouseX:(int)x y:(int)y on:(bool)on
{
    CGPoint position;

    mouseX = x;
    mouseY = y;
    mouseOn = on;

    position.x = mouseX;
    position.y = screen.height - mouseY;

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [cursorLayer setPosition:position];
    [cursorLayer setHidden:!mouseOn];
    [CATransaction commit];
}

- (void)setCursor:(QEMUCursor *)given_cursor
{
    CGDataProviderRef provider;
    CGImageRef image;
    CGRect bounds = CGRectZero;

    cursor_unref(cursor);
    cursor = given_cursor;

    if (!cursor) {
        return;
    }

    cursor_ref(cursor);

    bounds.size.width = cursor->width;
    bounds.size.height = cursor->height;

    provider = CGDataProviderCreateWithData(
        NULL,
        cursor->data,
        cursor->width * cursor->height * 4,
        NULL
    );

    image = CGImageCreate(
        cursor->width, //width
        cursor->height, //height
        8, //bitsPerComponent
        32, //bitsPerPixel
        cursor->width * 4, //bytesPerRow
        colorspace, //colorspace
        kCGBitmapByteOrder32Little | kCGImageAlphaFirst, //bitmapInfo
        provider, //provider
        NULL, //decode
        0, //interpolate
        kCGRenderingIntentDefault //intent
    );

    CGDataProviderRelease(provider);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [cursorLayer setBounds:bounds];
    [cursorLayer setContents:(id)image];
    [CATransaction commit];
    CGImageRelease(image);
}

- (void) drawRect:(NSRect) rect
{
    COCOA_DEBUG("QemuCocoaView: drawRect\n");

    // get CoreGraphic context
    CGContextRef viewContextRef = [[NSGraphicsContext currentContext] CGContext];

    CGContextSetInterpolationQuality (viewContextRef, zoom_interpolation);
    CGContextSetShouldAntialias (viewContextRef, NO);

    // draw screen bitmap directly to Core Graphics context
    if (!pixman_image) {
        // Draw request before any guest device has set up a framebuffer:
        // just draw an opaque black rectangle
        CGContextSetRGBFillColor(viewContextRef, 0, 0, 0, 1.0);
        CGContextFillRect(viewContextRef, NSRectToCGRect(rect));
    } else {
        int w = pixman_image_get_width(pixman_image);
        int h = pixman_image_get_height(pixman_image);
        int bitsPerPixel = PIXMAN_FORMAT_BPP(pixman_image_get_format(pixman_image));
        int stride = pixman_image_get_stride(pixman_image);
        CGDataProviderRef dataProviderRef = CGDataProviderCreateWithData(
            NULL,
            pixman_image_get_data(pixman_image),
            stride * h,
            NULL
        );
        CGImageRef imageRef = CGImageCreate(
            w, //width
            h, //height
            DIV_ROUND_UP(bitsPerPixel, 8) * 2, //bitsPerComponent
            bitsPerPixel, //bitsPerPixel
            stride, //bytesPerRow
            colorspace, //colorspace
            kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst, //bitmapInfo
            dataProviderRef, //provider
            NULL, //decode
            0, //interpolate
            kCGRenderingIntentDefault //intent
        );
        /*
         * AppKit supplies the dirty rectangles in view coordinates. Clip
         * once and draw the whole guest image into its stable view bounds:
         * cropping a CGImage for each dirty rectangle allocates extra image
         * objects and needlessly repeats the Core Graphics draw call.
         */
        if (imageRef) {
            const NSRect *rectList;
            NSInteger rectCount;

            [self getRectsBeingDrawn:&rectList count:&rectCount];
            CGContextSaveGState(viewContextRef);
            CGContextBeginPath(viewContextRef);
            if (rectCount > 0) {
                for (NSInteger i = 0; i < rectCount; i++) {
                    CGContextAddRect(viewContextRef, NSRectToCGRect(rectList[i]));
                }
            } else {
                CGContextAddRect(viewContextRef, NSRectToCGRect(rect));
            }
            CGContextClip(viewContextRef);
            CGContextDrawImage(viewContextRef, CGRectMake(0, 0, w, h),
                               imageRef);
            CGContextRestoreGState(viewContextRef);
            CGImageRelease(imageRef);
        }
        CGDataProviderRelease(dataProviderRef);
    }
}

- (NSSize)fixAspectRatio:(NSSize)max
{
    NSSize scaled;
    NSSize fixed;

    scaled.width = screen.width * max.height;
    scaled.height = screen.height * max.width;

    /*
     * Here screen is our guest's output size, and max is the size of the
     * largest possible area of the screen we can display on.
     * We want to scale up (screen.width x screen.height) by either:
     *   1) max.height / screen.height
     *   2) max.width / screen.width
     * With the first scale factor the scale will result in an output height of
     * max.height (i.e. we will fill the whole height of the available screen
     * space and have black bars left and right) and with the second scale
     * factor the scaling will result in an output width of max.width (i.e. we
     * fill the whole width of the available screen space and have black bars
     * top and bottom). We need to pick whichever keeps the whole of the guest
     * output on the screen, which is to say the smaller of the two scale
     * factors.
     * To avoid doing more division than strictly necessary, instead of directly
     * comparing scale factors 1 and 2 we instead calculate and compare those
     * two scale factors multiplied by (screen.height * screen.width).
     */
    if (scaled.width < scaled.height) {
        fixed.width = scaled.width / screen.height;
        fixed.height = max.height;
    } else {
        fixed.width = max.width;
        fixed.height = scaled.height / screen.width;
    }

    return fixed;
}

- (NSSize) screenSafeAreaSize
{
    NSScreen *windowScreen = [[self window] screen] ?: [NSScreen mainScreen];

    /* During a monitor unplug or window move, AppKit can temporarily have
     * no NSScreen for a window. Never shrink a guest display to zero. */
    if (!windowScreen) {
        return [self frame].size;
    }
    NSSize size = [windowScreen frame].size;
    NSEdgeInsets insets = cocoa_screen_safe_area_insets(windowScreen);
    size.width -= insets.left + insets.right;
    size.height -= insets.top + insets.bottom;
    return size;
}

- (void) resizeWindow
{
    [[self window] setContentAspectRatio:NSMakeSize(screen.width, screen.height)];

    if (!([[self window] styleMask] & NSWindowStyleMaskResizable)) {
        CGFloat width = screen.width / [[self window] backingScaleFactor];
        CGFloat height = screen.height / [[self window] backingScaleFactor];

        /*
         * Guest mode changes may resize the content, but must not move
         * a window the user has positioned on another desktop or monitor.
         * Initial placement is handled by the controller at creation.
         */
        [[self window] setContentSize:NSMakeSize(width, height)];
    } else if ([[self window] styleMask] & NSWindowStyleMaskFullScreen) {
        /* AppKit controls fullscreen window placement. */
        [[self window] setContentSize:[self fixAspectRatio:[self screenSafeAreaSize]]];
    } else {
        [[self window] setContentSize:[self fixAspectRatio:[self frame].size]];
    }
}

- (void) updateBounds
{
    [self setBoundsSize:NSMakeSize(screen.width, screen.height)];
}

- (void) updateUIInfoLocked
{
    /* Must be called with the BQL, i.e. via updateUIInfo */
    NSSize frameSize;
    QemuUIInfo info = { 0 };

    if (!qemu_console_is_graphic(console->con)) {
        return;
    }

    if ([self window] && [[self window] screen]) {
        NSScreen *windowScreen = [[self window] screen];
        CGDirectDisplayID display = cocoa_screen_display_id(windowScreen);
        NSSize screenSize = [windowScreen frame].size;
        CGSize screenPhysicalSize = CGDisplayScreenSize(display);
        bool isFullscreen = ([[self window] styleMask] & NSWindowStyleMaskFullScreen) != 0;
        double rate;

        frameSize = isFullscreen ? [self screenSafeAreaSize] : [self frame].size;

        if (cocoa_screen_refresh_rate(windowScreen, display, &rate)) {
            uint64_t interval = MAX(1, (int)(1000.0 / rate));

            if (console->dcl.update_interval != interval) {
                qemu_console_listener_set_refresh(&console->dcl, interval);
            }
            info.refresh_rate = (int64_t)(1000.0 * rate);
        }

        info.width_mm = frameSize.width / screenSize.width * screenPhysicalSize.width;
        info.height_mm = frameSize.height / screenSize.height * screenPhysicalSize.height;
    } else {
        frameSize = [self frame].size;
        info.width_mm = 0;
        info.height_mm = 0;
    }

    info.xoff = 0;
    info.yoff = 0;
    info.width = frameSize.width * [[self window] backingScaleFactor];
    info.height = frameSize.height * [[self window] backingScaleFactor];

    qemu_console_set_ui_info(console->con, &info, TRUE);
}

- (void) updateUIInfo
{
    if (!allow_events) {
        /*
         * Don't tell QEMU about UI information until this view has its own
         * registered display listener (secondary windows may be positioned
         * and resized before registration).
         * When cocoa_display_init() does register the dcl, the UI layer
         * will call cocoa_switch(), which will call updateUIInfo, so
         * we don't lose any information here.
         */
        return;
    }

    with_bql(^{
        /* Cleanup may unregister the listener before we acquire the BQL. */
        if (console->dcl.ds && console->dcl.con && console->con) {
            [self updateUIInfoLocked];
        }
    });
}

/*
 * Keep a bounded set of dirty areas instead of scheduling one main-thread
 * block per VGA update.  Only overlapping/touching rectangles are merged;
 * distant changes should not turn into a costly full-frame redraw.
 */
- (BOOL) queueDisplayRect:(NSRect)rect
{
    BOOL schedule = NO;

    @synchronized(self) {
        NSUInteger i = 0;

        while (i < pendingDisplayCount) {
            NSRect old = pendingDisplayRects[i];
            if (NSMinX(old) <= NSMaxX(rect) &&
                NSMinX(rect) <= NSMaxX(old) &&
                NSMinY(old) <= NSMaxY(rect) &&
                NSMinY(rect) <= NSMaxY(old)) {
                rect = NSUnionRect(old, rect);
                pendingDisplayRects[i] =
                    pendingDisplayRects[--pendingDisplayCount];
                i = 0;  // The merged area may touch another dirty region.
            } else {
                i++;
            }
        }

        if (pendingDisplayCount < ARRAY_SIZE(pendingDisplayRects)) {
            pendingDisplayRects[pendingDisplayCount++] = rect;
        } else {
            /*
             * A pathological number of disjoint updates must not create
             * an unbounded queue.  Conservatively merge the overflow.
             */
            pendingDisplayRects[0] = NSUnionRect(pendingDisplayRects[0], rect);
        }

        if (!displayFlushScheduled) {
            displayFlushScheduled = YES;
            schedule = YES;
        }
    }
    return schedule;
}

- (void) flushDisplayRects
{
    NSRect rects[ARRAY_SIZE(pendingDisplayRects)];
    NSUInteger count;

    @synchronized(self) {
        count = pendingDisplayCount;
        memcpy(rects, pendingDisplayRects, count * sizeof(rects[0]));
        pendingDisplayCount = 0;
        displayFlushScheduled = NO;
    }

    /* Read screen geometry on the AppKit thread, not the emulation thread. */
    CGFloat height = screen.height;
    for (NSUInteger i = 0; i < count; i++) {
        NSRect rect = rects[i];
        rect.origin.y = height - NSMaxY(rect);
        [self setNeedsDisplayInRect:rect];
    }
}

- (void) switchSurface:(pixman_image_t *)image
{
    COCOA_DEBUG("QemuCocoaView: switchSurface\n");

    int w = pixman_image_get_width(image);
    int h = pixman_image_get_height(image);

    if (w != screen.width || h != screen.height) {
        // Resize before we trigger the redraw, or we'll redraw at the wrong size
        COCOA_DEBUG("switchSurface: new size %d x %d\n", w, h);
        screen.width = w;
        screen.height = h;
        [self resizeWindow];
        [self updateBounds];
    }

    /*
     * A full redraw supersedes dirty rectangles from the old surface.
     * The already-dispatched flush block remains valid and will become a
     * no-op if no new updates are queued.
     */
    @synchronized(self) {
        pendingDisplayCount = 0;
    }

    // update screenBuffer
    if (pixman_image) {
        pixman_image_unref(pixman_image);
    }

    pixman_image = image;
    // Dirty updates queued for the previous surface cannot replace this.
    [self setNeedsDisplay:YES];
}

- (void) setFullGrab:(id)sender
{
    COCOA_DEBUG("QemuCocoaView: setFullGrab\n");

    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) | CGEventMaskBit(kCGEventFlagsChanged);
    eventsTap = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
                                 mask, handleTapEvent, self);
    if (!eventsTap) {
        warn_report("Could not create event tap, system key combos will not be captured.\n");
        return;
    } else {
        COCOA_DEBUG("Global events tap created! Will capture system key combos.\n");
    }

    CFRunLoopRef runLoop = CFRunLoopGetCurrent();
    if (!runLoop) {
        warn_report("Could not obtain current CF RunLoop, system key combos will not be captured.\n");
        return;
    }

    CFRunLoopSourceRef tapEventsSrc = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, eventsTap, 0);
    if (!tapEventsSrc ) {
        warn_report("Could not obtain current CF RunLoop, system key combos will not be captured.\n");
        return;
    }

    CFRunLoopAddSource(runLoop, tapEventsSrc, kCFRunLoopDefaultMode);
    CFRelease(tapEventsSrc);
}

- (void) toggleKey: (unsigned int)keycode {
    qkbd_state_key_event(console->kbd, keycode,
                         !qkbd_state_key_get(console->kbd, keycode));
}

// Does the work of sending input to the monitor
- (void) handleMonitorInput:(NSEvent *)event
{
    int keysym = 0;
    int control_key = 0;

    // if the control key is down
    if ([event modifierFlags] & NSEventModifierFlagControl) {
        control_key = 1;
    }

    /* translates Macintosh keycodes to QEMU's keysym */

    static const int without_control_translation[] = {
        [0 ... 0xff] = 0,   // invalid key

        [kVK_UpArrow]       = QEMU_KEY_UP,
        [kVK_DownArrow]     = QEMU_KEY_DOWN,
        [kVK_RightArrow]    = QEMU_KEY_RIGHT,
        [kVK_LeftArrow]     = QEMU_KEY_LEFT,
        [kVK_Home]          = QEMU_KEY_HOME,
        [kVK_End]           = QEMU_KEY_END,
        [kVK_PageUp]        = QEMU_KEY_PAGEUP,
        [kVK_PageDown]      = QEMU_KEY_PAGEDOWN,
        [kVK_ForwardDelete] = QEMU_KEY_DELETE,
        [kVK_Delete]        = QEMU_KEY_BACKSPACE,
    };

    static const int with_control_translation[] = {
        [0 ... 0xff] = 0,   // invalid key

        [kVK_UpArrow]       = QEMU_KEY_CTRL_UP,
        [kVK_DownArrow]     = QEMU_KEY_CTRL_DOWN,
        [kVK_RightArrow]    = QEMU_KEY_CTRL_RIGHT,
        [kVK_LeftArrow]     = QEMU_KEY_CTRL_LEFT,
        [kVK_Home]          = QEMU_KEY_CTRL_HOME,
        [kVK_End]           = QEMU_KEY_CTRL_END,
        [kVK_PageUp]        = QEMU_KEY_CTRL_PAGEUP,
        [kVK_PageDown]      = QEMU_KEY_CTRL_PAGEDOWN,
    };

    if (control_key != 0) { /* If the control key is being used */
        if ([event keyCode] < ARRAY_SIZE(with_control_translation)) {
            keysym = with_control_translation[[event keyCode]];
        }
    } else {
        if ([event keyCode] < ARRAY_SIZE(without_control_translation)) {
            keysym = without_control_translation[[event keyCode]];
        }
    }

    // if not a key that needs translating
    if (keysym == 0) {
        NSString *ks = [event characters];
        if ([ks length] > 0) {
            keysym = [ks characterAtIndex:0];
        }
    }

    if (keysym) {
        QemuTextConsole *con = QEMU_TEXT_CONSOLE(console->con);
        qemu_text_console_put_keysym(con, keysym);
    }
}

- (bool) handleEvent:(NSEvent *)event
{
    /*
     * AppKit owns menu tracking and modal dialogs, even when the guest
     * has a keyboard grab. Do not take the BQL for unrelated UI events.
     */
    if (!allow_events || !event || [NSApp modalWindow] ||
        [[[NSRunLoop currentRunLoop] currentMode]
            isEqualToString:NSEventTrackingRunLoopMode]) {
        return false;
    }

    switch ([event type]) {
    case NSEventTypeFlagsChanged:
    case NSEventTypeKeyDown:
    case NSEventTypeKeyUp:
    case NSEventTypeScrollWheel:
        break;
    default:
        return false;
    }

    return bool_with_bql(^bool(void) {
        if (!console->con || !console->kbd) {
            return false;
        }
        return [self handleEventLocked:event];
    });
}

- (bool) handleEventLocked:(NSEvent *)event
{
    /* Return true if we handled the event, false if it should be given to OSX */
    COCOA_DEBUG("QemuCocoaView: handleEvent\n");
    InputButton button;
    unsigned int keycode;
    NSUInteger modifiers = [event modifierFlags];

    /*
     * Check -[NSEvent modifierFlags] here.
     *
     * There is a NSEventType for an event notifying the change of
     * -[NSEvent modifierFlags], NSEventTypeFlagsChanged but these operations
     * are performed for any events because a modifier state may change while
     * the application is inactive (i.e. no events fire) and we don't want to
     * wait for another modifier state change to detect such a change.
     *
     * NSEventModifierFlagCapsLock requires a special treatment. The other flags
     * are handled in similar manners.
     *
     * NSEventModifierFlagCapsLock
     * ---------------------------
     *
     * If CapsLock state is changed, "up" and "down" events will be fired in
     * sequence, effectively updates CapsLock state on the guest.
     *
     * The other flags
     * ---------------
     *
     * If a flag is not set, fire "up" events for all keys which correspond to
     * the flag. Note that "down" events are not fired here because the flags
     * checked here do not tell what exact keys are down.
     *
     * If one of the keys corresponding to a flag is down, we rely on
     * -[NSEvent keyCode] of an event whose -[NSEvent type] is
     * NSEventTypeFlagsChanged to know the exact key which is down, which has
     * the following two downsides:
     * - It does not work when the application is inactive as described above.
     * - It malfactions *after* the modifier state is changed while the
     *   application is inactive. It is because -[NSEvent keyCode] does not tell
     *   if the key is up or down, and requires to infer the current state from
     *   the previous state. It is still possible to fix such a malfanction by
     *   completely leaving your hands from the keyboard, which hopefully makes
     *   this implementation usable enough.
     */
    if (!!(modifiers & NSEventModifierFlagCapsLock) !=
        qkbd_state_modifier_get(console->kbd, QKBD_MOD_CAPSLOCK)) {
        qkbd_state_key_event(console->kbd, KEY_CAPSLOCK, true);
        qkbd_state_key_event(console->kbd, KEY_CAPSLOCK, false);
    }

    if (!(modifiers & NSEventModifierFlagShift)) {
        qkbd_state_key_event(console->kbd, KEY_LEFTSHIFT, false);
        qkbd_state_key_event(console->kbd, KEY_RIGHTSHIFT, false);
    }
    if (!(modifiers & NSEventModifierFlagControl)) {
        qkbd_state_key_event(console->kbd, KEY_LEFTCTRL, false);
        qkbd_state_key_event(console->kbd, KEY_RIGHTCTRL, false);
    }
    if (!(modifiers & NSEventModifierFlagOption)) {
        if (swap_opt_cmd) {
            qkbd_state_key_event(console->kbd, KEY_LEFTMETA, false);
            qkbd_state_key_event(console->kbd, KEY_RIGHTMETA, false);
        } else {
            qkbd_state_key_event(console->kbd, KEY_LEFTALT, false);
            qkbd_state_key_event(console->kbd, KEY_RIGHTALT, false);
        }
    }
    if (!(modifiers & NSEventModifierFlagCommand)) {
        if (swap_opt_cmd) {
            qkbd_state_key_event(console->kbd, KEY_LEFTALT, false);
            qkbd_state_key_event(console->kbd, KEY_RIGHTALT, false);
        } else {
            qkbd_state_key_event(console->kbd, KEY_LEFTMETA, false);
            qkbd_state_key_event(console->kbd, KEY_RIGHTMETA, false);
        }
    }

    switch ([event type]) {
        case NSEventTypeFlagsChanged:
            switch ([event keyCode]) {
                case kVK_Shift:
                    if (!!(modifiers & NSEventModifierFlagShift)) {
                        [self toggleKey:KEY_LEFTSHIFT];
                    }
                    break;

                case kVK_RightShift:
                    if (!!(modifiers & NSEventModifierFlagShift)) {
                        [self toggleKey:KEY_RIGHTSHIFT];
                    }
                    break;

                case kVK_Control:
                    if (!!(modifiers & NSEventModifierFlagControl)) {
                        [self toggleKey:KEY_LEFTCTRL];
                    }
                    break;

                case kVK_RightControl:
                    if (!!(modifiers & NSEventModifierFlagControl)) {
                        [self toggleKey:KEY_RIGHTCTRL];
                    }
                    break;

                case kVK_Option:
                    if (!!(modifiers & NSEventModifierFlagOption)) {
                        if (swap_opt_cmd) {
                            [self toggleKey:KEY_LEFTMETA];
                        } else {
                            [self toggleKey:KEY_LEFTALT];
                        }
                    }
                    break;

                case kVK_RightOption:
                    if (!!(modifiers & NSEventModifierFlagOption)) {
                        if (swap_opt_cmd) {
                            [self toggleKey:KEY_RIGHTMETA];
                        } else {
                            [self toggleKey:KEY_RIGHTALT];
                        }
                    }
                    break;

                /* Don't pass command key changes to guest unless mouse is grabbed */
                case kVK_Command:
                    if (isMouseGrabbed &&
                        !!(modifiers & NSEventModifierFlagCommand) &&
                        left_command_key_enabled) {
                        if (swap_opt_cmd) {
                            [self toggleKey:KEY_LEFTALT];
                        } else {
                            [self toggleKey:KEY_LEFTMETA];
                        }
                    }
                    break;

                case kVK_RightCommand:
                    if (isMouseGrabbed &&
                        !!(modifiers & NSEventModifierFlagCommand)) {
                        if (swap_opt_cmd) {
                            [self toggleKey:KEY_RIGHTALT];
                        } else {
                            [self toggleKey:KEY_RIGHTMETA];
                        }
                    }
                    break;
            }
            return true;
        case NSEventTypeKeyDown:
            keycode = cocoa_keycode_to_linux([event keyCode]);

            // forward command key combos to the host UI unless the mouse is grabbed
            if (!isMouseGrabbed && ([event modifierFlags] & NSEventModifierFlagCommand)) {
                return false;
            }

            /*
             * Physical B is consistent with SDL's scancode shortcut even
             * when Option changes text input. Suppress key repeat and
             * consume both host-only key events before guest dispatch.
             */
            if ([event keyCode] == kVK_ANSI_B &&
                (modifiers & (NSEventModifierFlagControl |
                              NSEventModifierFlagOption)) ==
                (NSEventModifierFlagControl | NSEventModifierFlagOption) &&
                qemu_console_is_graphic(console->con)) {
                if (![event isARepeat]) {
                    [self toggleDisplayBrightness];
                }
                return true;
            }

            // handle control + alt Key Combos (ctrl+alt+[1..9,g] is reserved for QEMU)
            if (([event modifierFlags] & NSEventModifierFlagControl) && ([event modifierFlags] & NSEventModifierFlagOption)) {
                NSString *keychar = [event charactersIgnoringModifiers];
                if ([keychar length] == 1) {
                    char key = [keychar characterAtIndex:0];
                    switch (key) {

                        // enable graphic console
                        case '1' ... '9':
                            [self selectConsoleLocked:key - '0' - 1]; /* ascii math */
                            return true;

                        // release the mouse grab
                        case 'g':
                            [self ungrabMouse];
                            return true;
                    }
                }
            }

            if (qemu_console_is_graphic(console->con)) {
                qkbd_state_key_event(console->kbd, keycode, true);
            } else {
                [self handleMonitorInput: event];
            }
            return true;
        case NSEventTypeKeyUp:
            if ([event keyCode] == kVK_ANSI_B &&
                (modifiers & (NSEventModifierFlagControl |
                              NSEventModifierFlagOption)) ==
                (NSEventModifierFlagControl | NSEventModifierFlagOption) &&
                qemu_console_is_graphic(console->con)) {
                return true;
            }
            keycode = cocoa_keycode_to_linux([event keyCode]);

            // don't pass the guest a spurious key-up if we treated this
            // command-key combo as a host UI action
            if (!isMouseGrabbed && ([event modifierFlags] & NSEventModifierFlagCommand)) {
                return true;
            }

            if (qemu_console_is_graphic(console->con)) {
                qkbd_state_key_event(console->kbd, keycode, false);
            }
            return true;
        case NSEventTypeScrollWheel:
            /*
             * Send wheel events to the guest regardless of window focus.
             * This is in-line with standard Mac OS X UI behaviour.
             */

            /* Determine if this is a scroll up or scroll down event */
            if ([event deltaY] != 0) {
                button = ([event deltaY] > 0) ?
                    INPUT_BUTTON_WHEEL_UP : INPUT_BUTTON_WHEEL_DOWN;
            } else if ([event deltaX] != 0) {
                button = ([event deltaX] > 0) ?
                    INPUT_BUTTON_WHEEL_LEFT : INPUT_BUTTON_WHEEL_RIGHT;
            } else {
                /*
                 * We shouldn't have got a scroll event when deltaY and delta Y
                 * are zero, hence no harm in dropping the event
                 */
                return true;
            }

            qemu_input_queue_btn(console->con, button, true);
            qemu_input_event_sync();
            qemu_input_queue_btn(console->con, button, false);
            qemu_input_event_sync();

            return true;
        default:
            return false;
    }
}

- (void) handleMouseEvent:(NSEvent *)event button:(InputButton)button down:(bool)down
{
    if (!isMouseGrabbed) {
        return;
    }

    with_bql(^{
        qemu_input_queue_btn(console->con, button, down);
    });

    [self handleMouseEvent:event];
}

- (void) handleMouseEvent:(NSEvent *)event
{
    if (!isMouseGrabbed) {
        return;
    }

    with_bql(^{
        if (isAbsoluteEnabled) {
            CGFloat d = (CGFloat)screen.height / [self frame].size.height;
            NSPoint p = [event locationInWindow];

            /* Note that the origin for Cocoa mouse coords is bottom left, not top left. */
            qemu_input_queue_abs(console->con, INPUT_AXIS_X, p.x * d, 0, screen.width);
            qemu_input_queue_abs(console->con, INPUT_AXIS_Y, screen.height - p.y * d, 0, screen.height);
        } else {
            qemu_input_queue_rel(console->con, INPUT_AXIS_X, [event deltaX]);
            qemu_input_queue_rel(console->con, INPUT_AXIS_Y, [event deltaY]);
        }

        qemu_input_event_sync();
    });
}

- (void) mouseExited:(NSEvent *)event
{
    if (isAbsoluteEnabled && isMouseGrabbed) {
        [self ungrabMouse];
    }
}

- (void) mouseEntered:(NSEvent *)event
{
    if (isAbsoluteEnabled && !isMouseGrabbed) {
        [self grabMouse];
    }
}

- (void) mouseMoved:(NSEvent *)event
{
    [self handleMouseEvent:event];
}

- (void) mouseDown:(NSEvent *)event
{
    [self handleMouseEvent:event button:INPUT_BUTTON_LEFT down:true];
}

- (void) rightMouseDown:(NSEvent *)event
{
    [self handleMouseEvent:event button:INPUT_BUTTON_RIGHT down:true];
}

- (void) otherMouseDown:(NSEvent *)event
{
    [self handleMouseEvent:event button:INPUT_BUTTON_MIDDLE down:true];
}

- (void) mouseDragged:(NSEvent *)event
{
    [self handleMouseEvent:event];
}

- (void) rightMouseDragged:(NSEvent *)event
{
    [self handleMouseEvent:event];
}

- (void) otherMouseDragged:(NSEvent *)event
{
    [self handleMouseEvent:event];
}

- (void) mouseUp:(NSEvent *)event
{
    if (!isMouseGrabbed) {
        [self grabMouse];
    }

    [self handleMouseEvent:event button:INPUT_BUTTON_LEFT down:false];
}

- (void) rightMouseUp:(NSEvent *)event
{
    [self handleMouseEvent:event button:INPUT_BUTTON_RIGHT down:false];
}

- (void) otherMouseUp:(NSEvent *)event
{
    [self handleMouseEvent:event button:INPUT_BUTTON_MIDDLE down:false];
}

- (void) grabMouse
{
    COCOA_DEBUG("QemuCocoaView: grabMouse\n");

    [[self window] setTitle:[NSString stringWithFormat:
        @"%@ - (Press  " UC_CTRL_KEY " " UC_ALT_KEY " G  to release Mouse)",
        console->windowTitle ?: @"QEMU"]];
    [self hideCursor];
    CGAssociateMouseAndMouseCursorPosition(isAbsoluteEnabled);
    isMouseGrabbed = TRUE; // while isMouseGrabbed = TRUE, QemuCocoaApp sends all events to this view
}

- (void) ungrabMouse
{
    COCOA_DEBUG("QemuCocoaView: ungrabMouse\n");
    if (!isMouseGrabbed) {
        return;
    }
    [[self window] setTitle:console->windowTitle ?: @"QEMU"];
    [self unhideCursor];
    CGAssociateMouseAndMouseCursorPosition(TRUE);
    isMouseGrabbed = FALSE;
    [self raiseAllButtons];
}

- (void) notifyMouseModeChange {
    if (!console->con || !console->kbd) {
        return;
    }
    bool tIsAbsoluteEnabled = bool_with_bql(^{
        return qemu_input_is_absolute(console->con);
    });

    if (tIsAbsoluteEnabled == isAbsoluteEnabled) {
        return;
    }

    isAbsoluteEnabled = tIsAbsoluteEnabled;

    if (isMouseGrabbed) {
        if (isAbsoluteEnabled) {
            [self ungrabMouse];
        } else {
            CGAssociateMouseAndMouseCursorPosition(isAbsoluteEnabled);
        }
    }
}
- (BOOL) isMouseGrabbed {return isMouseGrabbed;}
- (QEMUScreen) gscreen {return screen;}

/*
 * Makes the target think all down keys are being released.
 * This prevents a stuck key problem, since we will not see
 * key up events for those keys after we have lost focus.
 */
- (void) raiseAllKeys
{
    with_bql(^{
        if (console->kbd) {
            qkbd_state_lift_all_keys(console->kbd);
        }
    });
}

- (void) raiseAllButtons
{
    with_bql(^{
        if (console->con) {
            qemu_input_queue_btn(console->con, INPUT_BUTTON_LEFT, false);
            qemu_input_queue_btn(console->con, INPUT_BUTTON_RIGHT, false);
            qemu_input_queue_btn(console->con, INPUT_BUTTON_MIDDLE, false);
        }
    });
}
@end



/*
 ------------------------------------------------------
    QemuCocoaAppController
 ------------------------------------------------------
*/
@interface QemuCocoaAppController : NSObject
                                       <NSWindowDelegate, NSApplicationDelegate>
{
    CocoaConsole console;
    GPtrArray *extraConsoles;
    NSTimer *driveActivityTimer;
    NSTextField *driveActivityLabels[DRIVE_ACTIVITY_COUNT];
    uint64_t driveReadOps[DRIVE_ACTIVITY_COUNT];
    uint64_t driveWriteOps[DRIVE_ACTIVITY_COUNT];
    gint64 driveActivityUntil[DRIVE_ACTIVITY_COUNT];
    BOOL driveActivityActive[DRIVE_ACTIVITY_COUNT];
}
- (void)updateDriveActivity:(NSTimer *)timer;
- (void)stopDriveActivity;
- (void)showModemIndicators:(id)sender;
- (void)showPOSTcard:(id)sender;
- (CocoaConsole *)console;
- (GPtrArray *)extraConsoles;
- (QemuCocoaView *)viewForWindow:(NSWindow *)window;
- (QemuCocoaView *)activeView;
- (void)createAdditionalConsoleWindows;
- (void)showConsoleWindow:(id)sender;
- (void)doToggleFullScreen:(id)sender;
- (void)setFullGrab:(id)sender;
- (void)toggleZoomInterpolation:(id)sender;
- (void)showQEMUDoc:(id)sender;
- (void)zoomToFit:(id) sender;
- (void)displayConsole:(id)sender;
- (void)pauseQEMU:(id)sender;
- (void)resumeQEMU:(id)sender;
- (void)displayPause;
- (void)removePause;
- (void)restartQEMU:(id)sender;
- (void)powerDownQEMU:(id)sender;
- (void)ejectDeviceMedia:(id)sender;
- (void)changeDeviceMedia:(id)sender;
- (BOOL)verifyQuit;
- (void)openDocumentation:(NSString *)filename;
- (IBAction) do_about_menu_item: (id) sender;
- (void)adjustSpeed:(id)sender;
- (void)toggleDisplayBrightness:(id)sender;
@end

@implementation QemuCocoaAppController
- (id) init
{
    NSWindow *window;

    COCOA_DEBUG("QemuCocoaAppController: init\n");

    self = [super init];
    if (self) {
        extraConsoles = g_ptr_array_new();

        // create a view and add it to the window
        console.view = [[QemuCocoaView alloc]
            initWithFrame:NSMakeRect(0.0, 0.0, 640.0, 480.0)
                  console:&console];
        if(!console.view) {
            error_report("(cocoa) can't create a view");
            exit(1);
        }

        // create a window
        window = [[NSWindow alloc] initWithContentRect:[console.view frame]
            styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskClosable
            backing:NSBackingStoreBuffered defer:NO];
        if(!window) {
            error_report("(cocoa) can't create window");
            exit(1);
        }
        [window setAcceptsMouseMovedEvents:YES];
        [window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
        [window setTitle:qemu_name ? [NSString stringWithFormat:@"QEMU %s", qemu_name] : @"QEMU"];
        console.windowTitle = [[window title] retain];
        [window setContentView:console.view];
        [window makeKeyAndOrderFront:self];
        [window center];
        [window setDelegate: self];

        /* Native titlebar indicators: presentation-only storage activity. */
        NSView *activityBar = [[NSView alloc]
            initWithFrame:NSMakeRect(0, 0, 190, 23)];
        NSArray *names = @[ @"FDD", @"CD", @"Disk" ];
        for (int i = 0; i < DRIVE_ACTIVITY_COUNT; i++) {
            driveActivityLabels[i] = [[NSTextField alloc]
                initWithFrame:NSMakeRect(63 * i, 0, 63, 22)];
            [driveActivityLabels[i] setBezeled:NO];
            [driveActivityLabels[i] setDrawsBackground:NO];
            [driveActivityLabels[i] setEditable:NO];
            [driveActivityLabels[i] setSelectable:NO];
            [driveActivityLabels[i] setAlignment:NSTextAlignmentCenter];
            [driveActivityLabels[i] setFont:[NSFont systemFontOfSize:11]];
            [driveActivityLabels[i] setTextColor:[NSColor secondaryLabelColor]];
            [driveActivityLabels[i]
                setStringValue:[NSString stringWithFormat:@"● %@", names[i]]];
            [driveActivityLabels[i]
                setToolTip:@"Completed read/write I/O; not a physical LED"];
            [activityBar addSubview:driveActivityLabels[i]];
        }
        NSTitlebarAccessoryViewController *activityAccessory =
            [[NSTitlebarAccessoryViewController alloc] init];
        [activityAccessory setView:activityBar];
        [activityAccessory setLayoutAttribute:NSLayoutAttributeRight];
        [window addTitlebarAccessoryViewController:activityAccessory];
        [activityAccessory release];
        [activityBar release];

        /* Start sampling after the AppKit runloop begins, not while
         * QEMU's initialization thread is holding the BQL. */
        driveActivityTimer = [[NSTimer scheduledTimerWithTimeInterval:0.08
            target:self selector:@selector(updateDriveActivity:)
            userInfo:nil repeats:YES] retain];

        /* Used for displaying pause on the screen */
        pauseLabel = [NSTextField new];
        [pauseLabel setBezeled:YES];
        [pauseLabel setDrawsBackground:YES];
        [pauseLabel setBackgroundColor: [NSColor whiteColor]];
        [pauseLabel setEditable:NO];
        [pauseLabel setSelectable:NO];
        [pauseLabel setStringValue: @"Paused"];
        [pauseLabel setFont: [NSFont fontWithName: @"Helvetica" size: 90]];
        [pauseLabel setTextColor: [NSColor blackColor]];
        [pauseLabel sizeToFit];
    }
    return self;
}

- (void)showModemIndicators:(id)sender
{
    (void)sender;
    cocoa_modem_indicators_show();
}

- (void)showPOSTcard:(id)sender
{
    (void)sender;
    cocoa_postcard_show();
}

- (void)stopDriveActivity
{
    [driveActivityTimer invalidate];
    [driveActivityTimer release];
    driveActivityTimer = nil;
}

- (void)updateDriveActivity:(NSTimer *)timer
{
    DriveActivitySnapshot snapshot;
    DriveActivitySnapshot *output = &snapshot;
    gint64 now;

    if (!qatomic_read(&cocoa_drive_activity_enabled)) {
        [self stopDriveActivity];
        return;
    }
    with_bql(^{
        if (qatomic_read(&cocoa_drive_activity_enabled)) {
            blk_get_drive_activity_snapshot(output);
        } else {
            memset(output, 0, sizeof(*output));
        }
    });
    if (!qatomic_read(&cocoa_drive_activity_enabled)) {
        [self stopDriveActivity];
        return;
    }

    now = g_get_monotonic_time();
    for (int i = 0; i < DRIVE_ACTIVITY_COUNT; i++) {
        BOOL active;
        BOOL hidden = !snapshot.drives[i];

        if (snapshot.read_ops[i] > driveReadOps[i] ||
            snapshot.write_ops[i] > driveWriteOps[i]) {
            driveActivityUntil[i] = now + 180000;
        }
        driveReadOps[i] = snapshot.read_ops[i];
        driveWriteOps[i] = snapshot.write_ops[i];
        active = snapshot.drives[i] && now < driveActivityUntil[i];
        if ([driveActivityLabels[i] isHidden] != hidden) {
            [driveActivityLabels[i] setHidden:hidden];
        }
        if (driveActivityActive[i] != active) {
            driveActivityActive[i] = active;
            [driveActivityLabels[i] setTextColor:
                active ? [NSColor systemOrangeColor] :
                         [NSColor secondaryLabelColor]];
        }
    }
}

- (CocoaConsole *)console
{
    return &console;
}

- (GPtrArray *)extraConsoles
{
    return extraConsoles;
}

- (QemuCocoaView *)viewForWindow:(NSWindow *)window
{
    NSView *view = [window contentView];

    return [view isKindOfClass:[QemuCocoaView class]] ?
        (QemuCocoaView *)view : nil;
}

- (QemuCocoaView *)activeView
{
    QemuCocoaView *view = [self viewForWindow:[NSApp keyWindow]];

    return view ? view : console.view;
}

/* Each graphical QEMU head receives its own listener, keyboard state, view,
 * and window. The legacy View menu still selects text/monitor consoles. */
- (void)createAdditionalConsoleWindows
{
    NSArray *screens = [NSScreen screens];
    NSUInteger screenCount = [screens count];
    NSMenu *windowMenu = [[[NSApp mainMenu] itemWithTitle:@"Window"] submenu];
    unsigned int index;

    for (index = 0; ; index++) {
        QemuConsole *guest = qemu_console_lookup_by_index(index);
        CocoaConsole *extra;
        NSWindow *window;
        NSScreen *target;
        NSRect visible, frame;
        g_autofree char *label = NULL;
        NSMenuItem *menuItem;

        if (!guest) {
            break;
        }
        if (!qemu_console_is_graphic(guest) || guest == console.con) {
            continue;
        }

        extra = g_new0(CocoaConsole, 1);
        extra->con = guest;
        extra->view = [[QemuCocoaView alloc]
            initWithFrame:NSMakeRect(0, 0, 640, 480) console:extra];
        if (!extra->view) {
            error_report("(cocoa) cannot create additional display view");
            exit(1);
        }
        window = [[NSWindow alloc]
            initWithContentRect:[extra->view frame]
                      styleMask:NSWindowStyleMaskTitled |
                                NSWindowStyleMaskMiniaturizable |
                                NSWindowStyleMaskClosable |
                                NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered defer:NO];
        if (!window) {
            error_report("(cocoa) cannot create additional display window");
            exit(1);
        }

        [window setReleasedWhenClosed:NO];
        [window setAcceptsMouseMovedEvents:YES];
        [window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
        label = qemu_console_get_label(guest);
        [window setTitle:[NSString stringWithFormat:@"QEMU - %s",
                          label ? label : "Display"]];
        extra->windowTitle = [[window title] retain];
        [window setContentView:extra->view];
        [window setDelegate:self];

        /* NSScreen coordinates are global and may have negative origins.
         * Spread guest heads over actual attached monitors when available. */
        target = screenCount ? [screens objectAtIndex:
                 (1 + extraConsoles->len) % screenCount] : nil;
        if (target) {
            visible = [target visibleFrame];
            frame = [window frame];
            CGFloat cascade = MIN(120.0, (extraConsoles->len + 1) * 24.0);
            /*
             * The macOS desktop may include displays to the left or below
             * the main monitor (negative origins). Keep the guest window
             * inside the selected screen's visible area whenever it fits;
             * a cascade offset alone could push the right edge off-screen.
             */
            CGFloat roomX = MAX(0, NSWidth(visible) - NSWidth(frame));
            CGFloat roomY = MAX(0, NSHeight(visible) - NSHeight(frame));
            [window setFrameOrigin:NSMakePoint(
                NSMinX(visible) + MIN(roomX, MAX(0, roomX / 2 + cascade)),
                NSMinY(visible) + MIN(roomY, MAX(0, roomY / 2 - cascade)))];
        }

        g_ptr_array_add(extraConsoles, extra);
        qemu_console_register_listener(guest, &extra->dcl, &dcl_ops);
        extra->kbd = qkbd_state_init(extra->dcl.con);
        extra->mouse_mode_change_notifier.notify =
            cocoa_mouse_mode_change_notify;
        qemu_add_mouse_mode_change_notifier(
            &extra->mouse_mode_change_notifier);
        [window makeKeyAndOrderFront:self];
        [extra->view notifyMouseModeChange];
        [extra->view updateUIInfo];

        menuItem = [windowMenu addItemWithTitle:[window title]
                                         action:@selector(showConsoleWindow:)
                                  keyEquivalent:@""];
        [menuItem setTarget:self];
        [menuItem setTag:extraConsoles->len - 1];
    }

    /* Keep the first guest screen as the focused display at startup. */
    [[console.view window] makeKeyAndOrderFront:self];
}

- (void)showConsoleWindow:(id)sender
{
    NSInteger index = [sender tag];

    if (index >= 0 && (NSUInteger)index < extraConsoles->len) {
        CocoaConsole *extra = g_ptr_array_index(extraConsoles, index);
        [[extra->view window] makeKeyAndOrderFront:self];
    }
}

- (void) dealloc
{
    COCOA_DEBUG("QemuCocoaAppController: dealloc\n");

    [self stopDriveActivity];
    for (int i = 0; i < DRIVE_ACTIVITY_COUNT; i++) {
        [driveActivityLabels[i] release];
    }
    for (guint i = 0; i < extraConsoles->len; i++) {
        CocoaConsole *extra = g_ptr_array_index(extraConsoles, i);
        [[extra->view window] setDelegate:nil];
        [[extra->view window] close];
        [extra->view release];
        [extra->windowTitle release];
        g_free(extra);
    }
    g_ptr_array_free(extraConsoles, TRUE);
    [console.windowTitle release];
    [console.view release];
    console.view = nil;

    [super dealloc];
}

- (void)applicationDidFinishLaunching: (NSNotification *) note
{
    COCOA_DEBUG("QemuCocoaAppController: applicationDidFinishLaunching\n");
    allow_events = true;
    cocoa_postcard_show();
    [console.view updateUIInfo];
    for (guint i = 0; i < extraConsoles->len; i++) {
        CocoaConsole *extra = g_ptr_array_index(extraConsoles, i);
        [extra->view updateUIInfo];
    }
}

- (void)applicationWillTerminate:(NSNotification *)aNotification
{
    COCOA_DEBUG("QemuCocoaAppController: applicationWillTerminate\n");

    with_bql(^{
        shutdown_action = SHUTDOWN_ACTION_POWEROFF;
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_HOST_UI);
    });

    /*
     * Sleep here, because returning will cause OSX to kill us
     * immediately; the QEMU main loop will handle the shutdown
     * request and terminate the process.
     */
    [NSThread sleepForTimeInterval:INFINITY];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)theApplication
{
    return YES;
}

- (NSApplicationTerminateReply)applicationShouldTerminate:
                                                         (NSApplication *)sender
{
    COCOA_DEBUG("QemuCocoaAppController: applicationShouldTerminate\n");
    return [self verifyQuit];
}

- (void)windowDidChangeScreen:(NSNotification *)notification
{
    [[self viewForWindow:[notification object]] updateUIInfo];
}

- (void)windowDidEnterFullScreen:(NSNotification *)notification
{
    [[self viewForWindow:[notification object]] grabMouse];
}

- (void)windowDidExitFullScreen:(NSNotification *)notification
{
    QemuCocoaView *view = [self viewForWindow:[notification object]];

    [view resizeWindow];
    [view ungrabMouse];
}

- (void)windowDidResize:(NSNotification *)notification
{
    QemuCocoaView *view = [self viewForWindow:[notification object]];

    [view updateBounds];
    [view updateUIInfo];
}

/* Called when the user clicks on a window's close button */
- (BOOL)windowShouldClose:(id)sender
{
    COCOA_DEBUG("QemuCocoaAppController: windowShouldClose\n");
    if (sender != [console.view window]) {
        /* Hide a secondary guest head, without shutting down the VM or
         * freeing its display listener. The Window menu can reopen it. */
        [sender orderOut:self];
        return NO;
    }
    [NSApp terminate: sender];
    /* If the user allows the application to quit then the call to
     * NSApp terminate will never return. If we get here then the user
     * cancelled the quit, so we should return NO to not permit the
     * closing of this window.
     */
    return NO;
}

- (NSApplicationPresentationOptions) window:(NSWindow *)window
                                     willUseFullScreenPresentationOptions:(NSApplicationPresentationOptions)proposedOptions;

{
    return (proposedOptions & ~(NSApplicationPresentationAutoHideDock | NSApplicationPresentationAutoHideMenuBar)) |
           NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar;
}

/*
 * Called when QEMU goes into the background. Note that
 * [-NSWindowDelegate windowDidResignKey:] is used here instead of
 * [-NSApplicationDelegate applicationWillResignActive:] because it cannot
 * detect that the window loses focus when the deck is clicked on macOS 13.2.1.
 */
- (void) windowDidResignKey: (NSNotification *)aNotification
{
    QemuCocoaView *view = [self viewForWindow:[aNotification object]];

    COCOA_DEBUG("%s\n", __func__);
    [view ungrabMouse];
    [view raiseAllKeys];
}

/* We abstract the method called by the Enter Fullscreen menu item
 * because Mac OS 10.7 and higher disables it. This is because of the
 * menu item's old selector's name toggleFullScreen:
 */
- (void) doToggleFullScreen:(id)sender
{
    [[[self activeView] window] toggleFullScreen:sender];
}

- (void)toggleDisplayBrightness:(id)sender
{
    [[self activeView] toggleDisplayBrightness];
}

- (void) setFullGrab:(id)sender
{
    COCOA_DEBUG("QemuCocoaAppController: setFullGrab\n");

    [console.view setFullGrab:sender];
}

/* Tries to find then open the specified filename */
- (void) openDocumentation: (NSString *) filename
{
    /* Where to look for local files */
    NSString *path_array[] = {@"../share/doc/qemu/", @"../doc/qemu/", @"docs/"};
    NSString *full_file_path;
    NSURL *full_file_url;

    /* iterate thru the possible paths until the file is found */
    int index;
    for (index = 0; index < ARRAY_SIZE(path_array); index++) {
        full_file_path = [[NSBundle mainBundle] executablePath];
        full_file_path = [full_file_path stringByDeletingLastPathComponent];
        full_file_path = [NSString stringWithFormat: @"%@/%@%@", full_file_path,
                          path_array[index], filename];
        full_file_url = [NSURL fileURLWithPath: full_file_path
                                   isDirectory: false];
        if ([[NSWorkspace sharedWorkspace] openURL: full_file_url] == YES) {
            return;
        }
    }

    /* If none of the paths opened a file */
    NSBeep();
    QEMU_Alert(@"Failed to open file");
}

- (void)showQEMUDoc:(id)sender
{
    COCOA_DEBUG("QemuCocoaAppController: showQEMUDoc\n");

    [self openDocumentation: @"index.html"];
}

/* Stretches video to fit host monitor size */
- (void)zoomToFit:(id) sender
{
    QemuCocoaView *view = [self activeView];
    NSWindowStyleMask styleMask = [[view window] styleMask] ^ NSWindowStyleMaskResizable;

    [[view window] setStyleMask:styleMask];
    [sender setState:styleMask & NSWindowStyleMaskResizable ? NSControlStateValueOn : NSControlStateValueOff];
    [view resizeWindow];
}

- (void)toggleZoomInterpolation:(id) sender
{
    if (zoom_interpolation == kCGInterpolationNone) {
        zoom_interpolation = kCGInterpolationLow;
        [sender setState: NSControlStateValueOn];
    } else {
        zoom_interpolation = kCGInterpolationNone;
        [sender setState: NSControlStateValueOff];
    }
}

/* Displays the console on the screen */
- (void)displayConsole:(id)sender
{
    with_bql(^{
        [console.view selectConsoleLocked:[sender tag]];
    });
}

/* Pause the guest */
- (void)pauseQEMU:(id)sender
{
    with_bql(^{
        qmp_stop(NULL);
    });
    [sender setEnabled: NO];
    [[[sender menu] itemWithTitle: @"Resume"] setEnabled: YES];
    [self displayPause];
}

/* Resume running the guest operating system */
- (void)resumeQEMU:(id) sender
{
    with_bql(^{
        qmp_cont(NULL);
    });
    [sender setEnabled: NO];
    [[[sender menu] itemWithTitle: @"Pause"] setEnabled: YES];
    [self removePause];
}

/* Displays the word pause on the screen */
- (void)displayPause
{
    /* Coordinates have to be calculated each time because the window can change its size */
    int xCoord, yCoord, width, height;
    xCoord = ([console.view frame].size.width - [pauseLabel frame].size.width)/2;
    yCoord = [console.view frame].size.height - [pauseLabel frame].size.height - ([pauseLabel frame].size.height * .5);
    width = [pauseLabel frame].size.width;
    height = [pauseLabel frame].size.height;
    [pauseLabel setFrame: NSMakeRect(xCoord, yCoord, width, height)];
    [console.view addSubview: pauseLabel];
}

/* Removes the word pause from the screen */
- (void)removePause
{
    [pauseLabel removeFromSuperview];
}

/* Restarts QEMU */
- (void)restartQEMU:(id)sender
{
    with_bql(^{
        qmp_system_reset(NULL);
    });
}

/* Powers down QEMU */
- (void)powerDownQEMU:(id)sender
{
    with_bql(^{
        qmp_system_powerdown(NULL);
    });
}

/* Ejects the media.
 * Uses sender's tag to figure out the device to eject.
 */
- (void)ejectDeviceMedia:(id)sender
{
    NSString * drive;
    drive = [sender representedObject];
    if(drive == nil) {
        NSBeep();
        QEMU_Alert(@"Failed to find drive to eject!");
        return;
    }

    __block Error *err = NULL;
    with_bql(^{
        qmp_eject([drive cStringUsingEncoding: NSASCIIStringEncoding],
                  NULL, false, false, &err);
    });
    handleAnyDeviceErrors(err);
}

/* Displays a dialog box asking the user to select an image file to load.
 * Uses sender's represented object value to figure out which drive to use.
 */
- (void)changeDeviceMedia:(id)sender
{
    /* Find the drive name */
    NSString * drive;
    drive = [sender representedObject];
    if(drive == nil) {
        NSBeep();
        QEMU_Alert(@"Could not find drive!");
        return;
    }

    /* Display the file open dialog */
    NSOpenPanel * openPanel;
    openPanel = [NSOpenPanel openPanel];
    [openPanel setCanChooseFiles: YES];
    [openPanel setAllowsMultipleSelection: NO];
    if([openPanel runModal] == NSModalResponseOK) {
        NSString * file = [[[openPanel URLs] objectAtIndex: 0] path];
        if(file == nil) {
            NSBeep();
            QEMU_Alert(@"Failed to convert URL to file path!");
            return;
        }

        __block Error *err = NULL;
        with_bql(^{
            qmp_blockdev_change_medium([drive cStringUsingEncoding:
                                                  NSASCIIStringEncoding],
                                       NULL,
                                       [file cStringUsingEncoding:
                                                 NSASCIIStringEncoding],
                                       "raw",
                                       true, false,
                                       false, 0,
                                       &err);
        });
        handleAnyDeviceErrors(err);
    }
}

/* Verifies if the user really wants to quit */
- (BOOL)verifyQuit
{
    NSAlert *alert = [NSAlert new];
    [alert autorelease];
    [alert setMessageText: @"Are you sure you want to quit QEMU?"];
    [alert addButtonWithTitle: @"Cancel"];
    [alert addButtonWithTitle: @"Quit"];
    if([alert runModal] == NSAlertSecondButtonReturn) {
        return YES;
    } else {
        return NO;
    }
}

/* The action method for the About menu item */
- (IBAction) do_about_menu_item: (id) sender
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    char *icon_path_c = get_relocated_path(CONFIG_QEMU_ICONDIR "/hicolor/512x512/apps/qemu.png");
    NSString *icon_path = [NSString stringWithUTF8String:icon_path_c];
    g_free(icon_path_c);
    NSImage *icon = [[NSImage alloc] initWithContentsOfFile:icon_path];
    NSString *version = @"QEMU emulator version " QEMU_FULL_VERSION;
    NSString *copyright = @QEMU_COPYRIGHT;
    NSDictionary *options;
    if (icon) {
        options = @{
            NSAboutPanelOptionApplicationIcon : icon,
            NSAboutPanelOptionApplicationVersion : version,
            @"Copyright" : copyright,
        };
        [icon release];
    } else {
        options = @{
            NSAboutPanelOptionApplicationVersion : version,
            @"Copyright" : copyright,
        };
    }
    [NSApp orderFrontStandardAboutPanelWithOptions:options];
    [pool release];
}

/* Used by the Speed menu items */
- (void)adjustSpeed:(id)sender
{
    int throttle_pct; /* throttle percentage */
    NSMenu *menu;

    menu = [sender menu];
    if (menu != nil)
    {
        /* Unselect the currently selected item */
        for (NSMenuItem *item in [menu itemArray]) {
            if (item.state == NSControlStateValueOn) {
                [item setState: NSControlStateValueOff];
                break;
            }
        }
    }

    // check the menu item
    [sender setState: NSControlStateValueOn];

    // get the throttle percentage
    throttle_pct = [sender tag];

    with_bql(^{
        cpu_throttle_set(throttle_pct);
    });
    COCOA_DEBUG("cpu throttling at %d%c\n", cpu_throttle_get_percentage(), '%');
}

@end

@interface QemuApplication : NSApplication
@end

@implementation QemuApplication
- (void)sendEvent:(NSEvent *)event
{
    QemuCocoaAppController *controller =
        (QemuCocoaAppController *)[NSApp delegate];
    /* Windowless events belong to AppKit, not the last focused guest. */
    NSWindow *window = [event window];
    QemuCocoaView *view = controller && window ?
        [controller viewForWindow:window] : nil;

    COCOA_DEBUG("QemuApplication: sendEvent\n");
    if (!view || ![view handleEvent:event]) {
        [super sendEvent: event];
    }
}
@end

/*
 * QEMU commands belong to the controller regardless of the key window.
 * Leave AppKit's own actions (Hide, Quit, Minimize, Services) untargeted.
 */
static void bind_controller_menu_actions(NSMenu *menu,
                                         QemuCocoaAppController *controller)
{
    for (NSMenuItem *item in [menu itemArray]) {
        SEL action = [item action];

        if (action && [controller respondsToSelector:action]) {
            [item setTarget:controller];
        }
    }
}

static void create_initial_menus(CocoaConsole *cocoa,
                                 QemuCocoaAppController *controller)
{
    // Add menus
    NSMenu      *menu;
    NSMenuItem  *menuItem;

    [NSApp setMainMenu:[[[NSMenu alloc] init] autorelease]];
    [NSApp setServicesMenu:[[[NSMenu alloc] initWithTitle:@"Services"] autorelease]];

    // Application menu
    menu = [[[NSMenu alloc] initWithTitle:@""] autorelease];
    [menu addItemWithTitle:@"About QEMU" action:@selector(do_about_menu_item:) keyEquivalent:@""]; // About QEMU
    [menu addItem:[NSMenuItem separatorItem]]; //Separator
    menuItem = [menu addItemWithTitle:@"Services" action:nil keyEquivalent:@""];
    [menuItem setSubmenu:[NSApp servicesMenu]];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItemWithTitle:@"Hide QEMU" action:@selector(hide:) keyEquivalent:@"h"]; //Hide QEMU
    menuItem = (NSMenuItem *)[menu addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"]; // Hide Others
    [menuItem setKeyEquivalentModifierMask:(NSEventModifierFlagOption|NSEventModifierFlagCommand)];
    [menu addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""]; // Show All
    [menu addItem:[NSMenuItem separatorItem]]; //Separator
    [menu addItemWithTitle:@"Quit QEMU" action:@selector(terminate:) keyEquivalent:@"q"];
    menuItem = [[[NSMenuItem alloc] initWithTitle:@"QEMU" action:nil keyEquivalent:@""] autorelease];
    [menuItem setSubmenu:menu];
    [[NSApp mainMenu] addItem:menuItem];
    /* AppKit uses the first main-menu item as the application menu. */

    // Machine menu
    menu = [[[NSMenu alloc] initWithTitle: @"Machine"] autorelease];
    [menu setAutoenablesItems: NO];
    [menu addItem: [[[NSMenuItem alloc] initWithTitle: @"Pause" action: @selector(pauseQEMU:) keyEquivalent: @""] autorelease]];
    menuItem = [[[NSMenuItem alloc] initWithTitle: @"Resume" action: @selector(resumeQEMU:) keyEquivalent: @""] autorelease];
    [menu addItem: menuItem];
    [menuItem setEnabled: NO];
    [menu addItem: [NSMenuItem separatorItem]];
    [menu addItem: [[[NSMenuItem alloc] initWithTitle: @"Reset" action: @selector(restartQEMU:) keyEquivalent: @""] autorelease]];
    [menu addItem: [[[NSMenuItem alloc] initWithTitle: @"Power Down" action: @selector(powerDownQEMU:) keyEquivalent: @""] autorelease]];
    menuItem = [[[NSMenuItem alloc] initWithTitle: @"Machine" action:nil keyEquivalent:@""] autorelease];
    [menuItem setSubmenu:menu];
    [[NSApp mainMenu] addItem:menuItem];

    // View menu
    menu = [[[NSMenu alloc] initWithTitle:@"View"] autorelease];
    [menu addItem: [[[NSMenuItem alloc] initWithTitle:@"Enter Fullscreen" action:@selector(doToggleFullScreen:) keyEquivalent:@"f"] autorelease]]; // Fullscreen
    menuItem = [[[NSMenuItem alloc] initWithTitle:@"Zoom To Fit" action:@selector(zoomToFit:) keyEquivalent:@""] autorelease];
    [menuItem setState: [[cocoa->view window] styleMask] & NSWindowStyleMaskResizable ? NSControlStateValueOn : NSControlStateValueOff];
    [menu addItem: menuItem];
    menuItem = [[[NSMenuItem alloc] initWithTitle:@"Zoom Interpolation" action:@selector(toggleZoomInterpolation:) keyEquivalent:@""] autorelease];
    [menuItem setState: zoom_interpolation == kCGInterpolationLow ? NSControlStateValueOn : NSControlStateValueOff];
    [menu addItem: menuItem];
    menuItem = [menu addItemWithTitle:@"Toggle Display Brightness"
                              action:@selector(toggleDisplayBrightness:)
                       keyEquivalent:@"b"];
    [menuItem setKeyEquivalentModifierMask:
        NSEventModifierFlagControl | NSEventModifierFlagOption];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItemWithTitle:@"POSTcard…" action:@selector(showPOSTcard:)
             keyEquivalent:@""];
    [menu addItemWithTitle:@"Modem Indicators…" action:@selector(showModemIndicators:)
             keyEquivalent:@""];
    menuItem = [[[NSMenuItem alloc] initWithTitle:@"View" action:nil keyEquivalent:@""] autorelease];
    [menuItem setSubmenu:menu];
    [[NSApp mainMenu] addItem:menuItem];

    // Speed menu
    menu = [[[NSMenu alloc] initWithTitle:@"Speed"] autorelease];

    // Add the rest of the Speed menu items
    int p, percentage, throttle_pct;
    for (p = 10; p >= 0; p--)
    {
        percentage = p * 10 > 1 ? p * 10 : 1; // prevent a 0% menu item
        menuItem = [[[NSMenuItem alloc]
                   initWithTitle: [NSString stringWithFormat: @"%d%%", percentage] action:@selector(adjustSpeed:) keyEquivalent:@""] autorelease];

        if (percentage == 100) {
            [menuItem setState: NSControlStateValueOn];
        }

        /* Calculate the throttle percentage */
        throttle_pct = -1 * percentage + 100;

        [menuItem setTag: throttle_pct];
        [menu addItem: menuItem];
    }
    menuItem = [[[NSMenuItem alloc] initWithTitle:@"Speed" action:nil keyEquivalent:@""] autorelease];
    [menuItem setSubmenu:menu];
    [[NSApp mainMenu] addItem:menuItem];

    // Window menu
    menu = [[[NSMenu alloc] initWithTitle:@"Window"] autorelease];
    [menu addItem: [[[NSMenuItem alloc] initWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"] autorelease]]; // Miniaturize
    menuItem = [[[NSMenuItem alloc] initWithTitle:@"Window" action:nil keyEquivalent:@""] autorelease];
    [menuItem setSubmenu:menu];
    [[NSApp mainMenu] addItem:menuItem];
    [NSApp setWindowsMenu:menu];

    // Help menu
    menu = [[[NSMenu alloc] initWithTitle:@"Help"] autorelease];
    [menu addItem: [[[NSMenuItem alloc] initWithTitle:@"QEMU Documentation" action:@selector(showQEMUDoc:) keyEquivalent:@"?"] autorelease]]; // QEMU Help
    menuItem = [[[NSMenuItem alloc] initWithTitle:@"Help" action:nil keyEquivalent:@""] autorelease];
    [menuItem setSubmenu:menu];
    [[NSApp mainMenu] addItem:menuItem];

    for (NSMenuItem *item in [[NSApp mainMenu] itemArray]) {
        bind_controller_menu_actions([item submenu], controller);
    }
}

/* Returns a name for a given console */
static NSString * getConsoleName(QemuConsole * console)
{
    g_autofree char *label = qemu_console_get_label(console);

    return [NSString stringWithUTF8String:label];
}

/* Add an entry to the View menu for each console */
static void add_console_menu_entries(QemuCocoaAppController *controller)
{
    NSMenu *menu;
    NSMenuItem *menuItem;
    int index = 0;

    menu = [[[NSApp mainMenu] itemWithTitle:@"View"] submenu];

    [menu addItem:[NSMenuItem separatorItem]];

    while (qemu_console_lookup_by_index(index) != NULL) {
        menuItem = [[[NSMenuItem alloc] initWithTitle: getConsoleName(qemu_console_lookup_by_index(index))
                                               action: @selector(displayConsole:) keyEquivalent: @""] autorelease];
        [menuItem setTarget:controller];
        [menuItem setTag: index];
        [menu addItem: menuItem];
        index++;
    }
}

/* Make menu items for all removable devices.
 * Each device is given an 'Eject' and 'Change' menu item.
 */
static void addRemovableDevicesMenuItems(QemuCocoaAppController *controller)
{
    NSMenu *menu;
    NSMenuItem *menuItem;
    BlockInfoList *currentDevice, *pointerToFree;
    NSString *deviceName;

    currentDevice = qmp_query_block(false, false, NULL);
    pointerToFree = currentDevice;

    menu = [[[NSApp mainMenu] itemWithTitle:@"Machine"] submenu];

    // Add a separator between related groups of menu items
    [menu addItem:[NSMenuItem separatorItem]];

    // Set the attributes to the "Removable Media" menu item
    NSString *titleString = @"Removable Media";
    NSMutableAttributedString *attString=[[NSMutableAttributedString alloc] initWithString:titleString];
    NSColor *newColor = [NSColor blackColor];
    NSFontManager *fontManager = [NSFontManager sharedFontManager];
    NSFont *font = [fontManager fontWithFamily:@"Helvetica"
                                          traits:NSBoldFontMask|NSItalicFontMask
                                          weight:0
                                            size:14];
    [attString addAttribute:NSFontAttributeName value:font range:NSMakeRange(0, [titleString length])];
    [attString addAttribute:NSForegroundColorAttributeName value:newColor range:NSMakeRange(0, [titleString length])];
    [attString addAttribute:NSUnderlineStyleAttributeName value:[NSNumber numberWithInt: 1] range:NSMakeRange(0, [titleString length])];

    // Add the "Removable Media" menu item
    menuItem = [NSMenuItem new];
    [menuItem setAttributedTitle: attString];
    [menuItem setEnabled: NO];
    [menu addItem: menuItem];

    /* Loop through all the block devices in the emulator */
    while (currentDevice) {
        deviceName = [[NSString stringWithFormat: @"%s", currentDevice->value->device] retain];

        if(currentDevice->value->removable) {
            menuItem = [[NSMenuItem alloc] initWithTitle: [NSString stringWithFormat: @"Change %s...", currentDevice->value->device]
                                                  action: @selector(changeDeviceMedia:)
                                           keyEquivalent: @""];
            [menu addItem: menuItem];
            [menuItem setTarget:controller];
            [menuItem setRepresentedObject: deviceName];
            [menuItem autorelease];

            menuItem = [[NSMenuItem alloc] initWithTitle: [NSString stringWithFormat: @"Eject %s", currentDevice->value->device]
                                                  action: @selector(ejectDeviceMedia:)
                                           keyEquivalent: @""];
            [menu addItem: menuItem];
            [menuItem setTarget:controller];
            [menuItem setRepresentedObject: deviceName];
            [menuItem autorelease];
        }
        currentDevice = currentDevice->next;
    }
    qapi_free_BlockInfoList(pointerToFree);
}

static void cocoa_mouse_mode_change_notify(Notifier *notifier, void *data)
{
    CocoaConsole *cocoa = container_of(notifier, CocoaConsole,
                                       mouse_mode_change_notifier);

    dispatch_async(dispatch_get_main_queue(), ^{
        [cocoa->view notifyMouseModeChange];
    });
}

@interface QemuCocoaPasteboardTypeOwner : NSObject<NSPasteboardTypeOwner>
@end

@implementation QemuCocoaPasteboardTypeOwner

- (void)pasteboard:(NSPasteboard *)sender provideDataForType:(NSPasteboardType)type
{
    if (type != NSPasteboardTypeString) {
        return;
    }

    with_bql(^{
        QemuClipboardInfo *info = qemu_clipboard_info_ref(cbinfo);
        qemu_event_reset(&cbevent);
        qemu_clipboard_request(info, QEMU_CLIPBOARD_TYPE_TEXT);

        while (info == cbinfo &&
               info->types[QEMU_CLIPBOARD_TYPE_TEXT].available &&
               info->types[QEMU_CLIPBOARD_TYPE_TEXT].data == NULL) {
            bql_unlock();
            qemu_event_wait(&cbevent);
            bql_lock();
        }

        if (info == cbinfo) {
            NSData *data = [[NSData alloc] initWithBytes:info->types[QEMU_CLIPBOARD_TYPE_TEXT].data
                                           length:info->types[QEMU_CLIPBOARD_TYPE_TEXT].size];
            [sender setData:data forType:NSPasteboardTypeString];
            [data release];
        }

        qemu_clipboard_info_unref(info);
    });
}

@end

static void cocoa_clipboard_notify(Notifier *notifier, void *data);
static void cocoa_clipboard_request(QemuClipboardInfo *info,
                                    QemuClipboardType type);

static QemuClipboardPeer cbpeer = {
    .name = "cocoa",
    .notifier = { .notify = cocoa_clipboard_notify },
    .request = cocoa_clipboard_request
};

static void cocoa_clipboard_update_info(QemuClipboardInfo *info)
{
    if (info->owner == &cbpeer || info->selection != QEMU_CLIPBOARD_SELECTION_CLIPBOARD) {
        return;
    }

    if (info != cbinfo) {
        NSAutoreleasePool * pool = [[NSAutoreleasePool alloc] init];
        qemu_clipboard_info_unref(cbinfo);
        cbinfo = qemu_clipboard_info_ref(info);
        cbchangecount = [[NSPasteboard generalPasteboard] declareTypes:@[NSPasteboardTypeString] owner:cbowner];
        [pool release];
    }

    qemu_event_set(&cbevent);
}

static void cocoa_clipboard_notify(Notifier *notifier, void *data)
{
    QemuClipboardNotify *notify = data;

    switch (notify->type) {
    case QEMU_CLIPBOARD_UPDATE_INFO:
        cocoa_clipboard_update_info(notify->info);
        return;
    case QEMU_CLIPBOARD_RESET_SERIAL:
        /* ignore */
        return;
    }
}

static void cocoa_clipboard_request(QemuClipboardInfo *info,
                                    QemuClipboardType type)
{
    NSAutoreleasePool *pool;
    NSData *text;

    switch (type) {
    case QEMU_CLIPBOARD_TYPE_TEXT:
        pool = [[NSAutoreleasePool alloc] init];
        text = [[NSPasteboard generalPasteboard] dataForType:NSPasteboardTypeString];
        if (text) {
            qemu_clipboard_set_data(&cbpeer, info, type,
                                    [text length], [text bytes], true);
        }
        [pool release];
        break;
    default:
        break;
    }
}

static int cocoa_main(void)
{
    COCOA_DEBUG("Main thread: entering OSX run loop\n");
    [NSApp run];
    COCOA_DEBUG("Main thread: left OSX run loop, which should never happen\n");

    abort();
}



#pragma mark qemu
static void cocoa_update(DisplayChangeListener *dcl,
                         int x, int y, int w, int h)
{
    CocoaConsole *cocoa = container_of(dcl, CocoaConsole, dcl);
    QemuCocoaView *view = cocoa->view;

    if (w <= 0 || h <= 0) {
        return;
    }

    COCOA_DEBUG("qemu_cocoa: cocoa_update\n");

    if ([view queueDisplayRect:NSMakeRect(x, y, w, h)]) {
        dispatch_async(dispatch_get_main_queue(), ^{
            [view flushDisplayRects];
        });
    }
}

static void cocoa_switch(DisplayChangeListener *dcl,
                         DisplaySurface *surface)
{
    CocoaConsole *cocoa = container_of(dcl, CocoaConsole, dcl);
    QemuCocoaView *view = cocoa->view;
    pixman_image_t *image = surface->image;
    id native_texture = (id)qemu_displaysurface_get_native_handle(
        surface, DISPLAY_SURFACE_NATIVE_METAL_TEXTURE);
    uint32_t width = surface_width(surface);
    uint32_t height = surface_height(surface);

    COCOA_DEBUG("qemu_cocoa: cocoa_switch\n");

    /*
     * The DisplaySurface will be freed as soon as this callback returns.
     * Retain both backing forms across the asynchronous main-queue switch.
     */
    pixman_image_ref(image);
    [native_texture retain];

    dispatch_async(dispatch_get_main_queue(), ^{
        /*
         * A mode switch can resize the NSView. Drop the old native source
         * before switchSurface() changes the geometry so an AppKit redraw can
         * never pair new dimensions with the previous mode's Metal texture.
         */
        qemu_cocoa_metal_clear_texture(view);
        [view switchSurface:image];
        if (native_texture &&
            qemu_cocoa_metal_can_use_texture(view, native_texture,
                                             width, height)) {
            qemu_cocoa_metal_set_texture(view, native_texture, width, height);
        }
        [native_texture release];
    });
}

static void cocoa_refresh(DisplayChangeListener *dcl)
{
    NSAutoreleasePool * pool = [[NSAutoreleasePool alloc] init];

    COCOA_DEBUG("qemu_cocoa: cocoa_refresh\n");
    qemu_console_hw_update(dcl->con);

    /* Shared clipboard polling belongs to one listener, not every monitor.
     * This avoids multiplied AppKit work on multi-head guests. */
    CocoaConsole *cocoa = container_of(dcl, CocoaConsole, dcl);
    if (cocoa->is_primary) {
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        NSInteger changeCount = [pasteboard changeCount];

        if (cbchangecount != changeCount) {
            qemu_clipboard_info_unref(cbinfo);
            cbinfo = qemu_clipboard_info_new(&cbpeer,
                                             QEMU_CLIPBOARD_SELECTION_CLIPBOARD);
            if ([pasteboard availableTypeFromArray:@[NSPasteboardTypeString]]) {
                cbinfo->types[QEMU_CLIPBOARD_TYPE_TEXT].available = true;
            }
            qemu_clipboard_update(cbinfo);
            /*
             * Record the generation we observed, not a later one. A host
             * clipboard change during this query must be seen next refresh.
             */
            cbchangecount = changeCount;
            qemu_event_set(&cbevent);
        }
    }

    [pool release];
}

static void cocoa_mouse_set(DisplayChangeListener *dcl, int x, int y, bool on)
{
    CocoaConsole *cocoa = container_of(dcl, CocoaConsole, dcl);
    QemuCocoaView *view = cocoa->view;

    dispatch_async(dispatch_get_main_queue(), ^{
        [view setMouseX:x y:y on:on];
    });
}

static void cocoa_cursor_define(DisplayChangeListener *dcl, QEMUCursor *cursor)
{
    CocoaConsole *cocoa = container_of(dcl, CocoaConsole, dcl);
    QemuCocoaView *view = cocoa->view;

    dispatch_async(dispatch_get_main_queue(), ^{
        BQL_LOCK_GUARD();
        [view setCursor:qemu_console_get_cursor(cocoa->con)];
    });
}

static void cocoa_display_init(DisplayState *ds, DisplayOptions *opts)
{
    NSAutoreleasePool * pool = [[NSAutoreleasePool alloc] init];
    CocoaConsole *cocoa;

    COCOA_DEBUG("qemu_cocoa: cocoa_display_init\n");
    qatomic_set(&cocoa_drive_activity_enabled, true);
    cocoa_modem_indicators_set_enabled(true);
    cocoa_postcard_set_enabled(true);

    if (!opts->u.cocoa.has_background_run || opts->u.cocoa.background_run) {
        cocoa_background_init();
    }

    // Pull this console process up to being a fully-fledged graphical
    // app with a menubar and Dock icon
    ProcessSerialNumber psn = { 0, kCurrentProcess };
    TransformProcessType(&psn, kProcessTransformToForegroundApplication);

    [QemuApplication sharedApplication];

    // Create an Application controller
    QemuCocoaAppController *controller = [[QemuCocoaAppController alloc] init];
    [NSApp setDelegate:controller];
    cocoa = [controller console];

    /* if fullscreen mode is to be used */
    if (opts->has_full_screen && opts->full_screen) {
        [[cocoa->view window] toggleFullScreen: nil];
    }
    if (opts->u.cocoa.has_full_grab && opts->u.cocoa.full_grab) {
        [controller setFullGrab: nil];
    }

    if (opts->has_show_cursor && opts->show_cursor) {
        cursor_hide = 0;
    }
    if (opts->u.cocoa.has_swap_opt_cmd) {
        swap_opt_cmd = opts->u.cocoa.swap_opt_cmd;
    }

    if (opts->u.cocoa.has_left_command_key && !opts->u.cocoa.left_command_key) {
        left_command_key_enabled = 0;
    }

    if (opts->u.cocoa.has_zoom_to_fit && opts->u.cocoa.zoom_to_fit) {
        [cocoa->view window].styleMask |= NSWindowStyleMaskResizable;
    }

    if (opts->u.cocoa.has_zoom_interpolation && opts->u.cocoa.zoom_interpolation) {
        zoom_interpolation = kCGInterpolationLow;
    }

    create_initial_menus(cocoa, controller);
    /*
     * Create the menu entries which depend on QEMU state (for consoles
     * and removable devices). These make calls back into QEMU functions,
     * which is OK because at this point we know that the second thread
     * holds the BQL and is synchronously waiting for us to
     * finish.
     */
    add_console_menu_entries(controller);
    addRemovableDevicesMenuItems(controller);

    cocoa->con = qemu_console_lookup_default();
    cocoa->is_primary = true;
    qemu_console_register_listener(cocoa->con, &cocoa->dcl, &dcl_ops);
    cocoa->kbd = qkbd_state_init(cocoa->dcl.con);
    cocoa->mouse_mode_change_notifier.notify = cocoa_mouse_mode_change_notify;
    qemu_add_mouse_mode_change_notifier(&cocoa->mouse_mode_change_notifier);
    [cocoa->view notifyMouseModeChange];
    [cocoa->view updateUIInfo];
    [controller createAdditionalConsoleWindows];

    qemu_event_init(&cbevent, false);
    cbowner = [[QemuCocoaPasteboardTypeOwner alloc] init];
    qemu_clipboard_peer_register(&cbpeer);

    [pool release];

    /*
     * The Cocoa UI will run the NSApplication runloop on the main thread
     * rather than the default Core Foundation one.
     */
    qemu_main = cocoa_main;
}

static void cocoa_display_cleanup(void)
{
    cocoa_background_cleanup();
    /* The AppKit timer stops itself on its next main-runloop invocation. */
    qatomic_set(&cocoa_drive_activity_enabled, false);
    cocoa_modem_indicators_set_enabled(false);
    cocoa_postcard_set_enabled(false);
    QemuCocoaAppController *controller =
        (QemuCocoaAppController *)[NSApp delegate];
    CocoaConsole *cocoa = controller ? [controller console] : NULL;

    if (!cocoa || !cocoa->kbd) {
        return;
    }

    qemu_console_unregister_listener(&cocoa->dcl);
    g_clear_pointer(&cocoa->kbd, qkbd_state_free);
    cocoa->con = NULL;
    qemu_remove_mouse_mode_change_notifier(
        &cocoa->mouse_mode_change_notifier);
    GPtrArray *extras = [controller extraConsoles];
    for (guint i = 0; i < extras->len; i++) {
        CocoaConsole *extra = g_ptr_array_index(extras, i);
        qemu_console_unregister_listener(&extra->dcl);
        g_clear_pointer(&extra->kbd, qkbd_state_free);
        extra->con = NULL;
        qemu_remove_mouse_mode_change_notifier(
            &extra->mouse_mode_change_notifier);
    }

    qemu_clipboard_peer_unregister(&cbpeer);
    g_clear_pointer(&cbinfo, qemu_clipboard_info_unref);
    qemu_event_destroy(&cbevent);
    [cbowner release];
    cbowner = nil;
}

static QemuDisplay qemu_display_cocoa = {
    .type       = DISPLAY_TYPE_COCOA,
    .init       = cocoa_display_init,
    .cleanup    = cocoa_display_cleanup,
};

static void register_cocoa(void)
{
    qemu_display_register(&qemu_display_cocoa);
}

type_init(register_cocoa);