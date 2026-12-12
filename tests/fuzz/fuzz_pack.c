// SPDX-License-Identifier: MIT
// LibFuzzer entry point for the persistent user-slot pack parser.

#include "pack.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 1048576)
		return 0;
	PpuUserProgram program;
	char error[PPU_ERROR_SIZE] = {0};

	if (ppu_pack_parse(data, size, 0, true, &program, error, sizeof(error)))
		ppu_pack_program_free(&program);
	return 0;
}
