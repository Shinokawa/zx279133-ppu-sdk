// SPDX-License-Identifier: MIT
// LibFuzzer entry point for the JSON reader.

#include "ppu.h"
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
	char error[256] = {0};
	PpuJson *value = ppu_json_parse(text, error, sizeof(error));

	if (value) {
		char *compact = ppu_json_compact(value);
		char *pretty = ppu_json_pretty(value);

		free(compact);
		free(pretty);
		ppu_json_free(value);
	}
	free(text);
	return 0;
}
