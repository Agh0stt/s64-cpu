#include "mmio.h"
#include "memory.h"   /* mem_read_buf/mem_write_buf -- DMA target is guest RAM */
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

/* ─── block storage device state (DISK + CDROM) ──────────────────
 * one host FILE* each, opened by mmio_disk_attach()/mmio_cdrom_attach()
 * before the run loop starts. Transfers happen synchronously inside
 * the CMD register write -- see disk_do_cmd() below. */
typedef struct {
    FILE *fp;
    int   present;
    int   readonly;
    u64   lba;
    u32   count;
    u64   dma_addr;
    u8    status;
} BlockDev;

static BlockDev disk  = {0};
static BlockDev cdrom = {0};

static void blockdev_reset(BlockDev *d) {
    /* keep fp/present/readonly -- those are host attachment state,
     * not guest-visible registers -- only the register fields reset */
    d->lba = 0; d->count = 0; d->dma_addr = 0;
    d->status = d->present ? DISK_STATUS_PRESENT : 0;
}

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
    blockdev_reset(&disk);
    blockdev_reset(&cdrom);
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

/* ─── block storage: host attach + synchronous transfer ─────────── */

static int blockdev_attach(BlockDev *d, const char *path, int readonly) {
    d->fp = fopen(path, readonly ? "rb" : "r+b");
    if (!d->fp && !readonly) d->fp = fopen(path, "rb"); /* fall back to RO if no write perm */
    if (!d->fp) {
        fprintf(stderr, "mmio: cannot open '%s'\n", path);
        d->present = 0;
        return -1;
    }
    d->readonly = readonly;
    d->present  = 1;
    blockdev_reset(d);
    return 0;
}

int mmio_disk_attach(const char *path, int readonly)  { return blockdev_attach(&disk,  path, readonly); }
int mmio_cdrom_attach(const char *path)                { return blockdev_attach(&cdrom, path, 1); }

/* run one CMD -- synchronous, whole transfer happens here. DMA target
 * is guest RAM (mem_read_buf/mem_write_buf), source/dest on the host
 * side is d->fp at byte offset lba*SECTOR_SIZE. */
static void blockdev_do_cmd(BlockDev *d, u8 cmd) {
    if (!d->present) { d->status = DISK_STATUS_ERROR; return; }
    if (cmd == DISK_CMD_WRITE && d->readonly) { d->status = DISK_STATUS_PRESENT | DISK_STATUS_ERROR; return; }
    if (cmd != DISK_CMD_READ && cmd != DISK_CMD_WRITE) { d->status = DISK_STATUS_PRESENT | DISK_STATUS_ERROR; return; }

    u64 nbytes = (u64)d->count * STORAGE_SECTOR_SIZE;
    if (nbytes == 0) { d->status = DISK_STATUS_PRESENT; return; }

    u8 *buf = malloc(nbytes);
    if (!buf) { d->status = DISK_STATUS_PRESENT | DISK_STATUS_ERROR; return; }

    if (fseek(d->fp, (long)(d->lba * STORAGE_SECTOR_SIZE), SEEK_SET) != 0) {
        d->status = DISK_STATUS_PRESENT | DISK_STATUS_ERROR;
        free(buf); return;
    }

    if (cmd == DISK_CMD_READ) {
        size_t got = fread(buf, 1, nbytes, d->fp);
        if (got < nbytes) memset(buf + got, 0, nbytes - got); /* short read past EOF -- zero-fill, like an empty sector */
        if (mem_write_buf(d->dma_addr, buf, nbytes)) {
            d->status = DISK_STATUS_PRESENT | DISK_STATUS_ERROR; /* bad DMA address */
            free(buf); return;
        }
    } else { /* DISK_CMD_WRITE */
        if (mem_read_buf(d->dma_addr, buf, nbytes)) {
            d->status = DISK_STATUS_PRESENT | DISK_STATUS_ERROR; /* bad DMA address */
            free(buf); return;
        }
        if (fwrite(buf, 1, nbytes, d->fp) != nbytes) {
            d->status = DISK_STATUS_PRESENT | DISK_STATUS_ERROR;
            free(buf); return;
        }
        fflush(d->fp);
    }
    free(buf);
    d->status = DISK_STATUS_PRESENT; /* success, not busy, no error */
}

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
    if (addr == DISK_STATUS)  return disk.status;
    if (addr == CDROM_STATUS) return cdrom.status;
    return 0;
}

static void write8_reg(u64 addr, u8 val) {
    if (addr == DISK_CMD)  { blockdev_do_cmd(&disk,  val); return; }
    if (addr == CDROM_CMD) { blockdev_do_cmd(&cdrom, val); return; }
    (void)addr; (void)val;
    /* every other byte-register in the spec is read-only from
     * software; writes are silently ignored, same as writing a
     * read-only real hardware register -- no fault, per keeping
     * devices simple */
}

static u32 read32_reg(u64 addr) {
    if (addr == VGA_CTRL_MODE)   return vga_mode;
    if (addr == VGA_CTRL_WIDTH)  return vga_width;
    if (addr == VGA_CTRL_HEIGHT) return vga_height;
    if (addr == VGA_CTRL_BPP)    return 32;
    if (addr == VGA_CTRL_OVERLAY) return vga_overlay;
    if (addr == MOUSE_X) return mouse_x;
    if (addr == MOUSE_Y) return mouse_y;
    if (addr == DISK_COUNT)  return disk.count;
    if (addr == CDROM_COUNT) return cdrom.count;
    return 0;
}

static void write32_reg(u64 addr, u32 val) {
    if (addr == VGA_CTRL_MODE) {
        vga_mode = (val == VGA_MODE_FB) ? VGA_MODE_FB : VGA_MODE_TEXT;
    }
    if (addr == VGA_CTRL_OVERLAY) {
        vga_overlay = val ? VGA_OVERLAY_ON : VGA_OVERLAY_OFF;
    }
    if (addr == DISK_COUNT)  disk.count  = val;
    if (addr == CDROM_COUNT) cdrom.count = val;
    /* WIDTH/HEIGHT/BPP/MOUSE_X/MOUSE_Y are read-only; ignored */
}

/* LBA and DMA_ADDR are the only u64-wide guest-writable registers in
 * the MMIO space -- everything else is u8/u32 -- so they get their
 * own dedicated path instead of being decomposed into two 32-bit
 * halves through read32_reg/write32_reg. */
static int read64_reg(u64 addr, u64 *out) {
    if (addr == DISK_LBA)       { *out = disk.lba;       return 1; }
    if (addr == DISK_DMA_ADDR)  { *out = disk.dma_addr;  return 1; }
    if (addr == CDROM_LBA)      { *out = cdrom.lba;      return 1; }
    if (addr == CDROM_DMA_ADDR) { *out = cdrom.dma_addr; return 1; }
    return 0;
}

static int write64_reg(u64 addr, u64 val) {
    if (addr == DISK_LBA)       { disk.lba       = val; return 1; }
    if (addr == DISK_DMA_ADDR)  { disk.dma_addr  = val; return 1; }
    if (addr == CDROM_LBA)      { cdrom.lba      = val; return 1; }
    if (addr == CDROM_DMA_ADDR) { cdrom.dma_addr = val; return 1; }
    return 0;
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
        addr == MOUSE_X || addr == MOUSE_Y ||
        addr == DISK_COUNT || addr == CDROM_COUNT)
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
        addr == MOUSE_X || addr == MOUSE_Y ||
        addr == DISK_COUNT || addr == CDROM_COUNT) {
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
    u64 v;
    if (read64_reg(addr, &v)) return v;
    return (u64)mmio_read32(addr) | ((u64)mmio_read32(addr + 4) << 32);
}
void mmio_write64(u64 addr, u64 val) {
    if (write64_reg(addr, val)) return;
    mmio_write32(addr, (u32)val);
    mmio_write32(addr + 4, (u32)(val >> 32));
}
