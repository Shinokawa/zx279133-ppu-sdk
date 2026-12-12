// SPDX-License-Identifier: MIT
// LibFuzzer entry point for the PPUC front end and code generator.

#include "compiler.h"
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
	PpuCompileResult result;
	char error[PPU_ERROR_SIZE] = {0};

	if (ppu_cc_compile(source, "<fuzz>", NULL,
			   "r0,r1,r2,r3,r4,r5,r6,r7,r8,r9,r10,r11,r12,r13,r14,r15,"
			   "r16,r17,r18,r19,r20,r21,r22,r23,r24,r25,r26,r27,r28,r29,r30,r31",
			   &result, error, sizeof(error)))
		ppu_cc_result_free(&result);
	free(source);
	return 0;
}
