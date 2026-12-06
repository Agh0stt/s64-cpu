/* mmio_test_harness.c — runs mmio_test.x64 to completion, injecting a
 * host-side keypress after a few thousand cycles (simulating "the user
 * pressed a key a moment later"), then verifies VGA text, framebuffer,
 * and keyboard MMIO all worked end to end. */
#include <stdio.h>
#include <string.h>
#include "../../include/s64.h"
#include "../../lib/cpu.h"
#include "../../lib/memory.h"
#include "../../lib/loader.h"
#include "../../lib/mmio.h"

void cpu_syscall(S64CPU *cpu, u8 num) { (void)cpu; (void)num; }

int main(void) {
    if (mem_init()) return 1;

    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    if (loader_load("tests/asm/mmio_test.x64", &cpu)) {
        fprintf(stderr, "load failed\n");
        return 1;
    }

    int injected = 0;
    u64 steps = 0;
    const u64 MAX_STEPS = 1000000;

    while (!cpu.halted && steps < MAX_STEPS) {
        /* inject the keypress well after boot, proving the CPU was
         * genuinely polling/blocked on KBD_STATUS, not racing ahead */
        if (!injected && steps == 5000) {
            mmio_kbd_push(0x1E); /* PS/2 set-1 scancode for 'A' */
            injected = 1;
            printf("[harness] injected scancode 0x1E at step %llu\n",
                   (unsigned long long)steps);
        }
        if (cpu_step(&cpu) != 0) break;
        steps++;
    }

    printf("[harness] halted=%d steps=%llu R5(scancode)=0x%02llx\n",
           cpu.halted, (unsigned long long)steps,
           (unsigned long long)(cpu.regs[5] & 0xFF));

    /* ── verify VGA text buffer ── "HI" at cell (0,0),(0,1) ──────── */
    const u8 *text = mmio_vga_text_ptr();
    printf("[harness] VGA text cell0 char=0x%02x attr=0x%02x  "
           "cell1 char=0x%02x attr=0x%02x\n",
           text[0], text[1], text[2], text[3]);

    /* ── verify framebuffer mode switch + pixel ──────────────────── */
    printf("[harness] VGA mode=%d (1=framebuffer)\n", mmio_vga_mode());
    const u8 *fb = mmio_vga_fb_ptr();
    printf("[harness] fb pixel(0,0) bytes = %02x %02x %02x %02x\n",
           fb[0], fb[1], fb[2], fb[3]);

    /* ── pass/fail summary ───────────────────────────────────────── */
    int ok = 1;
    if (text[0] != 'H' || text[2] != 'I') { printf("FAIL: VGA text\n"); ok = 0; }
    if (mmio_vga_mode() != VGA_MODE_FB)   { printf("FAIL: VGA mode switch\n"); ok = 0; }
    if (fb[0] != 0xFF)                    { printf("FAIL: framebuffer pixel\n"); ok = 0; }
    if ((cpu.regs[5] & 0xFF) != 0x1E)     { printf("FAIL: keyboard scancode\n"); ok = 0; }
    if (!cpu.halted)                       { printf("FAIL: CPU never halted\n"); ok = 0; }

    printf(ok ? "\n=== ALL CHECKS PASSED ===\n" : "\n=== FAILED ===\n");
    return ok ? 0 : 1;
}
