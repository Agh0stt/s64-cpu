#include "mmio.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* ─── device state ────────────────────────────────────────────── */

static u8  vga_text[VGA_TEXT_SIZE];
static u32 vga_mode   = VGA_MODE_TEXT;
static u32 vga_width  = VGA_FB_DEFAULT_W;
static u32 vga_height = VGA_FB_DEFAULT_H;
static u8  *vga_fb = NULL; /* allocated in mmio_init(), width*height*4 */
/* text-over-graphics overlay: whether the text buffer should be drawn
 * on top of the framebuffer while VGA_MODE=FB. This is real, guest-
 * writable device state (VGA_CTRL_OVERLAY) -- not just a host/frontend
 * viewing toggle -- so a program can turn its own debug HUD on/off.
 * Defaults ON at reset (see docs/S64-devices.md §3). */
static u32 vga_overlay = VGA_OVERLAY_ON;

static u8  kbd_fifo[KBD_FIFO_DEPTH];
static int kbd_head = 0, kbd_tail = 0, kbd_count = 0;

static u32 mouse_x = 0, mouse_y = 0;
static u8  mouse_buttons = 0;
static int mouse_event_pending = 0;

/* single-slot IRQ latch -- if both keyboard and mouse fire before the
 * handler polls, the second one waits its turn rather than being lost
 * (checked again once the first is delivered and cleared) */
static int irq_latched = 0;
static u8  irq_cause_latched = 0;

void mmio_init(void) {
    memset(vga_text, 0, sizeof(vga_text));
    vga_mode   = VGA_MODE_TEXT;
    vga_width  = VGA_FB_DEFAULT_W;
    vga_height = VGA_FB_DEFAULT_H;
    vga_overlay = VGA_OVERLAY_ON;
    if (!vga_fb) vga_fb = calloc(1, VGA_FB_MAX_SIZE);
    kbd_head = kbd_tail = kbd_count = 0;
    mouse_x = mouse_y = 0;
    mouse_buttons = 0;
    mouse_event_pending = 0;
    irq_latched = 0;
    irq_cause_latched = 0;
}

int mmio_in_range(u64 addr) {
    return addr >= MEM_MMIO_BASE && addr < MEM_MMIO_BASE + MEM_MMIO_SIZE;
}

/* ─── raise/poll IRQ ──────────────────────────────────────────── */
static void raise_irq(u8 cause) {
    /* if one's already latched and unread, don't clobber it -- the
     * new event just waits (still reflected in its own status bit,
     * e.g. mouse coords are already updated even if the IRQ itself
     * hasn't been delivered yet) */
    if (!irq_latched) {
        irq_latched = 1;
        irq_cause_latched = cause;
    }
}

int mmio_irq_poll(u8 *cause) {
    if (!irq_latched) return 0;
    *cause = irq_cause_latched;
    return 1; /* non-destructive -- see mmio.h */
}

void mmio_irq_ack(void) {
    irq_latched = 0;
    irq_cause_latched = 0;
}

/* ─── host-side device driving ───────────────────────────────── */
int mmio_kbd_push(u8 scancode) {
    if (kbd_count >= KBD_FIFO_DEPTH) return -1; /* FIFO full, drop */
    kbd_fifo[kbd_tail] = scancode;
    kbd_tail = (kbd_tail + 1) % KBD_FIFO_DEPTH;
    kbd_count++;
    raise_irq(IRQ_CAUSE_KBD);
    return 0;
}

void mmio_mouse_set(u32 x, u32 y, u8 buttons) {
    if (x >= vga_width)  x = vga_width  ? vga_width  - 1 : 0;
    if (y >= vga_height) y = vga_height ? vga_height - 1 : 0;
    mouse_x = x;
    mouse_y = y;
    mouse_buttons = buttons;
    mouse_event_pending = 1;
    raise_irq(IRQ_CAUSE_MOUSE);
}

int mmio_vga_mode(void)      { return (int)vga_mode; }
u32 mmio_vga_width(void)     { return vga_width; }
u32 mmio_vga_height(void)    { return vga_height; }
const u8 *mmio_vga_text_ptr(void) { return vga_text; }
const u8 *mmio_vga_fb_ptr(void)   { return vga_fb; }

/* overlay state -- readable/writable by both the guest (via
 * VGA_CTRL_OVERLAY, below) and the host frontend (the O key just
 * calls mmio_vga_set_overlay(), same as if the guest wrote the
 * register itself -- one shared piece of state, not two). */
int  mmio_vga_overlay(void) { return (int)vga_overlay; }
void mmio_vga_set_overlay(int on) { vga_overlay = on ? VGA_OVERLAY_ON : VGA_OVERLAY_OFF; }

/* ─── byte-level read/write dispatch ─────────────────────────── */

static u8 read8_reg(u64 addr) {
    if (addr == KBD_STATUS) {
        return kbd_count > 0 ? 1 : 0;
    }
    if (addr == KBD_DATA) {
        if (kbd_count == 0) return 0;
        u8 v = kbd_fifo[kbd_head];
        kbd_head = (kbd_head + 1) % KBD_FIFO_DEPTH;
        kbd_count--;
        return v;
    }
    if (addr == MOUSE_STATUS) {
        u8 v = mouse_event_pending ? 1 : 0;
        mouse_event_pending = 0;
        return v;
    }
    if (addr == MOUSE_BUTTONS) return mouse_buttons;
    if (addr == IRQ_CAUSE_REG) {
        /* reading this directly (outside the IRQ handler path) also
         * clears the latch -- same "read clears" contract as §7 */
        u8 c = irq_cause_latched;
        irq_latched = 0;
        irq_cause_latched = 0;
        return c;
    }
    return 0;
}

static void write8_reg(u64 addr, u8 val) {
    (void)addr; (void)val;
    /* every byte-register in the spec is read-only from software;
     * writes are silently ignored, same as writing a read-only real
     * hardware register -- no fault, per keeping devices simple */
}

static u32 read32_reg(u64 addr) {
    if (addr == VGA_CTRL_MODE)   return vga_mode;
    if (addr == VGA_CTRL_WIDTH)  return vga_width;
    if (addr == VGA_CTRL_HEIGHT) return vga_height;
    if (addr == VGA_CTRL_BPP)    return 32;
    if (addr == VGA_CTRL_OVERLAY) return vga_overlay;
    if (addr == MOUSE_X) return mouse_x;
    if (addr == MOUSE_Y) return mouse_y;
    return 0;
}

static void write32_reg(u64 addr, u32 val) {
    if (addr == VGA_CTRL_MODE) {
        vga_mode = (val == VGA_MODE_FB) ? VGA_MODE_FB : VGA_MODE_TEXT;
    }
    if (addr == VGA_CTRL_OVERLAY) {
        vga_overlay = val ? VGA_OVERLAY_ON : VGA_OVERLAY_OFF;
    }
    /* WIDTH/HEIGHT/BPP/MOUSE_X/MOUSE_Y are read-only; ignored */
}

u8 mmio_read8(u64 addr) {
    if (addr >= VGA_TEXT_BASE && addr < VGA_TEXT_BASE + VGA_TEXT_SIZE)
        return vga_text[addr - VGA_TEXT_BASE];
    if (addr >= VGA_FB_BASE && addr < VGA_FB_BASE + VGA_FB_MAX_SIZE)
        return vga_fb[addr - VGA_FB_BASE];
    return read8_reg(addr);
}

void mmio_write8(u64 addr, u8 val) {
    if (addr >= VGA_TEXT_BASE && addr < VGA_TEXT_BASE + VGA_TEXT_SIZE) {
        vga_text[addr - VGA_TEXT_BASE] = val;
        return;
    }
    if (addr >= VGA_FB_BASE && addr < VGA_FB_BASE + VGA_FB_MAX_SIZE) {
        vga_fb[addr - VGA_FB_BASE] = val;
        return;
    }
    write8_reg(addr, val);
}

u16 mmio_read16(u64 addr) {
    return (u16)mmio_read8(addr) | ((u16)mmio_read8(addr + 1) << 8);
}
void mmio_write16(u64 addr, u16 val) {
    mmio_write8(addr, val & 0xFF);
    mmio_write8(addr + 1, (val >> 8) & 0xFF);
}

u32 mmio_read32(u64 addr) {
    if ((addr >= VGA_CTRL_BASE && addr < VGA_CTRL_BASE + 40) ||
        addr == MOUSE_X || addr == MOUSE_Y)
        return read32_reg(addr);
    if (addr >= VGA_FB_BASE && addr < VGA_FB_BASE + VGA_FB_MAX_SIZE) {
        u32 off = (u32)(addr - VGA_FB_BASE);
        return (u32)vga_fb[off] | ((u32)vga_fb[off+1] << 8) |
               ((u32)vga_fb[off+2] << 16) | ((u32)vga_fb[off+3] << 24);
    }
    return (u32)mmio_read8(addr) | ((u32)mmio_read8(addr+1) << 8) |
           ((u32)mmio_read8(addr+2) << 16) | ((u32)mmio_read8(addr+3) << 24);
}

void mmio_write32(u64 addr, u32 val) {
    if ((addr >= VGA_CTRL_BASE && addr < VGA_CTRL_BASE + 40) ||
        addr == MOUSE_X || addr == MOUSE_Y) {
        write32_reg(addr, val);
        return;
    }
    if (addr >= VGA_FB_BASE && addr < VGA_FB_BASE + VGA_FB_MAX_SIZE) {
        u32 off = (u32)(addr - VGA_FB_BASE);
        vga_fb[off]   = val & 0xFF;
        vga_fb[off+1] = (val >> 8) & 0xFF;
        vga_fb[off+2] = (val >> 16) & 0xFF;
        vga_fb[off+3] = (val >> 24) & 0xFF;
        return;
    }
    mmio_write8(addr, val & 0xFF);
    mmio_write8(addr+1, (val>>8)&0xFF);
    mmio_write8(addr+2, (val>>16)&0xFF);
    mmio_write8(addr+3, (val>>24)&0xFF);
}

u64 mmio_read64(u64 addr) {
    return (u64)mmio_read32(addr) | ((u64)mmio_read32(addr + 4) << 32);
}
void mmio_write64(u64 addr, u64 val) {
    mmio_write32(addr, (u32)val);
    mmio_write32(addr + 4, (u32)(val >> 32));
}
