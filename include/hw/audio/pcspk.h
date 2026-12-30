/*
 * QEMU PC speaker emulation
 *
 * Copyright (c) 2006 Joachim Henke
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

#ifndef HW_PCSPK_H
#define HW_PCSPK_H

#include "qom/object.h"
#include "qemu/audio.h"

#define TYPE_PC_SPEAKER "isa-pcspk"
#define TYPE_PCSPK_ROUTE "pcspk-route"

/* Optional board audio cable. The source owns PIT timing and its voice;
 * the destination supplies a mono U8 to native S16 stereo renderer. */
typedef void (*PCSpkRender)(void *opaque, const uint8_t *src,
                            size_t frames, int16_t *dst);

typedef struct PCSpkRouteClass {
    InterfaceClass parent_class;
    bool (*attach)(DeviceState *dev, AudioBackend *be, PCSpkRender render,
                   void *opaque, Error **errp);
    void (*detach)(DeviceState *dev, void *opaque);
} PCSpkRouteClass;

#endif /* HW_PCSPK_H */
