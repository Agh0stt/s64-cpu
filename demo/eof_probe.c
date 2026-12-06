#include <stdio.h>
#include "../include/s64.h"
#include "../lib/cpu.h"
#include "../lib/memory.h"
#include "../lib/loader.h"
#include "../lib/mmio.h"
void cpu_syscall(S64CPU *cpu, u8 num) { (void)cpu; (void)num; }
int main(void) {
    if (mem_init()) return 1;
    if (mmio_disk_attach("/tmp/tiny.img", 0)) return 1;
    /* directly poke registers via mmio write functions to bypass asm for a quick edge-case check */
    mmio_write64(DISK_LBA, 0);
    mmio_write32(DISK_COUNT, 2);      /* 1024 bytes requested, file only has 100 */
    mmio_write64(DISK_DMA_ADDR, 0x9000);
    mmio_write8(DISK_CMD, DISK_CMD_READ);
    u8 status = mmio_read8(DISK_STATUS);
    fprintf(stderr, "status after short-file READ = 0x%02x (should be 0x01, no crash)\n", status);
    u8 buf[110];
    mem_read_buf(0x9000, buf, 110);
    fprintf(stderr, "byte[0]=0x%02x (file data) byte[99]=0x%02x (file data) byte[105]=0x%02x (should be 0x00, zero-filled past EOF)\n",
            buf[0], buf[99], buf[105]);
    return 0;
}
