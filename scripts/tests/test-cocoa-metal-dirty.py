#!/usr/bin/env python3
import pathlib
import shutil
import subprocess
import tempfile
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
HEADER = ROOT / 'ui' / 'cocoa-metal-dirty.h'
SOURCE = ROOT / 'ui' / 'cocoa-metal.m'
COCOA_SOURCE = ROOT / 'ui' / 'cocoa.m'


class CocoaMetalDirtyRectTests(unittest.TestCase):
    def test_dirty_rect_conversion_and_clipping(self):
        self.assertTrue(HEADER.is_file(), 'dirty-rectangle helper is missing')
        cc = shutil.which('cc') or shutil.which('clang') or shutil.which('gcc')
        self.assertIsNotNone(cc, 'a C compiler is required for this test')
        program = r'''
#include <assert.h>
#include "ui/cocoa-metal-dirty.h"

int main(void)
{
    QEMUCocoaMetalDirtyRect r;

    assert(qemu_cocoa_metal_dirty_rect(640, 480, 10, 20, 110, 70, &r));
    assert(r.x == 10 && r.y == 410 && r.width == 100 && r.height == 50);

    assert(qemu_cocoa_metal_dirty_rect(640, 480, -5, -10, 50, 20, &r));
    assert(r.x == 0 && r.y == 460 && r.width == 50 && r.height == 20);

    assert(qemu_cocoa_metal_dirty_rect(640, 480, 0, 460, 640, 480, &r));
    assert(r.x == 0 && r.y == 0 && r.width == 640 && r.height == 20);

    assert(!qemu_cocoa_metal_dirty_rect(640, 480, 700, 10, 720, 20, &r));
    assert(!qemu_cocoa_metal_dirty_rect(640, 480, 20, 20, 20, 30, &r));
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='cocoa-metal-dirty-') as td:
            td = pathlib.Path(td)
            source = td / 'test.c'
            binary = td / 'test'
            source.write_text(program, encoding='utf-8')
            subprocess.run(
                [cc, '-std=c11', '-Wall', '-Wextra', '-Werror',
                 '-I', str(ROOT), str(source), '-o', str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_tsan_upload_reads_only_pixel_bytes(self):
        cc = shutil.which('cc') or shutil.which('clang') or shutil.which('gcc')
        self.assertIsNotNone(cc)
        program = r'''
#include <assert.h>
#define QEMU_SANITIZE_THREAD 1
#include "ui/cocoa-metal-tsan.h"

static uint8_t pixels[48];
static size_t calls, offsets[3], lengths[3];

void __tsan_read_range(void *addr, unsigned long size)
{
    assert(calls < 3);
    offsets[calls] = (uint8_t *)addr - pixels;
    lengths[calls++] = size;
}

int main(void)
{
    qemu_cocoa_metal_tsan_read_rows(pixels + 4, 8, 16, 3);
    assert(calls == 3);
    for (size_t i = 0; i < 3; i++) {
        assert(offsets[i] == 4 + i * 16 && lengths[i] == 8);
    }
    calls = 0;
    qemu_cocoa_metal_tsan_read_rows(pixels, 16, 16, 3);
    assert(calls == 1 && offsets[0] == 0 && lengths[0] == 48);
    calls = 0;
    qemu_cocoa_metal_tsan_read_rows(pixels, 0, 16, 3);
    qemu_cocoa_metal_tsan_read_rows(pixels, 8, 16, 0);
    assert(calls == 0);
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='cocoa-metal-tsan-') as td:
            td = pathlib.Path(td)
            source = td / 'test.c'
            binary = td / 'test'
            source.write_text(program, encoding='utf-8')
            subprocess.run(
                [cc, '-std=c11', '-Wall', '-Wextra', '-Werror',
                 '-I', str(ROOT), str(source), '-o', str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)
        text = SOURCE.read_text(encoding='utf-8')
        upload = text.index('qemu_cocoa_metal_tsan_read_rows(bytes,')
        copy = text.index('[metalTexture replaceRegion:region')
        self.assertLess(upload, copy)

    def test_occluded_metal_window_skips_drawable_wait(self):
        text = SOURCE.read_text(encoding='utf-8')
        # Match the implementation, not the method declaration in @interface.
        draw_start = text.index(
            '- (bool)drawView:(NSView *)view dirtyRect:(NSRect)dirtyRect\n{')
        draw_end = text.index('\n@end', draw_start)
        draw = text[draw_start:draw_end]

        # AppKit drawing must not wait on the CAMetalLayer drawable pool
        # for a window whose content cannot be seen.
        occlusion = draw.index('[window occlusionState]')
        upload = draw.index('[self uploadImage:image stride:stride dirty:full]')
        acquire = draw.index('nextDrawable];')
        self.assertLess(occlusion, upload)
        self.assertLess(occlusion, acquire)
        self.assertIn('NSWindowOcclusionStateVisible', draw[:upload])
        self.assertIn('return true;', draw[occlusion:upload])

    def test_cocoa_redraws_when_occluded_window_becomes_visible(self):
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        self.assertIn('NSWindowDidChangeOcclusionStateNotification', text)
        self.assertIn('@selector(windowOcclusionStateChanged:)', text)
        start = text.index('- (void) windowOcclusionStateChanged:')
        end = text.index('\n- (void) viewDidChangeBackingProperties', start)
        body = text[start:end]
        self.assertIn('NSWindowOcclusionStateVisible', body)
        self.assertIn('[self setNeedsDisplay:YES];', body)
        self.assertIn('removeObserver:self', text)

    def test_metal_draw_releases_autoreleased_drawable_per_frame(self):
        text = SOURCE.read_text(encoding='utf-8')
        start = text.index('static void cocoa_metal_draw(')
        end = text.index('\n@interface QEMUCocoaMetalInstaller', start)
        body = text[start:end]
        self.assertIn('@autoreleasepool {', body)
        self.assertIn('[state drawView:self dirtyRect:rect]', body)
        self.assertIn('cocoa_draw_imp(self, selector, rect);', body)
        self.assertLess(body.index('@autoreleasepool {'),
                        body.index('[state drawView:self dirtyRect:rect]'))
        self.assertLess(body.index('cocoa_draw_imp(self, selector, rect);'),
                        body.rindex('}'))

    def test_transient_metal_drawable_exhaustion_keeps_last_frame(self):
        text = SOURCE.read_text(encoding='utf-8')
        self.assertIn('BOOL hasPresentedFrame;', text)
        start = text.index('    drawable = [(id<QEMUMetalLayerRuntime>)')
        end = text.index('    drawableTexture = [drawable texture];', start)
        body = text[start:end]
        self.assertIn('hasPresentedFrame && ![metalLayer isHidden]', body)
        self.assertLess(body.index('return true;'),
                        body.index('[metalLayer setHidden:YES]'))
        self.assertIn('hasPresentedFrame = YES;', text)
        handler = text.index('[commandBuffer addCompletedHandler:')
        completed = text.index('hasPresentedFrame = YES;', handler)
        commit = text.index('[commandBuffer commit];', handler)
        # Register the completion handler before committing the command.
        # Its body runs later, not in source order on the caller thread.
        self.assertLess(handler, completed)
        self.assertLess(completed, commit)

    def test_inflight_metal_damage_preserves_upload_texture(self):
        text = SOURCE.read_text(encoding='utf-8')
        start = text.index('    if (frameInFlight) {')
        end = text.index('    if (nativeTexture) {', start)
        deferred = text[start:end]
        self.assertIn('getRectsBeingDrawn:&rectList count:&rectCount', deferred)
        self.assertIn('[self deferDirtyRect:rectList[i]];', deferred)
        self.assertIn('[self deferDirtyRect:dirtyRect];', deferred)
        self.assertIn('redrawDeferred = YES;', deferred)
        self.assertIn('presentationPending = YES;', deferred)
        self.assertNotIn('textureImage = NULL;', deferred)
        self.assertNotIn('uploadImage:', deferred)
        self.assertIn('return true;', deferred)

        start = text.index('            if (redrawDeferred) {')
        end = text.index('    [commandBuffer commit];', start)
        completion = text[start:end]
        self.assertIn('NSUInteger count = deferredDirtyCount;', completion)
        self.assertIn('redrawDeferred = NO;', completion)
        self.assertIn('deferredDirtyCount = 0;', completion)
        self.assertIn('!succeeded || (!nativeTexture && !textureImage)',
                      completion)
        self.assertIn('!count)', completion)
        self.assertIn('[view setNeedsDisplay:YES];', completion)
        self.assertIn('[view setNeedsDisplayInRect:deferredDirtyRects[i]];', completion)
        self.assertLess(completion.index('redrawDeferred = NO;'),
                        completion.index('[view setNeedsDisplayInRect:deferredDirtyRects[i]];'))

    def test_deferred_damage_is_bounded_and_keeps_disjoint_rectangles(self):
        text = SOURCE.read_text(encoding='utf-8')
        self.assertIn('NSRect deferredDirtyRects[8];', text)
        start = text.index('- (void)deferDirtyRect:(NSRect)rect\n{')
        end = text.index('- (bool)drawView:', start)
        body = text[start:end]
        self.assertIn('NSIntersectsRect(old, rect)', body)
        self.assertIn('deferredDirtyRects[--deferredDirtyCount]', body)
        self.assertIn('deferredDirtyCount < ARRAY_SIZE(deferredDirtyRects)', body)
        self.assertIn('deferredDirtyRects[deferredDirtyCount++] = rect;', body)
        self.assertIn('NSUnionRect(deferredDirtyRects[0], rect)', body)

    def test_old_frame_completion_cannot_validate_new_surface(self):
        text = SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void)clearNativeTexture\n{')
        end = text.index('- (pixman_image_t *)pixmanImageForView:', start)
        reset = text[start:end]
        self.assertIn('surfaceGeneration++;', reset)
        self.assertIn('hasPresentedFrame = NO;', reset)
        self.assertIn('deferredDirtyCount = 0;', reset)
        self.assertNotIn('frameInFlight = NO;', reset)
        submit = text.index('uint64_t submittedGeneration = surfaceGeneration;')
        complete = text.index('if (submittedGeneration != surfaceGeneration)', submit)
        success = text.index('hasPresentedFrame = YES;', complete)
        self.assertIn('frameInFlight = NO;', text[submit:complete])
        self.assertIn('[view setNeedsDisplay:YES];', text[complete:success])
        self.assertIn('return;', text[complete:success])

    def test_cocoa_surface_switch_discards_old_dirty_rectangles(self):
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void) switchSurface:(pixman_image_t *)image\n{')
        end = text.index('\n- (void) setFullGrab:', start)
        body = text[start:end]
        self.assertIn('@synchronized(self) {\n        pendingDisplayCount = 0;\n    }',
                      body)
        self.assertLess(body.index('pendingDisplayCount = 0;'),
                        body.index('[self setNeedsDisplay:YES];'))
        self.assertNotIn('displayFlushScheduled = NO;', body)


    def test_native_scanout_reclaims_upload_after_gpu_completion(self):
        text = SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void)discardUploadTextureIfNative\n{')
        end = text.index('\n- (void)setNativeTexture:', start)
        method = text[start:end]
        self.assertIn('if (!nativeTexture || frameInFlight)', method)
        self.assertLess(method.index('if (!nativeTexture || frameInFlight)'),
                        method.index('[metalTexture release];'))
        start = end
        end = text.index('\n- (void)clearNativeTexture\n{', start)
        switch = text[start:end]
        self.assertLess(switch.index('nativeTexture = texture;'),
                        switch.index('[self discardUploadTextureIfNative];'))
        completion = text.index('frameInFlight = NO;', end)
        release = text.index('[self discardUploadTextureIfNative];', completion)
        generation = text.index('if (submittedGeneration != surfaceGeneration)',
                                completion)
        self.assertLess(completion, release)
        self.assertLess(release, generation)

    @unittest.skipUnless(sys.platform == 'darwin', 'requires Objective-C runtime')
    def test_native_upload_texture_lifetime(self):
        text = SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void)discardUploadTextureIfNative\n{')
        end = text.index('\n- (void)setNativeTexture:', start)
        method = text[start:end]
        program = r'''
#import <Foundation/Foundation.h>
#include <assert.h>

static unsigned destroyed;

@interface UploadTexture : NSObject
@end
@implementation UploadTexture
- (void)dealloc
{
    destroyed++;
    [super dealloc];
}
@end

@interface TextureState : NSObject {
@public
    id nativeTexture;
    id metalTexture;
    BOOL frameInFlight;
    void *textureImage;
    int textureWidth;
    int textureHeight;
}
- (void)discardUploadTextureIfNative;
@end
@implementation TextureState
''' + method + r'''
@end

static void allocate_upload(TextureState *state)
{
    state->metalTexture = [[UploadTexture alloc] init];
    state->textureImage = state;
    state->textureWidth = 640;
    state->textureHeight = 480;
}

int main(void)
{
    @autoreleasepool {
        TextureState *state = [[TextureState alloc] init];
        id native = [[NSObject alloc] init];
        allocate_upload(state);
        [state discardUploadTextureIfNative];
        assert(destroyed == 0 && state->metalTexture);

        state->nativeTexture = native;
        state->frameInFlight = YES;
        [state discardUploadTextureIfNative];
        assert(destroyed == 0 && state->metalTexture);

        state->frameInFlight = NO;
        [state discardUploadTextureIfNative];
        assert(destroyed == 1 && !state->metalTexture);
        assert(!state->textureImage && !state->textureWidth &&
               !state->textureHeight);
        [state discardUploadTextureIfNative];
        assert(destroyed == 1);

        /* Native scanout ended before completion: preserve the cache. */
        allocate_upload(state);
        state->frameInFlight = YES;
        [state discardUploadTextureIfNative];
        state->nativeTexture = nil;
        state->frameInFlight = NO;
        [state discardUploadTextureIfNative];
        assert(destroyed == 1 && state->metalTexture);

        /* Idle native transition releases the now-unused texture. */
        state->nativeTexture = native;
        [state discardUploadTextureIfNative];
        assert(destroyed == 2 && !state->metalTexture);
        [native release];
        [state release];
    }
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='cocoa-metal-lifetime-') as td:
            td = pathlib.Path(td)
            source = td / 'test.m'
            binary = td / 'test'
            source.write_text(program, encoding='utf-8')
            subprocess.run(
                ['clang', '-fno-objc-arc', '-Wall', '-Wextra', '-Werror',
                 str(source), '-framework', 'Foundation', '-o', str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_metal_renderer_uses_dirty_rectangles(self):
        text = SOURCE.read_text(encoding='utf-8')
        self.assertIn('#include "ui/cocoa-metal-dirty.h"', text)
        self.assertIn('getRectsBeingDrawn', text)
        self.assertIn('textureImage != image', text)
        self.assertIn('qemu_cocoa_metal_dirty_rect', text)

    def test_arm64e_runtime_dispatch_is_typed(self):
        text = SOURCE.read_text(encoding='utf-8')
        self.assertNotIn('objc_msgSend', text)
        self.assertNotIn('#import <objc/message.h>', text)
        self.assertIn('@protocol QEMUMetalLayerRuntime', text)
        self.assertIn('@protocol QEMUMetalBlitEncoderRuntime', text)
        self.assertIn('CocoaConsole *console', text)
        self.assertIn('(QEMUMetalCreateSystemDefaultDevice)dlsym', text)
        self.assertNotIn('ptrauth_strip', text)
        self.assertNotIn('ptrauth_sign_unauthenticated', text)

    def test_refresh_rate_reapplied_after_application_launch(self):
        # updateUIInfo() is suppressed before AppKit finishes launching. If the
        # launch callback does not retry it, the listener keeps QEMU's 30 ms
        # default refresh interval, imposing an unintended ~33.3 fps ceiling.
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void)applicationDidFinishLaunching:')
        end = text.index('\n}\n', start)
        body = text[start:end]

        allow = body.index('allow_events = true;')
        refresh = body.index('[console.view updateUIInfo];')
        self.assertLess(allow, refresh)


    def test_multihead_selection_keeps_one_window_per_graphic_console(self):
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void) selectConsoleLocked:(unsigned int)index')
        end = text.index('\n- (void) hideCursor', start)
        body = text[start:end]

        # View-menu and Ctrl+Alt+1..9 selection must focus existing graphic
        # windows before any listener is detached or rebound.
        focus = body.index('view->console->con == con')
        rebind = body.index('qemu_console_unregister_listener(&console->dcl)')
        self.assertLess(focus, rebind)
        self.assertIn('[window makeKeyAndOrderFront:self];', body[:rebind])
        self.assertIn('if (!console->is_primary)', body[:rebind])
        self.assertIn('view->console->is_primary', body[:rebind])
        self.assertIn('[view selectConsoleLocked:index];', body[:rebind])

        # An extra guest head must be represented by an independent listener
        # and view, not by stealing the primary window's console.
        self.assertIn('qemu_console_register_listener(guest, &extra->dcl,',
                      text)
        self.assertIn('qkbd_state_init(extra->dcl.con)', text)

    def test_extra_windows_stay_within_physical_monitor_bounds(self):
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void)createAdditionalConsoleWindows\n{')
        end = text.index('\n- (void)showConsoleWindow:', start)
        body = text[start:end]

        self.assertIn('NSArray *screens = [NSScreen screens];', body)
        self.assertIn('(1 + extraConsoles->len) % screenCount', body)
        self.assertIn('NSMinX(visible) + MIN(roomX, MAX(0,', body)
        self.assertIn('NSMinY(visible) + MIN(roomY, MAX(0,', body)

        # Screen rectangles can begin at negative desktop coordinates.
        # For a window fitting on the physical screen, both axes must stay
        # inside visibleFrame, including when the cascade exceeds room.
        for left, bottom, width, height, w, h, cascade in (
            (-1920, 0, 1920, 1080, 640, 480, 24),
            (0, -900, 1440, 900, 640, 480, 120),
            (0, 0, 800, 600, 640, 480, 250),
            (-1024, -768, 1024, 768, 800, 600, 300),
        ):
            room_x, room_y = max(0, width - w), max(0, height - h)
            x = left + min(room_x, max(0, room_x / 2 + cascade))
            y = bottom + min(room_y, max(0, room_y / 2 - cascade))
            self.assertGreaterEqual(x, left)
            self.assertLessEqual(x + w, left + width)
            self.assertGreaterEqual(y, bottom)
            self.assertLessEqual(y + h, bottom + height)


    def test_metal_default_device_balances_non_arc_ownership(self):
        text = SOURCE.read_text(encoding='utf-8')
        start = text.index('    device = metal_create_default_device();')
        end = text.index('    metalQueue = [metalDevice newCommandQueue];', start)
        setup = text[start:end]

        # The Metal Create function returns a +1 reference. Keep that
        # single ownership until -dealloc, rather than retaining twice.
        self.assertIn('metalDevice = device;', setup)
        self.assertNotIn('[device retain]', setup)
        self.assertIn('[metalDevice release];', text)

    def test_metal_layer_matches_srgb_and_validates_drawable(self):
        text = SOURCE.read_text(encoding='utf-8')
        self.assertIn('CGColorSpaceCreateWithName(kCGColorSpaceSRGB)', text)
        self.assertIn('[layer setColorspace:colorspace];', text)
        self.assertIn('[metalLayer setContentsScale:backing.width];', text)
        self.assertIn('CGSizeEqualToSize(', text)
        self.assertIn('[drawableTexture width] != (NSUInteger)width', text)
        self.assertIn('[drawableTexture height] != (NSUInteger)height', text)
        self.assertIn('[drawableTexture pixelFormat] !=', text)
        self.assertLess(text.index('[drawableTexture width] != (NSUInteger)width'),
                        text.index('[commandBuffer presentDrawable:drawable];'))

    def test_appkit_window_removal_and_retina_repaint(self):
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void) viewDidMoveToWindow\n{')
        end = text.index('\n- (void) selectConsoleLocked:', start)
        body = text[start:end]
        self.assertIn('[super viewDidMoveToWindow];', body)
        self.assertIn('window = [self window];', body)
        self.assertIn('if (window)', body)
        self.assertIn('[self setNeedsDisplay:YES];', body)
        self.assertIn('- (void) viewDidChangeBackingProperties', body)
        self.assertIn('[super viewDidChangeBackingProperties];', body)


    def test_guest_mode_resize_preserves_window_position(self):
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void) resizeWindow\n{')
        end = text.index('\n- (void) updateBounds', start)
        resize = text[start:end]

        # Guest video-mode changes must not recenter a window that the user
        # moved to another screen (including negative monitor coordinates).
        self.assertNotIn('[[self window] center];', resize)
        self.assertIn('setContentAspectRatio:', resize)
        self.assertIn('setContentSize:NSMakeSize(width, height)', resize)
        self.assertIn('fixAspectRatio:[self screenSafeAreaSize]', resize)
        self.assertIn('fixAspectRatio:[self frame].size', resize)

        # Initial placement remains a one-off controller responsibility.
        controller = text.index('@implementation QemuCocoaAppController')
        init = text.index('- (id) init\n{', controller)
        initial_window = text[init:text.index('/* Native titlebar indicators', init)]
        self.assertIn('[window center];', initial_window)

    def test_backing_scale_move_refreshes_guest_dimensions(self):
        text = COCOA_SOURCE.read_text(encoding='utf-8')
        start = text.index('- (void) viewDidChangeBackingProperties\n{')
        end = text.index('\n- (void) selectConsoleLocked:', start)
        callback = text[start:end]

        self.assertLess(callback.index('[super viewDidChangeBackingProperties];'),
                        callback.index('[self updateUIInfo];'))
        self.assertIn('NSWindowStyleMaskResizable | NSWindowStyleMaskFullScreen',
                      callback)
        self.assertLess(callback.index('[self resizeWindow];'),
                        callback.index('[self updateUIInfo];'))
        self.assertLess(callback.index('[self updateUIInfo];'),
                        callback.index('[self setNeedsDisplay:YES];'))
        start = text.index('- (void) updateUIInfo\n{')
        end = text.index('\n/*', start)
        update = text[start:end]
        gate = update.index('if (!allow_events)')
        lock = update.index('with_bql(^{')
        valid = update.index('if (console->dcl.ds && console->dcl.con && console->con)')
        refresh = update.index('[self updateUIInfoLocked];')
        self.assertLess(gate, lock)
        self.assertLess(lock, valid)
        self.assertLess(valid, refresh)
        self.assertIn('[[self window] backingScaleFactor]', text)
        self.assertIn('[view convertSizeToBacking:NSMakeSize(1.0, 1.0)]',
                      SOURCE.read_text(encoding='utf-8'))

    def test_cocoa_metal_brightness_button_and_overlay(self):
        cocoa = COCOA_SOURCE.read_text(encoding="utf-8")
        metal = SOURCE.read_text(encoding="utf-8")
        shared = (ROOT / "include/ui/display-brightness.h").read_text(
            encoding="utf-8")

        self.assertIn("QEMU_DISPLAY_BRIGHTNESS_FULL 255u", shared)
        self.assertIn("QEMU_DISPLAY_BRIGHTNESS_DIM  166u", shared)
        self.assertIn('#include "ui/display-brightness.h"', cocoa)
        self.assertIn("uint8_t brightnessLevel;", cocoa)
        self.assertIn("CALayer *brightnessLayer;", cocoa)
        self.assertIn("brightnessLevel = QEMU_DISPLAY_BRIGHTNESS_FULL;", cocoa)
        self.assertIn("qemu_display_brightness_next(brightnessLevel)", cocoa)
        self.assertIn("[CATransaction setDisableActions:YES];", cocoa)
        self.assertIn("[brightnessLayer setOpacity:", cocoa)
        self.assertIn("[brightnessLayer setHidden:", cocoa)
        self.assertIn("[brightnessLayer setAutoresizingMask:", cocoa)
        self.assertIn("[brightnessLayer release];", cocoa)

        # Metal stays at index zero, then the per-view black overlay, then
        # the cursor. This applies to both Pixman and direct AppleGFX textures.
        self.assertLess(
            cocoa.index("[[self layer] addSublayer:brightnessLayer];"),
            cocoa.index("[[self layer] addSublayer:cursorLayer];"))
        self.assertIn("[[view layer] insertSublayer:metalLayer atIndex:0];",
                      metal)
        self.assertIn("cocoa_draw_imp(self, selector, rect);", metal)
        self.assertNotIn("CGDisplaySet", cocoa)
        self.assertNotIn("setBrightness:", cocoa)

        # Hardware-key shortcut must never reach the guest and cannot
        # repeatedly cycle while the key is held.
        handler = cocoa.index("- (bool) handleEventLocked:(NSEvent *)event\n{")
        down = cocoa.index("case NSEventTypeKeyDown:", handler)
        up = cocoa.index("case NSEventTypeKeyUp:", down)
        scroll = cocoa.index("case NSEventTypeScrollWheel:", up)
        self.assertIn("kVK_ANSI_B", cocoa[down:up])
        self.assertIn("[event isARepeat]", cocoa[down:up])
        self.assertIn("NSEventModifierFlagControl", cocoa[down:up])
        self.assertIn("NSEventModifierFlagOption", cocoa[down:up])
        self.assertIn("kVK_ANSI_B", cocoa[up:scroll])
        self.assertIn('@"Toggle Display Brightness"', cocoa)
        self.assertIn('[[self activeView] toggleDisplayBrightness];', cocoa)
        self.assertIn("extra->view = [[QemuCocoaView alloc]", cocoa)

    def test_shared_display_brightness_switch(self):
        cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
        self.assertIsNotNone(cc, "a C compiler is required")
        source = ROOT / "scripts/tests/test-display-brightness.c"
        with tempfile.TemporaryDirectory(prefix="cocoa-brightness-") as td:
            binary = pathlib.Path(td) / "test"
            subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "include"), str(source),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    unittest.main()
