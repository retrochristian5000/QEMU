/*
 * QEMU PIIX PCI-to-ISA interrupt routing
 *
 * Copyright (c) 2006 Fabrice Bellard
 * Copyright (c) 2018 Hervé Poussineau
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
#include "qemu/range.h"
#include "hw/core/irq.h"
#include "hw/isa/isa.h"
#include "piix-internal.h"

/* Intel PIIX3 section 2.2.10 and PIIX4 section 4.1.10. */
static int piix_decode_pirq(uint8_t route)
{
    unsigned irq = route & 0x0f;

    /* IRQs 0, 1, 2, 8 and 13 are not PCI steering destinations. */
    if ((route & 0x80) || !(0xdef8U & (1U << irq))) {
        return -1;
    }
    return irq;
}

static bool piix_get_irq_pic_level(uint64_t levels, int pic_irq)
{
    return !!(levels &
              (((1ULL << PIIX_NUM_PIRQS) - 1) <<
               (pic_irq * PIIX_NUM_PIRQS)));
}

/*
 * Intel 290550-001 sections 2.2.10 and 2.2.13. A steered PIRQ
 * masks the corresponding external ISA pin; MIRQ0 masks it unless sharing
 * is explicitly enabled. Both steered sources remain independent.
 * Board opt-in confines this mux to machines wired for MIRQ0.
 */
static int piix_mirq0_route(PIIXState *s)
{
    uint8_t route = s->dev.config[PIIX_MBIRQ0];

    if (route & PIIX_MBIRQ0_IRQ0_OUT) {
        return -1;
    }
    return piix_decode_pirq(route);
}

static bool piix_pirq_claims_pin(PIIXState *s, int irq)
{
    for (int i = 0; i < PIIX_NUM_PIRQS; i++) {
        if (piix_decode_pirq(s->dev.config[PIIX_PIRQCA + i]) == irq) {
            return true;
        }
    }
    return false;
}

static bool piix_mirq0_pic_level(PIIXState *s, int irq)
{
    bool mirq = piix_mirq0_route(s) == irq;
    bool isa = s->isa_pin_levels & (1U << irq);

    if (piix_pirq_claims_pin(s, irq) ||
        (mirq && !(s->dev.config[PIIX_MBIRQ0] & PIIX_MBIRQ0_SHARE))) {
        isa = false;
    }

    return isa || (mirq && s->mirq0_level) ||
           piix_get_irq_pic_level(s->pic_levels, irq);
}

uint16_t piix_mirq0_irq_levels(PIIXState *s)
{
    uint16_t levels = 0;

    if (s->mirq0_secondary_ide) {
        for (int irq = 0; irq < ISA_NUM_IRQS; irq++) {
            levels |= piix_mirq0_pic_level(s, irq) << irq;
        }
    }
    return levels;
}

static bool piix_mirq0_irq0_level(PIIXState *s)
{
    return (s->dev.config[PIIX_MBIRQ0] & PIIX_MBIRQ0_IRQ0_OUT) &&
           (s->isa_pin_levels & 1);
}

void piix_mirq0_publish(PIIXState *s, uint16_t old_levels, bool old_irq0)
{
    uint16_t levels = piix_mirq0_irq_levels(s);
    bool irq0 = piix_mirq0_irq0_level(s);

    for (int irq = 0; irq < ISA_NUM_IRQS; irq++) {
        if ((old_levels ^ levels) & (1U << irq)) {
            qemu_set_irq(s->isa_irqs_in[irq], !!(levels & (1U << irq)));
        }
    }
    if (old_irq0 != irq0) {
        qemu_set_irq(s->mirq0_irq0_out, irq0);
    }
}

static void piix_isa_pin(void *opaque, int irq, int level)
{
    PIIXState *s = opaque;
    bool old = piix_mirq0_pic_level(s, irq);
    bool old_irq0 = piix_mirq0_irq0_level(s);
    uint16_t mask = 1U << irq;
    bool now;

    s->isa_pin_levels = (s->isa_pin_levels & ~mask) | (level ? mask : 0);
    now = piix_mirq0_pic_level(s, irq);

    if (old != now) {
        qemu_set_irq(s->isa_irqs_in[irq], now);
    }
    if (irq == 0 && old_irq0 != piix_mirq0_irq0_level(s)) {
        qemu_set_irq(s->mirq0_irq0_out, piix_mirq0_irq0_level(s));
    }
}

static void piix_mirq0_pin(void *opaque, int n, int level)
{
    PIIXState *s = opaque;
    int irq = piix_mirq0_route(s);
    bool old = irq >= 0 && piix_mirq0_pic_level(s, irq);

    s->mirq0_level = !!level;
    if (irq >= 0 && old != piix_mirq0_pic_level(s, irq)) {
        qemu_set_irq(s->isa_irqs_in[irq], piix_mirq0_pic_level(s, irq));
    }
}

void piix_mirq0_init(PIIXState *s, ISABus *bus)
{
    DeviceState *dev = DEVICE(s);

    qdev_init_gpio_in_named(dev, piix_isa_pin, "isa-pin", ISA_NUM_IRQS);
    qdev_init_gpio_in_named(dev, piix_mirq0_pin, "mirq0", 1);
    qdev_init_gpio_out_named(dev, &s->mirq0_irq0_out, "mirq0-irq0", 1);
    for (int irq = 0; irq < ISA_NUM_IRQS; irq++) {
        s->isa_pin_irqs[irq] = qdev_get_gpio_in_named(dev, "isa-pin", irq);
    }
    isa_bus_register_input_irqs(bus, s->isa_pin_irqs);
}

static void piix_set_pci_irq_level_internal(PIIXState *s, int pic_irq,
                                            int pirq, int level)
{
    uint64_t mask = 1ULL << ((pic_irq * PIIX_NUM_PIRQS) + pirq);

    s->pic_levels &= ~mask;
    s->pic_levels |= mask * !!level;
}

static void piix_set_pci_irq_level(PIIXState *s, int pirq, int level)
{
    bool old_level;
    bool new_level;
    int pic_irq;

    pic_irq = piix_decode_pirq(s->dev.config[PIIX_PIRQCA + pirq]);
    if (pic_irq < 0) {
        return;
    }

    old_level = s->mirq0_secondary_ide
        ? piix_mirq0_pic_level(s, pic_irq)
        : piix_get_irq_pic_level(s->pic_levels, pic_irq);
    piix_set_pci_irq_level_internal(s, pic_irq, pirq, level);
    new_level = s->mirq0_secondary_ide
        ? piix_mirq0_pic_level(s, pic_irq)
        : piix_get_irq_pic_level(s->pic_levels, pic_irq);

    if (old_level != new_level) {
        qemu_set_irq(s->isa_irqs_in[pic_irq], new_level);
    }
}

void piix_set_pci_irq(void *opaque, int pirq, int level)
{
    PIIXState *s = opaque;
    piix_set_pci_irq_level(s, pirq, level);
}

PCIINTxRoute piix_route_intx_pin_to_irq(void *opaque, int pin)
{
    PCIDevice *pci_dev = opaque;
    int irq = piix_decode_pirq(pci_dev->config[PIIX_PIRQCA + pin]);
    PCIINTxRoute route;

    if (irq >= 0) {
        route.mode = PCI_INTX_ENABLED;
        route.irq = irq;
    } else {
        route.mode = PCI_INTX_DISABLED;
        route.irq = -1;
    }
    return route;
}

/* Rebuild the complete routing bitmap without driving ISA IRQ lines. */
void piix_rebuild_irq_levels(PIIXState *s)
{
    PCIBus *bus = pci_get_bus(&s->dev);
    int pirq;

    s->pic_levels = 0;
    for (pirq = 0; pirq < PIIX_NUM_PIRQS; pirq++) {
        int pic_irq = piix_decode_pirq(s->dev.config[PIIX_PIRQCA + pirq]);

        if (pic_irq >= 0) {
            piix_set_pci_irq_level_internal(s, pic_irq, pirq,
                                           pci_bus_get_irq_level(bus, pirq));
        }
    }
}

void piix_write_config(PCIDevice *dev, uint32_t address, uint32_t val,
                              int len)
{
    PIIXState *s = PIIX_PCI_DEVICE(dev);
    uint8_t old_routes[PIIX_NUM_PIRQS];
    bool routing_write = ranges_overlap(address, len, PIIX_PIRQCA,
                                        PIIX_NUM_PIRQS);

    if (s->mirq0_secondary_ide &&
        (routing_write || ranges_overlap(address, len, PIIX_MBIRQ0, 1))) {
        uint16_t old_levels = piix_mirq0_irq_levels(s);
        bool old_irq0 = piix_mirq0_irq0_level(s);

        memcpy(old_routes, dev->config + PIIX_PIRQCA, sizeof(old_routes));
        pci_default_write_config(dev, address, val, len);
        for (int i = 0; i < PIIX_NUM_PIRQS; i++) {
            if (piix_decode_pirq(old_routes[i]) !=
                piix_decode_pirq(dev->config[PIIX_PIRQCA + i])) {
                pci_bus_fire_intx_routing_notifier(pci_get_bus(dev));
                break;
            }
        }
        piix_rebuild_irq_levels(s);
        piix_mirq0_publish(s, old_levels, old_irq0);
        return;
    }

    if (routing_write) {
        memcpy(old_routes, dev->config + PIIX_PIRQCA, sizeof(old_routes));
    }
    pci_default_write_config(dev, address, val, len);
    if (routing_write) {
        uint64_t old_levels = s->pic_levels;
        bool changed = false;
        int pic_irq;

        for (int pirq = 0; pirq < PIIX_NUM_PIRQS; pirq++) {
            if (piix_decode_pirq(old_routes[pirq]) !=
                piix_decode_pirq(dev->config[PIIX_PIRQCA + pirq])) {
                changed = true;
                break;
            }
        }
        /* Register readback still changes even if the route does not. */
        if (!changed) {
            return;
        }

        pci_bus_fire_intx_routing_notifier(pci_get_bus(&s->dev));
        piix_rebuild_irq_levels(s);
        /*
         * Publish only changed PCI-derived levels after all PIRQs have
         * been accounted for. Do not lower unrelated ISA interrupt lines
         * merely because software rewrites a PCI routing register.
         */
        for (pic_irq = 0; pic_irq < ISA_NUM_IRQS; pic_irq++) {
            bool old_level = piix_get_irq_pic_level(old_levels, pic_irq);
            bool new_level = piix_get_irq_pic_level(s->pic_levels, pic_irq);

            if (old_level != new_level) {
                qemu_set_irq(s->isa_irqs_in[pic_irq], new_level);
            }
        }
    }
}
