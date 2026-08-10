#ifndef S64_LOADER_H
#define S64_LOADER_H

#include "../include/s64.h"
#include "cpu.h"

int loader_load(const char *path, S64CPU *cpu);
int loader_load_flat(const char *path, S64CPU *cpu, u64 base);

/* load an SXF image into firmware ROM (MEM_FW_BASE range) instead of
 * RAM, and point cpu->pc at its entry. Call this AFTER loader_load()
 * of the OS image so the firmware entry wins -- real boot order is
 * "OS staged in RAM, CPU actually starts in ROM". */
int loader_load_fw(const char *path, S64CPU *cpu);

#endif /* S64_LOADER_H */
