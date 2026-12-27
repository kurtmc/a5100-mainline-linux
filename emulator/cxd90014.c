/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QEMU model of the Sony CXD90014, enough to boot the ILCE-5100's own kernel and to test loaders.
 * Modelled: four cores (Cortex-A9 with the A5's ID), GIC, SCU, L2 registers, UARTs, timers, watchdog, reset.
 * Not modelled: caches, camera hardware, display, storage. Those registers read as zero and are logged with -d unimp.
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/timer.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/char/pl011.h"
#include "hw/cpu/a9mpcore.h"
#include "hw/misc/unimp.h"
#include "system/address-spaces.h"
#include "system/runstate.h"
#include "system/system.h"
#include "target/arm/cpu-qom.h"

#define NUM_CPUS	4
#define NUM_IRQS	256
#define RAM_BASE	0x80000000
#define KERNEL_ADDR	(RAM_BASE + 0x38000)
#define ZIMAGE_ADDR	(RAM_BASE + 0x01528000)	/* loadaddr.txt on the camera */
#define CMDLINE_ADDR	(RAM_BASE + 0x33000)
#define INITRD_ADDR	(RAM_BASE + 0x00628000)	/* as the camera's boot loader */

#define TMRST		0x80000000
#define TMST		0x1000
#define TMINT		0x0100
#define TMCS_MASK	0x0030
#define TMCS_PERIODIC	0x0000
#define TMCS_ONESHOT	0x0010
#define TMCK_MASK	0x0007

typedef struct CxdTimer {
    MemoryRegion mr;
    QEMUTimer *timer;
    qemu_irq irq;
    int64_t start;
    uint32_t ctl, cmp, stopped_at;
} CxdTimer;

static int64_t ticks_to_ns(CxdTimer *t, uint64_t ticks)
{
    return ticks * 250 << (t->ctl & TMCK_MASK);
}

static uint32_t cxd_timer_count(CxdTimer *t)
{
    if (!(t->ctl & TMST)) {
        return t->stopped_at;
    }
    uint64_t ticks = (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - t->start) / ticks_to_ns(t, 1);
    if ((t->ctl & TMCS_MASK) == TMCS_PERIODIC && t->cmp) {
        ticks %= t->cmp;
    }
    return ticks;
}

static void cxd_timer_arm(CxdTimer *t)
{
    uint32_t mode = t->ctl & TMCS_MASK;

    if (!(t->ctl & TMST) || !t->cmp || (mode != TMCS_PERIODIC && mode != TMCS_ONESHOT)) {
        timer_del(t->timer);
        return;
    }
    timer_mod(t->timer, t->start + ticks_to_ns(t, t->cmp));
}

static void cxd_timer_fire(void *opaque)
{
    CxdTimer *t = opaque;

    if (t->ctl & TMRST) {
        info_report("cxd90014: watchdog expired, resetting");
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        return;
    }
    if (t->ctl & TMINT) {
        qemu_irq_raise(t->irq);
    }
    if ((t->ctl & TMCS_MASK) == TMCS_PERIODIC) {
        t->start += ticks_to_ns(t, t->cmp);
        cxd_timer_arm(t);
    } else {
        t->stopped_at = t->cmp;
        t->ctl &= ~TMST;
    }
}

static uint64_t cxd_timer_read(void *opaque, hwaddr addr, unsigned size)
{
    CxdTimer *t = opaque;

    switch (addr) {
    case 0x00:
        return t->ctl;
    case 0x08:
        return t->cmp;
    case 0x0c:
        return cxd_timer_count(t);
    default:
        return 0;
    }
}

static void cxd_timer_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
    CxdTimer *t = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t count = cxd_timer_count(t);

    switch (addr) {
    case 0x00:
        t->ctl = value;
        t->stopped_at = count;
        t->start = now - ticks_to_ns(t, count);
        break;
    case 0x04:
        if (value & 0x10) {
            t->stopped_at = 0;
            t->start = now;
        }
        if (value & 0x01) {
            qemu_irq_lower(t->irq);
        }
        break;
    case 0x08:
        t->cmp = value;
        break;
    default:
        return;
    }
    cxd_timer_arm(t);
}

static const MemoryRegionOps cxd_timer_ops = {
    .read = cxd_timer_read,
    .write = cxd_timer_write,
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void cxd_timer_create(hwaddr addr, qemu_irq irq)
{
    CxdTimer *t = g_new0(CxdTimer, 1);

    t->irq = irq;
    t->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cxd_timer_fire, t);
    memory_region_init_io(&t->mr, NULL, &cxd_timer_ops, t, "cxd90014-timer", 0x100);
    memory_region_add_subregion(get_system_memory(), addr, &t->mr);
}

static uint64_t cxd_misc_read(void *opaque, hwaddr addr, unsigned size)
{
    return addr == 0 ? 0x0500 : 0;
}

static void cxd_misc_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
    if (addr == 0x44 && (value & 0x01)) {
        info_report("cxd90014: reset requested");
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
    }
}

/* The camera's free running 2 MHz counter at f3c300e0, which times the picture work. */
static uint64_t cxd_count_read(void *opaque, hwaddr addr, unsigned size)
{
    return (uint32_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 500);
}

static void cxd_count_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
}

static const MemoryRegionOps cxd_count_ops = {
    .read = cxd_count_read,
    .write = cxd_count_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static const MemoryRegionOps cxd_misc_ops = {
    .read = cxd_misc_read,
    .write = cxd_misc_write,
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

#include "cxd90014-boot.h"
#include "cxd90014-usb.h"

/*
 * Buttons: converter unit 1 and the GPIO banks. A guest test presses a button by writing its reading to
 * 0xf2407100 + 4 * channel, or its bank's pin state to 0xf2910050 + 0x100 * bank. Neither exists on the chip.
 */
static uint32_t adc_regs[0x80], adc_level[12], gpio_regs[0x800];

static uint64_t adc_read(void *opaque, hwaddr a, unsigned size)
{
    return adc_regs[a / 4];
}

static void adc_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    if (a >= 0x100 && a < 0x130) {
        adc_level[(a - 0x100) / 4] = v;
    } else if (a == 0x04 && (v & 1)) {
        for (int i = 0; i < 12; i++) {
            if (adc_regs[0] >> i & 1) {
                adc_regs[0x14 / 4 + i] = adc_level[i];
            }
        }
    } else {
        adc_regs[a / 4] = v;
    }
}

static uint64_t gpio_read(void *opaque, hwaddr a, unsigned size)
{
    return (a & 0xf0) == 0x10 ? gpio_regs[(a & 0xf00) / 4 + 0x50 / 4] & gpio_regs[(a & 0xf00) / 4 + 0x20 / 4] : gpio_regs[a / 4];
}

static void gpio_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    uint32_t *r = &gpio_regs[(a & ~0xf) / 4];

    *r = (a & 0xf) == 4 ? *r | v : (a & 0xf) == 8 ? *r & ~v : v;
}

static const MemoryRegionOps adc_ops = { .read = adc_read, .write = adc_write };
static const MemoryRegionOps keys_ops = { .read = gpio_read, .write = gpio_write };

static void buttons_create(void)
{
    MemoryRegion *adc = g_new(MemoryRegion, 1), *gpio = g_new(MemoryRegion, 1);

    for (int i = 0; i < 12; i++) {
        adc_level[i] = 1022;
    }
    gpio_regs[0x050 / 4] = 0xed0a;    /* as read on a camera with nothing pressed */
    gpio_regs[0x150 / 4] = 0x2e;
    gpio_regs[0xa50 / 4] = 0x400;
    memory_region_init_io(adc, NULL, &adc_ops, NULL, "cxd90014-adc1", 0x200);
    memory_region_add_subregion(get_system_memory(), 0xf2407000, adc);
    memory_region_init_io(gpio, NULL, &keys_ops, NULL, "cxd90014-gpio", 0x1100);
    memory_region_add_subregion(get_system_memory(), 0xf2910000, gpio);
}

static void cxd90014_init(MachineState *machine)
{
    MemoryRegion *sysmem = get_system_memory();
    MemoryRegion *rom = g_new(MemoryRegion, 1), *esram = g_new(MemoryRegion, 1), *misc = g_new(MemoryRegion, 1), *count = g_new(MemoryRegion, 1);
    DeviceState *mpcore;
    ssize_t initrd_size = 0;

    create_unimplemented_device("cxd90014-io", 0xf0000000, 0x04000000);
    create_unimplemented_device("cxd90014-hio", 0xf8000000, 0x00100000);
    create_unimplemented_device("cxd90014-camera", 0xfc000000, 0x00100000);
    memory_region_add_subregion(sysmem, RAM_BASE, machine->ram);
    memory_region_init_ram(esram, NULL, "cxd90014.esram", 16 * MiB, &error_fatal);
    memory_region_add_subregion(sysmem, 0xc0000000, esram);
    memory_region_init_ram(rom, NULL, "cxd90014.rom", 4 * KiB, &error_fatal);
    memory_region_add_subregion(sysmem, 0, rom);
    memory_region_init_io(misc, NULL, &cxd_misc_ops, NULL, "cxd90014-misc", 0x1000);
    memory_region_add_subregion(sysmem, 0xf2915000, misc);
    memory_region_init_io(count, NULL, &cxd_count_ops, NULL, "cxd90014-count", 4);
    memory_region_add_subregion(sysmem, 0xf3c300e0, count);

    for (int i = 0; i < NUM_CPUS; i++) {
        Object *cpu = object_new(machine->cpu_type);

        object_property_set_bool(cpu, "has_el3", false, &error_fatal);
        object_property_set_bool(cpu, "neon", false, &error_fatal);
        object_property_set_bool(cpu, "vfp-d32", false, &error_fatal);
        object_property_set_int(cpu, "midr", 0x410fc051, &error_fatal);
        object_property_set_int(cpu, "reset-cbar", 0xf8000000, &error_fatal);
        qdev_realize(DEVICE(cpu), NULL, &error_fatal);
    }

    mpcore = qdev_new(TYPE_A9MPCORE_PRIV);
    qdev_prop_set_uint32(mpcore, "num-cpu", NUM_CPUS);
    qdev_prop_set_uint32(mpcore, "num-irq", NUM_IRQS);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(mpcore), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(mpcore), 0, 0xf8000000);
    for (int i = 0; i < NUM_CPUS; i++) {
        DeviceState *cpu = DEVICE(qemu_get_cpu(i));

        sysbus_connect_irq(SYS_BUS_DEVICE(mpcore), i, qdev_get_gpio_in(cpu, ARM_CPU_IRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(mpcore), i + NUM_CPUS, qdev_get_gpio_in(cpu, ARM_CPU_FIQ));
    }
    sysbus_create_simple("l2x0", 0xf8002000, NULL);

    for (int i = 0; i < 3; i++) {
        pl011_create(0xf2000000 + 0x1000 * i, qdev_get_gpio_in(mpcore, 150 - 32 + i), serial_hd(i));
    }
    buttons_create();
    hdc_create(0xf0210000, qdev_get_gpio_in(mpcore, 227 - 32));
    cxd_timer_create(0xf2402000, qdev_get_gpio_in(mpcore, 169 - 32));
    for (int i = 0; i < 16; i++) {
        cxd_timer_create(0xf2403000 + 0x100 * i, qdev_get_gpio_in(mpcore, 153 - 32 + i));
    }

    /* Update mode ships a compressed kernel, normal mode a plain one that starts at KERNEL_ADDR. */
    uint8_t head[0x28] = { 0 };
    load_image_size(machine->kernel_filename, head, sizeof(head));
    bool zimage = ldl_le_p(head + 0x24) == 0x016f2818;
    hwaddr kernel_addr = zimage ? ZIMAGE_ADDR : KERNEL_ADDR;
    for (size_t i = 0; i + 4 <= sizeof(cxd90014_boot); i += 4) {
        if (ldl_le_p(cxd90014_boot + i) == KERNEL_ADDR) {
            stl_le_p(cxd90014_boot + i, kernel_addr);
        }
    }
    rom_add_blob_fixed("cxd90014.boot", cxd90014_boot, sizeof(cxd90014_boot), 0);
    if (!machine->kernel_filename ||
        load_image_targphys(machine->kernel_filename, kernel_addr, 64 * MiB, &error_fatal) < 0) {
        error_report("cxd90014: -kernel needs the camera's vmlinux.bin");
        exit(1);
    }
    if (machine->initrd_filename) {
        initrd_size = load_image_targphys(machine->initrd_filename, INITRD_ADDR, 64 * MiB, &error_fatal);
    }
    g_autofree char *extra = initrd_size > 0 ? g_strdup_printf(" initrd=0x%x,%zd", INITRD_ADDR, initrd_size) : g_strdup("");
    g_autofree char *line = g_strdup_printf("kemco%s%s", machine->kernel_cmdline ?: "", extra);
    rom_add_blob_fixed("cxd90014.cmdline", line, strlen(line) + 1, CMDLINE_ADDR);
}

static void cxd90014_machine_init(MachineClass *mc)
{
    mc->desc = "Sony CXD90014 camera (ILCE-5100)";
    mc->init = cxd90014_init;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a9");
    mc->min_cpus = mc->max_cpus = mc->default_cpus = NUM_CPUS;
    mc->default_ram_size = 1 * GiB;
    mc->default_ram_id = "cxd90014.ram";
}

DEFINE_MACHINE("cxd90014", cxd90014_machine_init)
