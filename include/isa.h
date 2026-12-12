// SPDX-License-Identifier: MIT
// Instruction decoding, formatting, register effects, and word encoders.

#ifndef PPU_ISA_H
#define PPU_ISA_H

#include "ppu.h"

typedef struct {
	uint64_t dst_reg;
	uint64_t dst_bit;
	uint64_t src_reg;
	uint64_t src_bit;
	uint64_t addr16;
	uint64_t subop12;
	uint64_t target_pc;
	uint64_t cur_pc_plus_1;
	uint64_t yes_pc;
	uint64_t no_pc;
	uint64_t bit;
	uint64_t cond_bits;
	uint64_t imm16;
	uint64_t imm6;
	uint64_t imm5;
	uint64_t imm_hi;
	uint64_t imm12;
	uint64_t imm8;
	uint64_t imm_raw16;
	uint64_t width;
	uint64_t mode4;
	uint64_t selector;
	uint64_t offset;
	uint64_t low16;
	uint64_t extra_bits;
	uint64_t operation;
	uint64_t aux16;
	uint64_t aux_low8;
	uint64_t src_b_reg;
	uint64_t meta_addr;
	uint64_t width_bytes;
	uint64_t key_first;
	uint64_t sdt;
	uint64_t op_field;
	uint64_t high4;
	uint64_t register_count;
	const char *offset_mode;
	bool has_extra;
	bool pair_clear;
	bool neq;
	bool want_one;
	bool subtract;
	bool has_condition;
	const char *condition;
	const char *lane;
} PpuFields;

typedef struct {
	uint64_t word;
	unsigned int opcode;
	unsigned int top16;
	const char *family;
	const char *mnemonic;
	const char *confidence;
	const char *note;
	PpuFields fields;
	bool has_extra;
	bool pair_clear;
	bool neq;
	bool want_one;
	bool subtract;
	bool has_condition;
} PpuDecoded;

typedef struct {
	uint64_t reads;
	uint64_t writes;
	bool reads_unknown;
	bool writes_unknown;
} PpuRegAccess;

/* Decode one 64-bit microcode word. */
PpuDecoded ppu_isa_decode(uint64_t word);
/* Return whether a decoded family has canonical assembler syntax. */
bool ppu_isa_encodable(const PpuDecoded *decoded);
/* Re-encode a decoded instruction without inventing partial semantics. */
uint64_t ppu_isa_encode_decoded(const PpuDecoded *decoded, char *error, size_t error_size);
/* Format canonical assembler-v2 text for one instruction. */
char *ppu_isa_format_instruction(const PpuDecoded *decoded,
				 const char *(*target_formatter)(uint64_t, void *),
				 void *formatter_arg);
/* Format canonical assembler-v2 text without a target formatter. */
char *ppu_isa_format_decoded(const PpuDecoded *decoded);
/* Return known raw-register reads and writes. */
PpuRegAccess ppu_isa_register_accesses(const PpuDecoded *decoded);
/* Format only exact hardware-verified store words. */
char *ppu_isa_format_verified_store(uint64_t word);
/* Decode an exact 32-bit metadata-store word. */
bool ppu_isa_decode_st_meta(uint64_t word, uint64_t *address, uint64_t *reg);
/* Decode the exact L2+14 packet-store word. */
bool ppu_isa_decode_st_pkt16(uint64_t word, uint64_t *reg);
/*
 * Write a readable explanation of WORD (using layouts published by cnjn/zx279133_npu, not
 * verified on hardware here) into OUT.  Returns false when no explanation is known.
 */
bool ppu_isa_explain(uint64_t word, uint64_t pc, char *out, size_t out_size);

/* Encode an unconditional jump using its current PC. */
uint64_t ppu_enc_jmp(uint64_t target, uint64_t current);
/* Encode a conditional register-field branch. */
uint64_t ppu_enc_cbr(uint64_t target, uint64_t source, uint64_t lsb, uint64_t width,
		     uint64_t immediate, uint64_t immediate_high);
/* Encode a move-immediate field write. */
uint64_t ppu_enc_movi(uint64_t destination, uint64_t bit, uint64_t width, uint64_t immediate,
		      uint64_t mode);
/* Encode a direct status-bit branch. */
uint64_t ppu_enc_branch_bit(uint64_t yes, uint64_t no, uint64_t bit, bool want_one);
/* Encode a register-bit branch. */
uint64_t ppu_enc_breg_branch(uint64_t yes, uint64_t no, uint64_t source, uint64_t bit);
/* Encode a raw conditional call. */
uint64_t ppu_enc_call(uint64_t target, uint64_t condition);
/* Encode a generic register-field copy. */
uint64_t ppu_enc_reg_copy(uint64_t destination, uint64_t destination_bit, uint64_t source,
			  uint64_t source_bit, uint64_t mode, uint64_t subop);

#endif
