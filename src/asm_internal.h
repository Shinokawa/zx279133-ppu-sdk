// SPDX-License-Identifier: MIT
// Internal operand-parser and encoder interfaces for assembler v2.

#ifndef PPU_ASM_INTERNAL_H
#define PPU_ASM_INTERNAL_H

#include "assembler.h"

/* Set an error only when no earlier error is present. */
bool ppu_asm_error_once(char *error, size_t error_size, const char *format, ...);
/* Trim leading and trailing ASCII whitespace in place. */
char *ppu_asm_trim(char *text);
/* Compare ASCII strings without case sensitivity. */
bool ppu_asm_case_equal(const char *left, const char *right);
/* Return whether text is a C-style identifier. */
bool ppu_asm_is_identifier(const char *text);
/* Parse a decimal or base-prefixed signed integer. */
bool ppu_asm_parse_i64(const char *text, int64_t *value);
/* Parse an integer with an assembler diagnostic. */
bool ppu_asm_parse_integer(const char *text, const char *what, int64_t *value, char *error,
			   size_t error_size);
/* Parse a PPUC-style boolean spelling. */
bool ppu_asm_parse_boolean(const char *text, bool *value, char *error, size_t error_size);
/* Split comma-separated operands while respecting brackets. */
bool ppu_asm_split_operands(const char *text, char ***operands, size_t *count, char *error,
			    size_t error_size);
/* Free an operand vector. */
void ppu_asm_free_operands(char **operands, size_t count);
/* Split positional and named operands. */
bool ppu_asm_split_named(char **operands, size_t count, const char *const *allowed,
			 size_t allowed_count, char ***positional, size_t *positional_count,
			 char **keys, char **values, size_t *named_count, char *error,
			 size_t error_size);
/* Free named-operand keys and values. */
void ppu_asm_free_named(char **keys, char **values, size_t count);
/* Parse SPR[n], RES[n], or rN. */
bool ppu_asm_parse_register(const char *text, uint64_t *reg, char *error, size_t error_size);
/* Parse a destination restricted to r0..r31. */
bool ppu_asm_parse_destination_register(const char *text, uint64_t *reg, char *error,
					size_t error_size);
/* Parse rN[msb:lsb], SPR[N][msb:lsb], or RES[N][msb:lsb]. */
bool ppu_asm_parse_field(const char *text, uint64_t *reg, uint64_t *lsb, uint64_t *width,
			 const char *what, char *error, size_t error_size);
/* Parse META[...] or PKT[...] with relative-base handling. */
bool ppu_asm_parse_offset(const char *text, const char *kind, uint64_t base, bool use_base,
			  uint64_t *offset, char *error, size_t error_size);
/* Parse a single offset or byte range. */
bool ppu_asm_parse_offset_range(const char *text, const char *kind, uint64_t base, bool use_base,
				uint64_t *offset, uint64_t *width, char *error, size_t error_size);
/* Parse KEY[N] or KEY[N..N+5]. */
bool ppu_asm_parse_key_selector(const char *text, uint64_t *selector, char *error,
				size_t error_size);
/* Require an exact operand count. */
void ppu_asm_require_count(size_t count, size_t expected, const char *mnemonic, char *error,
			   size_t error_size);
/* Find a named operand, returning NULL when absent. */
bool ppu_asm_get_named_operand(char **keys, char **values, size_t count, const char *key,
			       const char **value);
/* Resolve a numeric PC or defined label. */
bool ppu_asm_resolve_target(const char *text, const PpuAssembly *assembly, uint64_t *target,
			    char *error, size_t error_size);
/* Append a unique external branch target. */
void ppu_asm_add_external_target(PpuAssembly *assembly, uint64_t pc);
/* Return whether a PC was declared external. */
bool ppu_asm_is_external_target(const PpuAssembly *assembly, uint64_t pc);
/* Append one encoded instruction to an assembly. */
void ppu_asm_append_instruction(PpuAssembly *assembly, PpuInsn instruction);
/* Encode one non-directive instruction. */
bool ppu_asm_encode_instruction(const char *mnemonic, char **operands, size_t operand_count,
				uint64_t pc, const PpuAssembly *assembly, uint64_t *word,
				char *error, size_t error_size);

#endif
