#include "memory.h"
#include "mmio.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* flat memory — one big array for the emulator */
#define MEM_SIZE    (256 * 1024 * 1024)   /* 256MB emulated RAM */
#define FW_ROM_SIZE (128 * 1024)          /* matches MEM_FW_BASE comment */

static u8 *mem_data = NULL;
static u8 fw_rom[FW_ROM_SIZE];

int mem_init(void) {
    mem_data = calloc(1, MEM_SIZE);
    if (!mem_data) {
        fprintf(stderr, "s64emu: failed to allocate memory\n");
        return -1;
    }
    memset(fw_rom, 0, sizeof(fw_rom));
    mmio_init();
    /* Power-on reset vector points into the firmware ROM. A firmware
     * image may replace this with its declared SXF entry when loaded. */
    mem_write64(MEM_RESET_VECTOR, MEM_FW_BASE);
    return 0;
}

void mem_free(void) {
    free(mem_data);
    mem_data = NULL;
}

/* firmware ROM lives way up near the top of the 64-bit address space
 * (MEM_FW_BASE) -- nowhere near the flat RAM array -- so it gets its
 * own small backing store and its own range check, same shape as
 * mmio_in_range()/MEM_MMIO_BASE. */
static int fw_in_range(u64 addr) {
    /* MEM_FW_BASE + FW_ROM_SIZE wraps to 0 in u64 arithmetic (ROM sits
     * exactly at the top of the 64-bit address space), so there's no
     * upper bound to check beyond addr itself already being <= UINT64_MAX. */
    return addr >= MEM_FW_BASE;
}

int mem_load_fw_buf(u64 addr, const u8 *buf, u64 size) {
    if (!fw_in_range(addr) || !fw_in_range(addr + size - 1)) {
        fprintf(stderr, "s64emu: firmware image out of ROM range\n");
        return -1;
    }
    memcpy(fw_rom + (addr - MEM_FW_BASE), buf, size);
    return 0;
}

/* bounds check */
static int mem_check(u64 addr, u64 size) {
    /* addr + size can overflow u64 for a huge addr (e.g. a garbage DMA
     * target), wrapping back into [0, MEM_SIZE) and passing a naive
     * check -- caught this via the disk DMA-address error path, not
     * some theoretical case, so check addr itself first. */
    if (addr >= MEM_SIZE || size > MEM_SIZE - addr) {
        fprintf(stderr, "s64emu: bad address 0x%016llx\n",
                (unsigned long long)addr);
        return -1;
    }
    return 0;
}

/* ─── raw byte access ─────────────────────────────────────────── */
int mem_write_buf(u64 addr, const u8 *buf, u64 size) {
    if (mem_check(addr, size)) return -1;
    memcpy(mem_data + addr, buf, size);
    return 0;
}

int mem_read_buf(u64 addr, u8 *buf, u64 size) {
    if (mem_check(addr, size)) return -1;
    memcpy(buf, mem_data + addr, size);
    return 0;
}

/* little-endian read of `size` bytes (1/2/4/8) straight out of the ROM
 * backing store -- shared by all four fw-range read cases below */
static u64 fw_read_le(u64 addr, int size) {
    const u8 *p = fw_rom + (addr - MEM_FW_BASE);
    u64 v = 0;
    for (int i = 0; i < size; i++) v |= (u64)p[i] << (8 * i);
    return v;
}

/* ─── little-endian typed reads ───────────────────────────────── */
u8 mem_read8(u64 addr) {
    if (mmio_in_range(addr)) return mmio_read8(addr);
    if (fw_in_range(addr)) return (u8)fw_read_le(addr, 1);
    if (mem_check(addr, 1)) return 0;
    return mem_data[addr];
}

u16 mem_read16(u64 addr) {
    if (mmio_in_range(addr)) return mmio_read16(addr);
    if (fw_in_range(addr)) return (u16)fw_read_le(addr, 2);
    if (mem_check(addr, 2)) return 0;
    return (u16)mem_data[addr]
         | (u16)mem_data[addr+1] << 8;
}

u32 mem_read32(u64 addr) {
    if (mmio_in_range(addr)) return mmio_read32(addr);
    if (fw_in_range(addr)) return (u32)fw_read_le(addr, 4);
    if (mem_check(addr, 4)) return 0;
    return (u32)mem_data[addr]
         | (u32)mem_data[addr+1] << 8
         | (u32)mem_data[addr+2] << 16
         | (u32)mem_data[addr+3] << 24;
}

u64 mem_read64(u64 addr) {
    if (mmio_in_range(addr)) return mmio_read64(addr);
    if (fw_in_range(addr)) return fw_read_le(addr, 8);
    if (mem_check(addr, 8)) return 0;
    return (u64)mem_data[addr]
         | (u64)mem_data[addr+1] << 8
         | (u64)mem_data[addr+2] << 16
         | (u64)mem_data[addr+3] << 24
         | (u64)mem_data[addr+4] << 32
         | (u64)mem_data[addr+5] << 40
         | (u64)mem_data[addr+6] << 48
         | (u64)mem_data[addr+7] << 56;
}

/* ─── little-endian typed writes ──────────────────────────────── */
/* ROM is read-only to guest code -- writes into the fw range are
 * silently dropped, same as real hardware ignoring a write to ROM. */
void mem_write8(u64 addr, u8 val) {
    if (mmio_in_range(addr)) { mmio_write8(addr, val); return; }
    if (fw_in_range(addr)) return;
    if (mem_check(addr, 1)) return;
    mem_data[addr] = val;
}

void mem_write16(u64 addr, u16 val) {
    if (mmio_in_range(addr)) { mmio_write16(addr, val); return; }
    if (fw_in_range(addr)) return;
    if (mem_check(addr, 2)) return;
    mem_data[addr]   = val & 0xFF;
    mem_data[addr+1] = (val >> 8) & 0xFF;
}

void mem_write32(u64 addr, u32 val) {
    if (mmio_in_range(addr)) { mmio_write32(addr, val); return; }
    if (fw_in_range(addr)) return;
    if (mem_check(addr, 4)) return;
    mem_data[addr]   = val & 0xFF;
    mem_data[addr+1] = (val >> 8)  & 0xFF;
    mem_data[addr+2] = (val >> 16) & 0xFF;
    mem_data[addr+3] = (val >> 24) & 0xFF;
}

void mem_write64(u64 addr, u64 val) {
    if (mmio_in_range(addr)) { mmio_write64(addr, val); return; }
    if (fw_in_range(addr)) return;
    if (mem_check(addr, 8)) return;
    mem_data[addr]   = val & 0xFF;
    mem_data[addr+1] = (val >> 8)  & 0xFF;
    mem_data[addr+2] = (val >> 16) & 0xFF;
    mem_data[addr+3] = (val >> 24) & 0xFF;
    mem_data[addr+4] = (val >> 32) & 0xFF;
    mem_data[addr+5] = (val >> 40) & 0xFF;
    mem_data[addr+6] = (val >> 48) & 0xFF;
    mem_data[addr+7] = (val >> 56) & 0xFF;
}

/* ─── hex dump (debug) ────────────────────────────────────────── */
void mem_dump(u64 addr, u64 size) {
    u64 i;
    for (i = 0; i < size; i++) {
        if (i % 16 == 0) printf("\n%016llx: ", (unsigned long long)(addr + i));
        printf("%02x ", mem_read8(addr + i));
    }
    printf("\n");
}
