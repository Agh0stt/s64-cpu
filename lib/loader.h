#ifndef S64_LOADER_H
#define S64_LOADER_H

#include "../include/s64.h"
#include "cpu.h"

int loader_load(const char *path, S64CPU *cpu);
int loader_load_flat(const char *path, S64CPU *cpu, u64 base);

/* Load an SXF image into firmware ROM (MEM_FW_BASE range), write its
 * entry into MEM_RESET_VECTOR, then reset the CPU through that vector. */
int loader_load_fw(const char *path, S64CPU *cpu);

#endif /* S64_LOADER_H */
