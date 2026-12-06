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

    printf("[harness] overlay at reset = %d (expect 1, ON by default)\n",
           mmio_vga_overlay());
    int ok = 1;
    if (mmio_vga_overlay() != 1) { printf("FAIL: overlay not ON at reset\n"); ok = 0; }

    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    if (loader_load("tests/asm/guest_overlay_toggle.x64", &cpu)) {
        fprintf(stderr, "load failed\n"); return 1;
    }

    int injected = 0;
    u64 steps = 0;
    const u64 MAX_STEPS = 2000000;

    while (!cpu.halted && steps < MAX_STEPS) {
        if (!injected && steps == 5000) {
            mmio_kbd_push(0x1E);
            injected = 1;
            printf("[harness] injected keypress at step %llu -- overlay "
                   "still %d before guest reacts\n",
                   (unsigned long long)steps, mmio_vga_overlay());
        }
        if (cpu_step(&cpu) != 0) break;
        steps++;
    }

    printf("[harness] halted=%d steps=%llu overlay-after=%d (expect 0)\n",
           cpu.halted, (unsigned long long)steps, mmio_vga_overlay());

    const u8 *text = mmio_vga_text_ptr();
    printf("[harness] text[0..1] = '%c' attr=0x%02x\n", text[0], text[1]);
    const u8 *fb = mmio_vga_fb_ptr();
    printf("[harness] fb pixel(0,0) = %02x %02x %02x %02x (expect 80 00 80 ff)\n",
           fb[0], fb[1], fb[2], fb[3]);

    if (mmio_vga_overlay() != 0) { printf("FAIL: guest write didn't clear overlay\n"); ok = 0; }
    if (text[0] != 'O') { printf("FAIL: text buffer wrong\n"); ok = 0; }
    if (fb[0] != 0x80 || fb[3] != 0xFF) { printf("FAIL: framebuffer color wrong\n"); ok = 0; }
    if (!cpu.halted) { printf("FAIL: never halted\n"); ok = 0; }

    printf(ok ? "\n=== ALL CHECKS PASSED ===\n" : "\n=== FAILED ===\n");
    return ok ? 0 : 1;
}
