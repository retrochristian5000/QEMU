#ifndef HW_ISA_H
#define HW_ISA_H

/* ISA bus */

#include "system/memory.h"
#include "system/ioport.h"
#include "hw/core/qdev.h"
#include "hw/isa/isa-slot.h"
#include "qom/object.h"

#define ISA_XT_NUM_IRQS 8
#define ISA_NUM_IRQS 16

#define TYPE_ISA_DEVICE "isa-device"
OBJECT_DECLARE_SIMPLE_TYPE(ISADevice, ISA_DEVICE)

#define TYPE_ISA_BUS "ISA"
OBJECT_DECLARE_SIMPLE_TYPE(ISABus, ISA_BUS)

#define TYPE_ISADMA "isa-dma"

typedef struct IsaDmaClass IsaDmaClass;
DECLARE_CLASS_CHECKERS(IsaDmaClass, ISADMA,
                       TYPE_ISADMA)
#define ISADMA(obj) \
    INTERFACE_CHECK(IsaDma, (obj), TYPE_ISADMA)

typedef enum {
    ISADMA_TRANSFER_VERIFY,
    ISADMA_TRANSFER_READ,
    ISADMA_TRANSFER_WRITE,
    ISADMA_TRANSFER_ILLEGAL,
} IsaDmaTransferMode;

typedef int (*IsaDmaTransferHandler)(void *opaque, int nchan, int pos,
                                     int size);

struct IsaDmaClass {
    InterfaceClass parent;

    bool (*has_autoinitialization)(IsaDma *obj, int nchan);
    int (*read_memory)(IsaDma *obj, int nchan, void *buf, int pos, int len);
    int (*write_memory)(IsaDma *obj, int nchan, void *buf, int pos, int len);
    void (*hold_DREQ)(IsaDma *obj, int nchan);
    void (*release_DREQ)(IsaDma *obj, int nchan);
    void (*schedule)(IsaDma *obj);
    /* Optional preflight: correct controller width and no existing owner. */
    bool (*channel_available)(IsaDma *obj, int nchan);
    /* Move an idle channel registration within the same controller.
     * Reject wrong owner, occupied destination or outstanding DREQ. */
    bool (*rebind_channel)(IsaDma *obj, int oldchan, int newchan,
                           IsaDmaTransferHandler handler, void *opaque);
    void (*register_channel)(IsaDma *obj, int nchan,
                             IsaDmaTransferHandler transfer_handler,
                             void *opaque);
};

struct ISABus {
    /*< private >*/
    BusState parent_obj;
    /*< public >*/

    MemoryRegion *address_space;
    MemoryRegion *address_space_io;
    qemu_irq *irqs_in;
    unsigned int num_irqs;
    IsaDma *dma[2];
};

struct ISADevice {
    /*< private >*/
    DeviceState parent_obj;
    /*< public >*/

    int ioport_id;
    uint8_t slot_width; /* Opt-in connector declaration, 0 unspecified. */
};

ISABus *isa_bus_new(DeviceState *dev, MemoryRegion *address_space,
                    MemoryRegion *address_space_io, Error **errp);
/*
 * Create an ISA-compatible bus whose QOM type derives from TYPE_ISA_BUS.
 * This is used by buses such as EISA which retain ISA device compatibility
 * while adding their own bus-level configuration mechanism.
 */
ISABus *isa_bus_new_type(const char *bus_type, DeviceState *dev,
                         MemoryRegion *address_space,
                         MemoryRegion *address_space_io, Error **errp);
/* AT-compatible default, or an explicitly smaller board IRQ topology. */
void isa_bus_register_input_irqs(ISABus *bus, qemu_irq *irqs_in);
void isa_bus_register_input_irqs_count(ISABus *bus, qemu_irq *irqs_in,
                                       unsigned int count);
/* The high DMA controller is optional on a PC/XT-style bus. */
void isa_bus_dma(ISABus *bus, IsaDma *dma8, IsaDma *dma16);
/**
 * isa_bus_get_dma: Return the ISA DMA controller for a peripheral channel.
 * @bus: ISA bus
 * @nchan: system DMA channel number (0-3 or 5-7)
 *
 * Return NULL if the channel is invalid, is the channel 4 cascade, or
 * has no controller. The cascade is not a peripheral DMA channel.
 */
IsaDma *isa_bus_get_dma(ISABus *bus, int nchan);
/**
 * isa_bus_get_irq: Return input IRQ on ISA bus.
 * @bus: the #ISABus to plug ISA devices on.
 * @irqnum: the ISA IRQ number.
 *
 * Return IRQ @irqnum from the PIC associated on ISA @bus, or NULL
 * when the board does not supply that route.
 */
qemu_irq isa_bus_get_irq(ISABus *bus, unsigned irqnum);
/* Return NULL if the matching ISA I/O space has no IRQ route. */
qemu_irq isa_io_get_irq(MemoryRegion *io, unsigned irqnum);
ISADevice *isa_new(const char *name);
ISADevice *isa_try_new(const char *name);
bool isa_realize_and_unref(ISADevice *dev, ISABus *bus, Error **errp);
ISADevice *isa_create_simple(ISABus *bus, const char *name);

ISADevice *isa_vga_init(ISABus *bus);

qemu_irq isa_get_irq(ISADevice *dev, unsigned isairq);
void isa_connect_gpio_out(ISADevice *isadev, int gpioirq, unsigned isairq);
MemoryRegion *isa_address_space(ISADevice *dev);
MemoryRegion *isa_address_space_io(ISADevice *dev);
ISABus *isa_bus_from_device(ISADevice *dev);

/**
 * isa_ioport_range_available: Validate a currently unoccupied ISA I/O range.
 * @dev: ISA device with an assigned parent bus; must not be NULL.
 * @start: base I/O port, before narrowing to 16 bits.
 * @size: number of consecutive ports.
 * @errp: error destination.
 *
 * Call before mapping an exclusive I/O region. Does not reserve ports or
 * validate later relocations. Devices with intentional shared decode must
 * continue to use the appropriate board-specific registration logic.
 * Returns true if the range is valid and currently unoccupied.
 */
bool isa_ioport_range_available(ISADevice *dev, uint32_t start,
                                uint32_t size, Error **errp);

/**
 * isa_register_ioport: Install an I/O port region on the ISA bus.
 *
 * Register an I/O port region via memory_region_add_subregion
 * inside the ISA I/O address space.
 *
 * @dev: the ISADevice against which these are registered; may be NULL.
 * @io: the #MemoryRegion being registered.
 * @start: the base I/O port.
 */
void isa_register_ioport(ISADevice *dev, MemoryRegion *io, uint16_t start);

/**
 * isa_register_portio_list: Initialize a set of ISA io ports
 *
 * Several ISA devices have many dis-joint I/O ports.  Worse, these I/O
 * ports can be interleaved with I/O ports from other devices.  This
 * function makes it easy to create multiple MemoryRegions for a single
 * device and use the legacy portio routines.
 *
 * @dev: the ISADevice against which these are registered; may be NULL.
 * @piolist: the PortioList associated with the io ports
 * @start: the base I/O port against which the portio->offset is applied.
 * @portio: the ports, sorted by offset.
 * @opaque: passed into the portio callbacks.
 * @name: passed into memory_region_init_io.
 *
 * Returns: 0 on success, negative error code otherwise (e.g. if the
 *          ISA bus is not available)
 */
int isa_register_portio_list(ISADevice *dev,
                             PortioList *piolist,
                             uint16_t start,
                             const MemoryRegionPortio *portio,
                             void *opaque, const char *name);

#endif
