#include <stdio.h>
#include "../../include/s64.h"
#include "../../lib/cpu.h"
#include "../../lib/memory.h"
#include "../../lib/loader.h"

void cpu_syscall(S64CPU *cpu, u8 num) { (void)cpu; (void)num; }

int main(void) {
    if (mem_init()) return 1;
    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    if (loader_load("tests/asm/fib.x64", &cpu)) { fprintf(stderr, "load failed\n"); return 1; }

    u64 steps = 0;
    while (!cpu.halted && steps < 100000) {
        if (cpu_step(&cpu) != 0) break;
        steps++;
    }

    printf("[fib] halted=%d steps=%llu R1(fib20)=%llu R2(fib21)=%llu\n",
           cpu.halted, (unsigned long long)steps,
           (unsigned long long)cpu.regs[1], (unsigned long long)cpu.regs[2]);

    int ok = cpu.halted && cpu.regs[1] == 6765 && cpu.regs[2] == 10946;
    printf(ok ? "=== PASSED ===\n" : "=== FAILED ===\n");
    return ok ? 0 : 1;
}
