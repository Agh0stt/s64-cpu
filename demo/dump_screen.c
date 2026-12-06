/* dump_screen.c -- headless screenshot tool. Boots a program, runs it
 * to idle (same run_until_idle pattern as tests/asm/tui_os_harness.c),
 * optionally feeds keystrokes, then dumps the raw VGA_TEXT cell buffer
 * (80x25 cells, 2 bytes/cell: char, attr) to stdout as binary so it can
 * be rasterized into an actual image on the host side.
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

static void run_until_idle(S64CPU *cpu, u64 n) {
    for (u64 i = 0; i < n && !cpu->halted; i++) cpu_step(cpu);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s program.x64 [scancode ...]\n", argv[0]); return 1; }

    if (mem_init()) return 1;
    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    if (loader_load(argv[1], &cpu)) { fprintf(stderr, "load failed\n"); return 1; }

    run_until_idle(&cpu, 3000);

    for (int i = 2; i < argc; i++) {
        int code = (int)strtol(argv[i], NULL, 0);
        mmio_kbd_push((u8)code);
        run_until_idle(&cpu, 3000);
    }

    const u8 *text = mmio_vga_text_ptr();
    fwrite(text, 1, VGA_TEXT_SIZE, stdout);

    fprintf(stderr, "[dump_screen] halted=%d instrs=%llu\n", cpu.halted,
            (unsigned long long)cpu.instrs);

    mem_free();
    return 0;
}
