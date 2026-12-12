// SPDX-License-Identifier: MIT
// LibFuzzer entry point for raw, JSONL, and JSON trace parsers.

#include "trace.h"
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 1048576)
		return 0;
	char *text = malloc(size + 1);

	if (!text)
		return 0;
	memcpy(text, data, size);
	text[size] = 0;
	PpuTrace *traces = NULL;
	size_t count = 0;
	char error[PPU_ERROR_SIZE] = {0};

	if (ppu_trace_parse(text, "<fuzz>", "auto", &traces, &count, error, sizeof(error)))
		ppu_trace_free(traces, count);
	free(text);
	return 0;
}
