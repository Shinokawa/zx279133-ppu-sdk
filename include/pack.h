// SPDX-License-Identifier: MIT
// Persistent PPU user-slot format and packer API.

#ifndef PPU_PACK_H
#define PPU_PACK_H

#include "compiler.h"

typedef struct {
	uint32_t crc;
	uint32_t hook;
	uint32_t entry;
	uint32_t first;
	uint32_t checksum;
	uint64_t *words;
	size_t count;
} PpuUserProgram;

/* Encode a contiguous PC-to-word mapping in the kernel user-slot format. */
bool ppu_pack_mapping(const uint64_t *pcs, const uint64_t *words, size_t count, uint32_t hook,
		      int64_t entry, uint32_t crc, bool allow_trap, PpuBuffer *output, char *error,
		      size_t error_size);
/* Validate and decode a user-slot file. */
bool ppu_pack_parse(const unsigned char *data, size_t len, uint32_t expected_crc, bool allow_trap,
		    PpuUserProgram *program, char *error, size_t error_size);
/* Release a decoded user program. */
void ppu_pack_program_free(PpuUserProgram *program);
/* Run the ppu pack command-line interface. */
int ppu_pack_cli(int argc, char **argv);

#endif
