// SPDX-License-Identifier: MIT
// LibFuzzer entry point for the assembler parser and verifier.

#include "assembler.h"
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 16384)
		return 0;
	char *source = malloc(size + 1);

	if (!source)
		return 0;
	memcpy(source, data, size);
	source[size] = 0;
	PpuAssembly assembly;
	char error[PPU_ERROR_SIZE] = {0};

	if (ppu_asm_assemble(source, 100, NULL, false, false, false, false, &assembly, error,
			     sizeof(error)))
		ppu_asm_free(&assembly);
	free(source);
	return 0;
}
