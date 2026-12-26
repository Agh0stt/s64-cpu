/* boot_dump.c -- headless firmware boot shortcut: an OS image is staged
 * in RAM, then firmware is loaded and its entry is installed in the
 * reset vector. The CPU follows that vector, runs firmware POST + jump,
 * then continues into the staged image. Dumps VGA text at checkpoints.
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
    fprintf(stderr, "[boot_dump] wrote %s\n", path);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s os.x64 fw.x64 [scancode ...]\n", argv[0]);
        return 1;
    }
    const char *os_path = argv[1];
    const char *fw_path = argv[2];

    if (mem_init()) return 1;
    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    fprintf(stderr, "[boot_dump] cold reset: pc=0x%016llx reset-vector=0x%016llx\n",
            (unsigned long long)cpu.pc,
            (unsigned long long)mem_read64(MEM_RESET_VECTOR));

    /* stage the OS in RAM first (like a disk image being present) --
     * this also sets cpu.pc = OS entry, which is WRONG for a cold
     * boot, so firmware loads after and corrects it. */
    if (loader_load(os_path, &cpu)) { fprintf(stderr, "OS load failed\n"); return 1; }
    fprintf(stderr, "[boot_dump] after staging OS: pc=0x%016llx (still OS entry, not yet corrected)\n",
            (unsigned long long)cpu.pc);

    /* Loading firmware updates the reset vector and resets through it. */
    if (loader_load_fw(fw_path, &cpu)) { fprintf(stderr, "firmware load failed\n"); return 1; }
    fprintf(stderr, "[boot_dump] after firmware load: pc=0x%016llx reset-vector=0x%016llx\n",
            (unsigned long long)cpu.pc,
            (unsigned long long)mem_read64(MEM_RESET_VECTOR));

    /* run firmware's POST sequence -- small, so a modest step budget
     * is enough to capture it having written the banner but not yet
     * jumped (for the mid-firmware snapshot) */
    for (int i = 0; i < 120 && !cpu.halted; i++) cpu_step(&cpu);
    fprintf(stderr, "[boot_dump] after 120 steps: pc=0x%016llx instrs=%llu\n",
            (unsigned long long)cpu.pc, (unsigned long long)cpu.instrs);
    dump_text("screen_fw_post");

    /* keep running through the JMP into RAM and the OS boot itself */
    for (int i = 0; i < 3000 && !cpu.halted; i++) cpu_step(&cpu);
    fprintf(stderr, "[boot_dump] after full boot: pc=0x%016llx instrs=%llu halted=%d\n",
            (unsigned long long)cpu.pc, (unsigned long long)cpu.instrs, cpu.halted);
    dump_text("screen_os_boot");

    for (int i = 3; i < argc; i++) {
        int code = (int)strtol(argv[i], NULL, 0);
        mmio_kbd_push((u8)code);
        for (int j = 0; j < 3000 && !cpu.halted; j++) cpu_step(&cpu);
    }
    if (argc > 3) dump_text("screen_os_interact");

    mem_free();
    return 0;
}
