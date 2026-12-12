// SPDX-License-Identifier: MIT
// Assembler v2, disassembler, ABI, and microcode-container APIs.

#ifndef PPU_ASSEMBLER_H
#define PPU_ASSEMBLER_H

#include "isa.h"

typedef struct {
	uint64_t first;
	uint64_t last;
} PpuRegion;

typedef struct {
	char *name;
	uint64_t pc;
	size_t order;
} PpuLabel;

typedef struct {
	uint64_t pc;
	uint64_t word;
	char *text;
	const char *family;
	uint64_t reads;
	uint64_t writes;
	size_t line;
} PpuInsn;

typedef struct {
	PpuInsn *items;
	size_t count;
	size_t cap;
	PpuLabel *labels;
	size_t label_count;
	size_t label_cap;
	uint64_t *externs;
	size_t extern_count;
	size_t extern_cap;
	PpuRegion region;
	PpuRegion abi_region;
	bool explicit_region;
	uint64_t origin;
} PpuAssembly;

typedef struct {
	uint64_t *items;
	size_t count;
	uint32_t loaded;
} PpuWords;

/* Set a formatted assembler error without overwriting an earlier error. */
void ppu_asm_set_error(char *error, size_t error_size, const char *format, ...);
/* Load and validate an ABI region JSON file. */
bool ppu_asm_load_abi(const char *path, PpuRegion *region, char *error, size_t error_size);
/* Assemble and verify v2 source. */
bool ppu_asm_assemble(const char *source, uint64_t origin, const char *abi_path, bool check_hazard,
		      bool strict_store, bool forward_only, bool verify_control_flow,
		      PpuAssembly *assembly, char *error, size_t error_size);
/* Release an assembly and its labels, externs, and instruction text. */
void ppu_asm_free(PpuAssembly *assembly);
/* Format the canonical assembly listing. */
char *ppu_asm_format_listing(const PpuAssembly *assembly);
/* Format the PC-to-word JSON mapping. */
char *ppu_asm_format_json(const PpuAssembly *assembly);
/* Pack words in big-endian order. */
PpuBuffer ppu_asm_pack_words(const uint64_t *words, size_t count);
/* Disassemble words with labels and external-target declarations. */
char *ppu_asm_disassemble_words(const uint64_t *words, size_t count, uint64_t origin,
				const char *abi_path, char *error, size_t error_size);
/* Disassemble one word, optionally using an explicit PC and comment. */
char *ppu_asm_disassemble_word(uint64_t word, int64_t pc, const char *comment, char *error,
			       size_t error_size);
/* Parse a microcode container and return its instruction array. */
bool ppu_asm_parse_container(const unsigned char *data, size_t len, PpuWords *words, char *error,
			     size_t error_size);
/* Release a parsed word array. */
void ppu_words_free(PpuWords *words);

#endif
