// SPDX-License-Identifier: MIT
// Conservative register-liveness analysis API.

#ifndef PPU_LIVENESS_H
#define PPU_LIVENESS_H

#include "ppu.h"

typedef struct {
	uint64_t reads;
	uint64_t writes;
	int *successors;
	size_t successor_count;
	char reason[256];
} PpuEffects;

typedef struct {
	uint64_t *words;
	size_t count;
	uint32_t loaded;
} PpuFirmware;

/* Load a microcode container for liveness analysis. */
bool ppu_firmware_load(const char *path, PpuFirmware *firmware, char *error, size_t error_size);
/* Release loaded firmware words. */
void ppu_firmware_free(PpuFirmware *firmware);
/* Analyze one hook in a finite word sequence. */
PpuJson *ppu_liveness_analyze_words(const uint64_t *words, size_t count, uint64_t hook,
				    const PpuJson *hardware, char *error, size_t error_size);
/* Analyze all lab hooks in a firmware container. */
PpuJson *ppu_liveness_analyze_firmware(const char *path, const char *hardware_path, char *error,
				       size_t error_size);
/* Run the ppu liveness command-line interface. */
int ppu_liveness_cli(int argc, char **argv);

#endif
