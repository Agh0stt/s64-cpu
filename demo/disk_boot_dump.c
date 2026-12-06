/* disk_boot_dump.c -- headless test of the REAL disk-boot path: no OS
 * file staged into RAM at all. Only firmware (ROM) + a disk image
 * attached as the virtual HDD. Firmware itself is responsible for
 * reading the boot image off disk into RAM and jumping there.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../include/s64.h"
#include "../lib/cpu.h"
#include "../lib/memory.h"
#include "../lib/loader.h"
#include "../lib/mmio.h"

void cpu_syscall(S64CPU *cpu, u8 num) { (void)cpu; (void)num; }

static void dump_text(const char *tag) {
    const u8 *text = mmio_vga_text_ptr();
    char path[256];
    snprintf(path, sizeof(path), "/tmp/%s.bin", tag);
    FILE *f = fopen(path, "wb");
    fwrite(text, 1, VGA_TEXT_SIZE, f);
    fclose(f);
    fprintf(stderr, "[disk_boot] wrote %s\n", path);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s fw.x64 disk.img [scancode ...]\n", argv[0]);
        return 1;
    }
    const char *fw_path   = argv[1];
    const char *disk_path = argv[2];

    if (mem_init()) return 1;
    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    fprintf(stderr, "[disk_boot] power-on reset: pc=0x%016llx vector=0x%016llx\n",
            (unsigned long long)cpu.pc,
            (unsigned long long)mem_read64(MEM_RESET_VECTOR));

    if (mmio_disk_attach(disk_path, 0)) { fprintf(stderr, "disk attach failed\n"); return 1; }
    fprintf(stderr, "[disk_boot] disk attached: %s\n", disk_path);

    /* NOTE: no loader_load() of an OS file at all -- RAM starts
     * completely zeroed (calloc'd in mem_init). Nothing is staged. */
    if (loader_load_fw(fw_path, &cpu)) { fprintf(stderr, "firmware load failed\n"); return 1; }
    fprintf(stderr, "[disk_boot] firmware loaded, reset-vector=0x%016llx pc=0x%016llx\n",
            (unsigned long long)mem_read64(MEM_RESET_VECTOR),
            (unsigned long long)cpu.pc);

    /* Confirm the bootloader region is empty before firmware runs. */
    u8 probe[8];
    mem_read_buf(MEM_BOOT_BASE, probe, sizeof(probe));
    fprintf(stderr, "[disk_boot] boot RAM@0x%04llx before boot: %02x %02x %02x %02x %02x %02x %02x %02x (should be all zero)\n",
            (unsigned long long)MEM_BOOT_BASE,
            probe[0], probe[1], probe[2], probe[3], probe[4], probe[5], probe[6], probe[7]);

    for (int i = 0; i < 300 && !cpu.halted; i++) cpu_step(&cpu);
    fprintf(stderr, "[disk_boot] after 300 steps: pc=0x%016llx instrs=%llu\n",
            (unsigned long long)cpu.pc, (unsigned long long)cpu.instrs);

    mem_read_buf(MEM_BOOT_BASE, probe, sizeof(probe));
    fprintf(stderr, "[disk_boot] boot RAM@0x%04llx after boot:  %02x %02x %02x %02x %02x %02x %02x %02x (should hold the disk bootloader)\n",
            (unsigned long long)MEM_BOOT_BASE,
            probe[0], probe[1], probe[2], probe[3], probe[4], probe[5], probe[6], probe[7]);

    for (int i = 0; i < 3000 && !cpu.halted; i++) cpu_step(&cpu);
    fprintf(stderr, "[disk_boot] full boot: pc=0x%016llx instrs=%llu\n",
            (unsigned long long)cpu.pc, (unsigned long long)cpu.instrs);
    const u8 *screen = mmio_vga_text_ptr();
    fprintf(stderr, "[disk_boot] VGA row 0: ");
    for (int i = 0; i < 40; i++) fputc(screen[i * 2] ? screen[i * 2] : ' ', stderr);
    fputc('\n', stderr);
    dump_text("screen_diskboot");

    for (int i = 3; i < argc; i++) {
        int code = (int)strtol(argv[i], NULL, 0);
        mmio_kbd_push((u8)code);
        for (int j = 0; j < 3000 && !cpu.halted; j++) cpu_step(&cpu);
    }
    if (argc > 3) dump_text("screen_diskboot_interact");

    mem_free();
    return 0;
}
