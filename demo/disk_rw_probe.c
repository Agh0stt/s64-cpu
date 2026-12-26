#include <stdio.h>
#include <stdlib.h>
#include "../include/s64.h"
#include "../lib/cpu.h"
#include "../lib/memory.h"
#include "../lib/loader.h"
#include "../lib/mmio.h"

void cpu_syscall(S64CPU *cpu, u8 num) { (void)cpu; (void)num; }

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s prog.x64 disk.img\n", argv[0]); return 1; }
    if (mem_init()) return 1;
    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    cpu.pc = MEM_RAM_BASE; /* skip firmware/ROM for this micro-test, run directly */
    if (loader_load(argv[1], &cpu)) return 1;
    if (mmio_disk_attach(argv[2], 0)) { fprintf(stderr, "disk attach failed\n"); return 1; }

    for (int i = 0; i < 2000 && !cpu.halted; i++) cpu_step(&cpu);
    fprintf(stderr, "halted=%d instrs=%llu fault=%d pc=0x%llx\n",
            cpu.halted, (unsigned long long)cpu.instrs, cpu.fault,
            (unsigned long long)cpu.pc);

    u8 ram_byte;
    mem_read_buf(0x9000, &ram_byte, 1);
    fprintf(stderr, "RAM@0x9000 after test (should be 0xAB, proving disk readback worked): 0x%02x\n", ram_byte);

    mem_free();

    /* independently verify sector 2 of the disk file itself now holds 0xAB */
    FILE *f = fopen(argv[2], "rb");
    fseek(f, 2 * 512, SEEK_SET);
    u8 disk_byte;
    fread(&disk_byte, 1, 1, f);
    fclose(f);
    fprintf(stderr, "disk.img sector 2 byte 0 (should also be 0xAB, proving the WRITE actually hit the file): 0x%02x\n", disk_byte);

    return 0;
}
