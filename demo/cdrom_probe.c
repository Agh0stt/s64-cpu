#include <stdio.h>
#include "../include/s64.h"
#include "../lib/cpu.h"
#include "../lib/memory.h"
#include "../lib/loader.h"
#include "../lib/mmio.h"

void cpu_syscall(S64CPU *cpu, u8 num) { (void)cpu; (void)num; }

int main(int argc, char **argv) {
    if (mem_init()) return 1;
    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    cpu.pc = MEM_RAM_BASE;
    if (loader_load(argv[1], &cpu)) return 1;
    if (mmio_cdrom_attach(argv[2])) { fprintf(stderr, "cdrom attach failed\n"); return 1; }

    for (int i = 0; i < 2000 && !cpu.halted; i++) cpu_step(&cpu);
    fprintf(stderr, "halted=%d fault=%d\n", cpu.halted, cpu.fault);

    u8 buf[2];
    mem_read_buf(0x9010, buf, 2);
    fprintf(stderr, "CDROM_STATUS after READ  = 0x%02x (bit0=PRESENT expected)\n", buf[0]);
    fprintf(stderr, "CDROM_STATUS after WRITE = 0x%02x (bit2=ERROR expected, write must be rejected)\n", buf[1]);
    return 0;
}
