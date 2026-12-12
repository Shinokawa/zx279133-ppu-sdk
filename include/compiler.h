// SPDX-License-Identifier: MIT
// PPUC compiler API and compilation-result ownership.

#ifndef PPU_COMPILER_H
#define PPU_COMPILER_H

#include "assembler.h"

typedef struct {
	char *asm_text;
	PpuAssembly assembly;
	char *hook;
	int *registers;
	size_t register_count;
	char **warnings;
	size_t warning_count;
} PpuCompileResult;

/* Compile PPUC source and verify the generated assembly. */
bool ppu_cc_compile(const char *source, const char *source_name, const char *report_path,
		    const char *unsafe_regs, PpuCompileResult *result, char *error,
		    size_t error_size);
/* Release a compilation result. */
void ppu_cc_result_free(PpuCompileResult *result);
/* Run the ppu cc command-line interface. */
int ppu_cc_cli(int argc, char **argv);

#endif
