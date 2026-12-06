#include <stdio.h>
#include "../include/s64.h"
#include "../lib/cpu.h"
#include "../lib/memory.h"
#include "../lib/mmio.h"
void cpu_syscall(S64CPU *c, u8 n){(void)c;(void)n;}
int main(void){
    if (mem_init()) return 1;
    if (mmio_disk_attach("/tmp/disk.img", 0)) return 1;
    mmio_write64(DISK_LBA, 0);
    mmio_write32(DISK_COUNT, 1);
    mmio_write64(DISK_DMA_ADDR, 0xFFFFFFFFFFFFFFFFULL); /* garbage DMA target */
    mmio_write8(DISK_CMD, DISK_CMD_READ);
    fprintf(stderr, "status = 0x%02x (should have ERROR bit set, not silently 'succeed')\n", mmio_read8(DISK_STATUS));
    return 0;
}
