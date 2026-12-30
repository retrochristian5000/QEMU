/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/atomic.h"
#include "ui/postcode.h"
#include "ui/cocoa-postcard.h"

#import <Cocoa/Cocoa.h>

static bool postcard_enabled;

@interface QemuPOSTcardPanel : NSObject <NSWindowDelegate> {
    NSPanel *panel;
    NSTextField *codeLabel;
    NSTextField *previousLabel;
    NSTimer *timer;
    uint32_t lastSnapshot;
}
- (void)show;
- (void)refresh:(NSTimer *)sender;
- (void)stop;
@end

@implementation QemuPOSTcardPanel

- (id)init
{
    self = [super init];
    if (!self) {
        return nil;
    }

    panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 240, 150)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                  NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    [panel setTitle:@"POSTcard — Port 80h I/O"];
    [panel setReleasedWhenClosed:NO];
    [panel setHidesOnDeactivate:NO];
    [panel setDelegate:self];

    codeLabel = [[NSTextField alloc] initWithFrame:NSMakeRect(8, 54, 224, 86)];
    [codeLabel setEditable:NO];
    [codeLabel setSelectable:NO];
    [codeLabel setBordered:NO];
    [codeLabel setDrawsBackground:NO];
    [codeLabel setAlignment:NSTextAlignmentCenter];
    [codeLabel setFont:[NSFont monospacedDigitSystemFontOfSize:64
                                                      weight:NSFontWeightBold]];
    [codeLabel setTextColor:[NSColor systemRedColor]];
    [[panel contentView] addSubview:codeLabel];

    previousLabel = [[NSTextField alloc]
        initWithFrame:NSMakeRect(8, 12, 224, 36)];
    [previousLabel setEditable:NO];
    [previousLabel setSelectable:NO];
    [previousLabel setBordered:NO];
    [previousLabel setDrawsBackground:NO];
    [previousLabel setAlignment:NSTextAlignmentCenter];
    [[panel contentView] addSubview:previousLabel];
    lastSnapshot = UINT32_MAX;

    NSScreen *screen = [NSScreen mainScreen];
    if (screen) {
        NSRect visible = [screen visibleFrame];
        [panel setFrameTopLeftPoint:NSMakePoint(NSMaxX(visible) - 260,
                                                NSMaxY(visible) - 24)];
    }
    return self;
}

- (void)refresh:(NSTimer *)sender
{
    (void)sender;
    if (!qatomic_read(&postcard_enabled)) {
        [self stop];
        [panel orderOut:nil];
        return;
    }

    uint32_t state = qemu_postcode_snapshot();
    if (state == lastSnapshot) {
        return;
    }
    lastSnapshot = state;
    if (!(state & POSTCODE_VALID)) {
        [codeLabel setStringValue:@"--"];
        [previousLabel setStringValue:@"Waiting for port 80h write"];
        return;
    }
    [codeLabel setStringValue:[NSString stringWithFormat:@"%02X",
                                (unsigned int)(state & 0xff)]];
    if (state & POSTCODE_PREVIOUS_VALID) {
        [previousLabel setStringValue:[NSString stringWithFormat:
            @"Previous: %02X  •  Port 80h", (unsigned int)((state >> 8) & 0xff)]];
    } else {
        [previousLabel setStringValue:@"First captured write"];
    }
}

- (void)show
{
    [self refresh:nil];
    if (!timer) {
        timer = [[NSTimer timerWithTimeInterval:0.1 target:self
            selector:@selector(refresh:) userInfo:nil repeats:YES] retain];
        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
    }
    [panel orderFront:nil];
}

- (void)stop
{
    [timer invalidate];
    [timer release];
    timer = nil;
}

- (void)windowWillClose:(NSNotification *)notification
{
    (void)notification;
    [self stop];
}

- (void)dealloc
{
    [self stop];
    [panel setDelegate:nil];
    [codeLabel release];
    [previousLabel release];
    [panel release];
    [super dealloc];
}
@end

void cocoa_postcard_set_enabled(bool enabled)
{
    qatomic_set(&postcard_enabled, enabled);
}

void cocoa_postcard_show(void)
{
    static QemuPOSTcardPanel *inspector;

    if (!qatomic_read(&postcard_enabled) ||
        !(qemu_postcode_snapshot() & POSTCODE_AVAILABLE)) {
        return;
    }
    if (!inspector) {
        inspector = [[QemuPOSTcardPanel alloc] init];
    }
    [inspector show];
}
