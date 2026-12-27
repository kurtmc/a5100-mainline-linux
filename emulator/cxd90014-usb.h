/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Model of the F_USB20HDC USB device controller, wired to a scripted USB host.
 * With "-chardev pty,id=usbserial" the gadget's serial port is connected there after enumeration instead.
 * The host enumerates whatever gadget appears, opens its serial port, prints what it receives and sends one line.
 * Built from the same register description as the driver, so it cannot catch a wrong reading of that description.
 */
#define HDC_SIZE 0x10000
#define R(reg) (*(uint32_t *)(h->mem + (reg)))
#define CTRL(n) R(0x8000 + 4 * (n))
#define EPC(n) R(0x8040 + 4 * (n))
#define COUNT(i) R(0x8080 + 4 * (i))
#define IN_FULL(n) ((n) ? BIT(11) : BIT(9))
#define OUT_EMPTY BIT(10)

#include "chardev/char-fe.h"

typedef struct HostStep {
    const char *name;
    uint8_t setup[8];
    uint8_t out[8];
} HostStep;

typedef struct Hdc {
    MemoryRegion mr;
    uint8_t mem[HDC_SIZE] __attribute__((aligned(4)));
    qemu_irq irq;
    QEMUTimer *timer;
    int step, phase, wait, config, bulk_in, bulk_out, line_len;
    uint32_t got;
    uint8_t data[1024];
    char line[256];
    bool sent_line;
    CharFrontend chr;
    uint8_t queue[8192];
    int queued;
} Hdc;

static const HostStep host_steps[] = {
    { "device descriptor", { 0x80, 6, 0, 1, 0, 0, 64, 0 } },
    { "set address 5", { 0, 5, 5, 0, 0, 0, 0, 0 } },
    { "device descriptor", { 0x80, 6, 0, 1, 0, 0, 18, 0 } },
    { "configuration", { 0x80, 6, 0, 2, 0, 0, 0xff, 0 } },
    { "product name", { 0x80, 6, 2, 3, 9, 4, 0xff, 0 } },
    { "device status", { 0x80, 0, 0, 0, 0, 0, 2, 0 } },
    { "set configuration", { 0, 9, 0 /* taken from the descriptor */, 0, 0, 0, 0, 0 } },
    { "set line coding", { 0x21, 0x20, 0, 0, 0, 0, 7, 0 }, { 0x00, 0xc2, 0x01, 0, 0, 0, 8 } },
    { "open port", { 0x21, 0x22, 3, 0, 0, 0, 0, 0 } },
};

static void hdc_update(Hdc *h)
{
    uint32_t ints = 0;

    for (int n = 0; n < 16; n++) {
        if ((CTRL(n) >> 26) & (CTRL(n) >> 18) & 0x1f) {
            ints |= BIT(16 + n);
        }
    }
    if (R(0x204) & R(0x200) & 0xff000000) {
        ints |= BIT(1);
    }
    R(0x00c) = ints;
    qemu_set_irq(h->irq, !!(ints & R(0x008)));
}

static uint8_t *hdc_buf(Hdc *h, int n, bool ep0_out)
{
    return h->mem + 0x8000 + (EPC(n) & 0x1fff) * 4 + (ep0_out ? (EPC(n) >> 13 & 0x7ff) : 0);
}

static void host_say(Hdc *h, const char *text)
{
    fprintf(stderr, "USB-HOST: %s\n", text);
}

static bool host_take(Hdc *h, int n, uint32_t *len)
{
    if (!(CTRL(n) & IN_FULL(n)) || !(CTRL(n) & 1)) {
        return false;
    }
    *len = COUNT(n * 2) & 0x7ff;
    CTRL(n) = (CTRL(n) & ~IN_FULL(n)) | BIT(26);
    return true;
}

static bool host_give(Hdc *h, int n, const void *data, uint32_t len)
{
    int idx = n * 2 + (n ? 0 : 1);

    if (!(CTRL(n) & OUT_EMPTY) || !(CTRL(n) & 1)) {
        return false;
    }
    memcpy(hdc_buf(h, n, !n), data, len);
    COUNT(idx) = (COUNT(idx) & 0x7ff) | len << 16;
    CTRL(n) = (CTRL(n) & ~OUT_EMPTY) | (n ? BIT(26) : BIT(27));
    return true;
}

static void host_done(Hdc *h, const HostStep *s)
{
    uint8_t *d = h->data;
    g_autofree char *msg = NULL;

    if (s->setup[0] == 0x80 && s->setup[3] == 1 && h->got >= 18) {
        msg = g_strdup_printf("%s: %02x%02x:%02x%02x", s->name, d[9], d[8], d[11], d[10]);
    } else if (s->setup[0] == 0x80 && s->setup[3] == 2) {
        h->config = d[5];
        for (uint32_t i = 0; i + 2 < h->got && d[i]; i += d[i]) {
            if (d[i + 1] == 5 && (d[i + 3] & 3) == 2) {
                *(d[i + 2] & 0x80 ? &h->bulk_in : &h->bulk_out) = d[i + 2] & 15;
            }
        }
        msg = g_strdup_printf("%s: %u of %u bytes, bulk in %d, bulk out %d", s->name, h->got, d[2] | d[3] << 8, h->bulk_in, h->bulk_out);
    } else if (s->setup[0] == 0x80 && s->setup[3] == 3) {
        g_autoptr(GString) text = g_string_new(NULL);
        for (uint32_t i = 2; i < h->got; i += 2) {
            g_string_append_c(text, d[i]);
        }
        msg = g_strdup_printf("%s: %s", s->name, text->str);
    } else {
        msg = g_strdup_printf("%s: ok", s->name);
    }
    host_say(h, msg);
    h->step++;
    h->phase = 0;
}

static void host_control(Hdc *h, const HostStep *s)
{
    uint32_t want = s->setup[6] | s->setup[7] << 8, len;
    bool in = s->setup[0] & 0x80;
    uint8_t setup[8];

    if (h->phase && (CTRL(0) & BIT(12))) {
        g_autofree char *msg = g_strdup_printf("%s: STALLED", s->name);
        host_say(h, msg);
        CTRL(0) &= ~BIT(12);
        h->step++;
        h->phase = 0;
        return;
    }
    switch (h->phase) {
    case 0:
        memcpy(setup, s->setup, 8);
        if (setup[0] == 0 && setup[1] == 9) {
            setup[2] = h->config;
        }
        if (host_give(h, 0, setup, 8)) {
            CTRL(0) &= ~BIT(27);
            R(0x204) |= BIT(27);
            h->got = 0;
            h->phase = !want ? 3 : in ? 1 : 2;
        }
        break;
    case 1:
        if (host_take(h, 0, &len)) {
            memcpy(h->data + h->got, hdc_buf(h, 0, false), MIN(len, sizeof(h->data) - h->got));
            h->got += len;
            if (len < 64 || h->got >= want) {
                h->phase = 4;
            }
        }
        break;
    case 2:
        if (host_give(h, 0, s->out, want)) {
            h->phase = 3;
        }
        break;
    case 3:
        if (host_take(h, 0, &len)) {
            host_done(h, s);
        }
        break;
    case 4:
        if (host_give(h, 0, s->out, 0)) {
            host_done(h, s);
        }
        break;
    }
}

static int host_can_read(void *opaque)
{
    Hdc *h = opaque;

    return sizeof(h->queue) - h->queued;
}

static void host_read(void *opaque, const uint8_t *buf, int size)
{
    Hdc *h = opaque;

    memcpy(h->queue + h->queued, buf, size);
    h->queued += size;
}

static void host_bridge(Hdc *h)
{
    uint32_t len = MIN(h->queued, 512);

    if (len && host_give(h, h->bulk_out, h->queue, len)) {
        h->queued -= len;
        memmove(h->queue, h->queue + len, h->queued);
        qemu_chr_fe_accept_input(&h->chr);
    }
    if (host_take(h, h->bulk_in, &len)) {
        qemu_chr_fe_write_all(&h->chr, hdc_buf(h, h->bulk_in, false), len);
    }
}

static void host_tick(void *opaque)
{
    Hdc *h = opaque;
    uint32_t len;

    if (h->step < 0) {
        if (++h->wait == 80) {
            host_say(h, "device attached, resetting the bus");
            R(0x204) |= BIT(29);
        } else if (h->wait == 160) {
            R(0x204) |= BIT(28);
        } else if (h->wait == 240) {
            h->step = 0;
        }
    } else if (h->step < ARRAY_SIZE(host_steps)) {
        host_control(h, &host_steps[h->step]);
    } else if (h->bulk_in && h->bulk_out && qemu_chr_fe_backend_connected(&h->chr)) {
        host_bridge(h);
    } else if (h->bulk_in && h->bulk_out) {
        if (!h->sent_line) {
            h->sent_line = host_give(h, h->bulk_out, "hello camera\n", 13);
        }
        if (host_take(h, h->bulk_in, &len)) {
            uint8_t *d = hdc_buf(h, h->bulk_in, false);
            for (uint32_t i = 0; i < len; i++) {
                if (d[i] == '\n' || h->line_len == sizeof(h->line) - 1) {
                    h->line[h->line_len] = 0;
                    fprintf(stderr, "USB-SERIAL| %s\n", h->line);
                    h->line_len = 0;
                } else if (d[i] != '\r') {
                    h->line[h->line_len++] = d[i];
                }
            }
        }
    }
    hdc_update(h);
    timer_mod(h->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 125000);
}

static uint64_t hdc_read(void *opaque, hwaddr addr, unsigned size)
{
    Hdc *h = opaque;

    return ldn_le_p(h->mem + addr, size);
}

static void hdc_command(Hdc *h, int n, uint32_t v)
{
    uint32_t c = CTRL(n);

    if (v & BIT(11)) {
        c &= ~(0x7c0000 | 0x3c03e | 0xc000);
        c |= (v >> 12 & 0x1f) << 18 | (v >> 23 & 3) << 1 | (v >> 25 & 1) << 3 | (v >> 26 & 3) << 4;
    }
    c &= ~((v >> 18 & 0x1f) << 26);
    if (v & BIT(0)) {
        c |= 1;
    }
    if (v & BIT(1)) {
        c &= ~1;
    }
    if (v & BIT(2)) {
        c = (c & ~(BIT(9) | BIT(11))) | BIT(10) | (n ? 0 : BIT(8));
    }
    if (v & BIT(3)) {
        c |= IN_FULL(n);
    }
    if (v & BIT(4)) {
        c |= OUT_EMPTY;
    }
    if (v & BIT(5)) {
        c |= BIT(12);
    }
    if (v & BIT(6)) {
        c &= ~BIT(12);
    }
    CTRL(n) = c;
}

static void hdc_write(void *opaque, hwaddr addr, uint64_t v, unsigned size)
{
    Hdc *h = opaque;

    if (addr >= 0x40 && addr < 0x80) {
        hdc_command(h, (addr - 0x40) / 4, v);
    } else if (addr == 0x204) {
        R(0x204) &= v | 0x00ffffff;
    } else if (addr == 0x000 && (v & BIT(2))) {
        memset(h->mem, 0, HDC_SIZE);
        timer_del(h->timer);
    } else if (addr != 0x00c) {
        stn_le_p(h->mem + addr, size, v);
        if (addr == 0x200 && !(v & (BIT(5) | BIT(16))) && (v & 0x38000000) == 0x38000000) {
            h->step = -1;
            h->phase = h->wait = h->bulk_in = h->bulk_out = h->line_len = 0;
            h->sent_line = false;
            timer_mod(h->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 125000);
        }
    }
    hdc_update(h);
}

static const MemoryRegionOps hdc_ops = {
    .read = hdc_read,
    .write = hdc_write,
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static void hdc_create(hwaddr addr, qemu_irq irq)
{
    Hdc *h = g_new0(Hdc, 1);

    h->irq = irq;
    h->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, host_tick, h);
    Chardev *port = qemu_chr_find("usbserial");
    if (port) {
        qemu_chr_fe_init(&h->chr, port, &error_abort);
        qemu_chr_fe_set_handlers(&h->chr, host_can_read, host_read, NULL, NULL, h, NULL, true);
    }
    memory_region_init_io(&h->mr, NULL, &hdc_ops, h, "f_usb20hdc", HDC_SIZE);
    memory_region_add_subregion(get_system_memory(), addr, &h->mr);
}
