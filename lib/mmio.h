#ifndef S64_MMIO_H
#define S64_MMIO_H

#include "../include/s64.h"

/* call once at emulator startup, after mem_init() */
void mmio_init(void);

/* true if addr falls inside the MMIO window -- memory.c checks this
 * before falling through to plain RAM access */
int mmio_in_range(u64 addr);

/* typed access, same shape as the mem_readN / mem_writeN functions in
 * memory.c -- called only when mmio_in_range() is true */
u8   mmio_read8(u64 addr);
u16  mmio_read16(u64 addr);
u32  mmio_read32(u64 addr);
u64  mmio_read64(u64 addr);
void mmio_write8(u64 addr, u8 val);
void mmio_write16(u64 addr, u16 val);
void mmio_write32(u64 addr, u32 val);
void mmio_write64(u64 addr, u64 val);

/* ─── host-side device driving (called from emu/main.c, a real
 * display frontend, or a test harness -- never from CPU code) ──── */

/* push one raw PS/2 set-1 scancode into the keyboard FIFO. Returns 0
 * on success, -1 if the FIFO is full (event dropped, same as real
 * hardware silently overflowing). Raises a pending IRQ. */
int  mmio_kbd_push(u8 scancode);

/* set absolute mouse position (clamped to current VGA_WIDTH/HEIGHT)
 * and button mask. Raises a pending IRQ. */
void mmio_mouse_set(u32 x, u32 y, u8 buttons);

/* attach a host file as the virtual HDD / CD-ROM backing store.
 * readonly=1 rejects DISK_CMD_WRITE with DISK_STATUS_ERROR instead of
 * touching the file (cdrom is always attached readonly, regardless of
 * flag). Call before the run loop; returns 0 on success, -1 if the
 * file can't be opened. Not reachable from guest code -- host only,
 * same category as mmio_kbd_push(). */
int mmio_disk_attach(const char *path, int readonly);
int mmio_cdrom_attach(const char *path);


int      mmio_vga_mode(void);      /* VGA_MODE_TEXT or VGA_MODE_FB */
u32      mmio_vga_width(void);
u32      mmio_vga_height(void);

/* text-over-graphics overlay -- real device state (VGA_CTRL_OVERLAY),
 * writable by guest code AND the host frontend through the same
 * functions, so both see one consistent piece of state. Defaults ON
 * at reset. */
int      mmio_vga_overlay(void);
void     mmio_vga_set_overlay(int on);
const u8 *mmio_vga_text_ptr(void); /* VGA_TEXT_SIZE bytes, read-only view */
const u8 *mmio_vga_fb_ptr(void);   /* width*height*4 bytes, ARGB8888, RO view */

/* pulled by cpu_step() between instructions -- returns 1 and fills
 * *cause if a device IRQ is pending. Non-destructive: does NOT clear
 * the pending flag, so if no handler is installed yet the IRQ stays
 * pending and is seen again next instruction (see docs/S64-devices.md
 * §7 -- a missing handler must never lose or fault on a device IRQ).
 * Call mmio_irq_ack() once the IRQ has actually been delivered. */
int  mmio_irq_poll(u8 *cause);
void mmio_irq_ack(void);

#endif /* S64_MMIO_H */
