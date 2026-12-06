#include <stdio.h>
#include <string.h>
#include "../../include/s64.h"
#include "../../lib/cpu.h"
#include "../../lib/memory.h"
#include "../../lib/loader.h"
#include "../../lib/mmio.h"

void cpu_syscall(S64CPU *cpu, u8 num) { (void)cpu; (void)num; }

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("  OK   %s\n", msg); \
    else { printf("  FAIL %s\n", msg); fails++; } \
} while (0)

static char cell_char(u64 addr) { return (char)mem_read8(addr); }

#define VGA_TEXT_BASE_ 0x0000000020000000ULL
static u64 cell(int row, int col) { return VGA_TEXT_BASE_ + (u64)(row*80+col)*2; }

static void run_until_idle(S64CPU *cpu, u64 n) {
    for (u64 i = 0; i < n && !cpu->halted; i++) cpu_step(cpu);
}

static void check_string(u64 base_addr, const char *expect, const char *label) {
    char buf[64]; int i;
    for (i = 0; expect[i]; i++) buf[i] = cell_char(base_addr + i*2);
    buf[i] = 0;
    char msg[128];
    snprintf(msg, sizeof(msg), "%s reads '%s' (expected '%s')", label, buf, expect);
    CHECK(strcmp(buf, expect) == 0, msg);
}

int main(void) {
    if (mem_init()) return 1;
    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    if (loader_load("tests/asm/tui_os.x64", &cpu)) { fprintf(stderr, "load failed\n"); return 1; }

    printf("-- boot: draw menu, default selection = START --\n");
    run_until_idle(&cpu, 3000);
    check_string(cell(5,12), "START", "item0 label");
    check_string(cell(7,12), "ABOUT", "item1 label");
    check_string(cell(9,12), "EXIT",  "item2 label");
    CHECK(cell_char(cell(5,10)) == '>', "cursor at row5 (START) by default");
    CHECK(cell_char(cell(7,10)) == ' ', "row7 cursor blank");
    CHECK(cell_char(cell(9,10)) == ' ', "row9 cursor blank");

    printf("-- UP from index 0 should wrap to index 2 (EXIT) --\n");
    mmio_kbd_push(0x48); /* UP */
    run_until_idle(&cpu, 3000);
    CHECK(cpu.regs[20] == 2, "R20 wrapped to 2 after UP from 0");
    CHECK(cell_char(cell(9,10)) == '>', "cursor moved to row9 (EXIT)");
    CHECK(cell_char(cell(5,10)) == ' ', "row5 cursor cleared");

    printf("-- DOWN from index 2 should wrap to index 0 (START) --\n");
    mmio_kbd_push(0x50); /* DOWN */
    run_until_idle(&cpu, 3000);
    CHECK(cpu.regs[20] == 0, "R20 wrapped to 0 after DOWN from 2");
    CHECK(cell_char(cell(5,10)) == '>', "cursor back on row5 (START)");

    printf("-- ENTER on START shows a message, does NOT halt --\n");
    mmio_kbd_push(0x1C); /* ENTER */
    run_until_idle(&cpu, 3000);
    CHECK(!cpu.halted, "still running after selecting START");
    check_string(cell(15,10), "GAME STARTED", "status line after START");

    printf("-- DOWN to ABOUT, ENTER shows a different message --\n");
    mmio_kbd_push(0x50); /* DOWN -> index 1 */
    run_until_idle(&cpu, 3000);
    CHECK(cpu.regs[20] == 1, "R20 = 1 (ABOUT)");
    mmio_kbd_push(0x1C); /* ENTER */
    run_until_idle(&cpu, 3000);
    CHECK(!cpu.halted, "still running after selecting ABOUT");
    check_string(cell(15,10), "S64 TUI OS DEMO", "status line after ABOUT");

    printf("-- DOWN to EXIT, ENTER halts the CPU --\n");
    mmio_kbd_push(0x50); /* DOWN -> index 2 */
    run_until_idle(&cpu, 3000);
    CHECK(cpu.regs[20] == 2, "R20 = 2 (EXIT)");
    mmio_kbd_push(0x1C); /* ENTER */
    run_until_idle(&cpu, 3000);
    CHECK(cpu.halted, "CPU halted after selecting EXIT");
    check_string(cell(15,10), "GOODBYE!", "status line after EXIT");

    printf("\n%s (%d failed)\n", fails == 0 ? "=== ALL TUI OS CHECKS PASSED ===" : "=== FAILURES FOUND ===", fails);
    return fails ? 1 : 0;
}
