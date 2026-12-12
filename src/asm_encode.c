// SPDX-License-Identifier: MIT
// Assembler v2 instruction encoders grouped by hardware family.

#define _POSIX_C_SOURCE 200809L
#include "asm_internal.h"
#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool encode_basic(const char *mnemonic, char **operands, size_t operand_count, uint64_t pc,
			 const PpuAssembly *assembly, uint64_t *word, char *error,
			 size_t error_size)
{
	(void)pc;
	(void)assembly;
	*word = 0;
	int64_t value1;
	uint64_t reg1;
	uint64_t reg2;
#define I(value, what) (ppu_asm_parse_integer((value), (what), &value1, error, error_size))
#define NEED(value)                                                                                \
	do {                                                                                       \
		if (!I((value), #value))                                                           \
			return false;                                                              \
	} while (0)
	if (!strcmp(mnemonic, "nop")) {
		ppu_asm_require_count(operand_count, 0, mnemonic, error, error_size);
		return !*error;
	}
	if (!strcmp(mnemonic, "idle")) {
		ppu_asm_require_count(operand_count, 0, mnemonic, error, error_size);
		if (*error)
			return false;
		*word = PPU_IDLE_WORD;
		return true;
	}
	if (!strcmp(mnemonic, "jr") || !strcmp(mnemonic, "ret")) {
		ppu_asm_require_count(operand_count, 0, mnemonic, error, error_size);
		if (*error)
			return false;
		*word = PPU_RET_WORD;
		return true;
	}
	if (!strcmp(mnemonic, "trap")) {
		ppu_asm_require_count(operand_count, 0, mnemonic, error, error_size);
		if (*error)
			return false;
		*word = PPU_TRAP_WORD;
		return true;
	}
	if (!strcmp(mnemonic, "ret_hook")) {
		ppu_asm_require_count(operand_count, 0, mnemonic, error, error_size);
		if (*error)
			return false;
		*word = ppu_enc_jmp(assembly->region.last - 7, pc);
		return true;
	}
	if (!strcmp(mnemonic, "jmp")) {
		ppu_asm_require_count(operand_count, 1, mnemonic, error, error_size);
		if (*error ||
		    !ppu_asm_resolve_target(operands[0], assembly, &reg1, error, error_size))
			return false;
		*word = ppu_enc_jmp(reg1, pc);
		return true;
	}
	if (!strcmp(mnemonic, "zcam_lookup")) {
		ppu_asm_require_count(operand_count, 1, mnemonic, error, error_size);
		if (*error)
			return false;
		if (!ppu_asm_parse_integer(operands[0], "zcam_lookup SDT", &value1, error,
					   error_size))
			return false;
		if (value1 < 0 || value1 > 511)
			return ppu_asm_error_once(error, error_size,
						  "zcam_lookup SDT must be in 0..511");
		*word = UINT64_C(0x0018000000000004) | UINT64_C(0x00800000) |
			((uint64_t)value1 << 29);
		return true;
	}
	if (!strcmp(mnemonic, "commit_eop")) {
		ppu_asm_require_count(operand_count, 0, mnemonic, error, error_size);
		if (*error)
			return false;
		*word = UINT64_C(0x0018000000000000);
		return true;
	}
	if (!strcmp(mnemonic, "mov")) {
		ppu_asm_require_count(operand_count, 2, mnemonic, error, error_size);
		if (*error ||
		    !ppu_asm_parse_destination_register(operands[0], &reg1, error, error_size) ||
		    !ppu_asm_parse_register(operands[1], &reg2, error, error_size))
			return false;
		*word = UINT64_C(0x050000000000053f) | (reg1 << 46) | (reg2 << 35);
		return true;
	}
	return false;
#undef NEED
#undef I
}

static bool encode_movi(const char *mnemonic, char **operands, size_t operand_count, uint64_t pc,
			const PpuAssembly *assembly, uint64_t *word, char *error, size_t error_size)
{
	(void)pc;
	(void)assembly;
	*word = 0;
	int64_t value1;
	int64_t value2;
	uint64_t reg1;
	uint64_t reg2;
	uint64_t field1;
#define I(value, what) (ppu_asm_parse_integer((value), (what), &value1, error, error_size))
#define NEED(value)                                                                                \
	do {                                                                                       \
		if (!I((value), #value))                                                           \
			return false;                                                              \
	} while (0)
	if (!strcmp(mnemonic, "movi")) {
		if (operand_count && !strchr(operands[0], '[')) {
			if (operand_count != 4 && operand_count != 5)
				return ppu_asm_error_once(error, error_size,
							  "movi expects a field and "
							  "immediate, optionally mode=N");
			if (!ppu_asm_parse_destination_register(operands[0], &reg1, error,
								error_size))
				return false;
			NEED(operands[1]);
			uint64_t bit = (uint64_t)value1;
			NEED(operands[2]);
			uint64_t width = (uint64_t)value1;
			NEED(operands[3]);
			uint64_t imm = (uint64_t)value1;
			uint64_t mode = 0;
			if (operand_count == 5) {
				NEED(operands[4]);
				mode = (uint64_t)value1;
			}
			if (reg1 > 31 || bit > 31 || width < 1 || width > 32 || imm > 65535 ||
			    mode > 15)
				return ppu_asm_error_once(error, error_size,
							  "movi register field, width, "
							  "immediate, or mode out of "
							  "range");
			*word = ppu_enc_movi(reg1, bit, width, imm, mode);
			return true;
		}
		const char *allowed[] = {"mode"};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 1, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		if (np != 2) {
			ppu_asm_free_operands(pos, np);
			ppu_asm_free_named(keys, vals, nn);
			return ppu_asm_error_once(error, error_size,
						  "movi expects a register field and immediate");
		}
		if (!ppu_asm_parse_field(pos[0], &reg1, &reg2, &field1, "register field", error,
					 error_size))
			goto mvfail;
		if (reg1 >= 32) {
			ppu_asm_error_once(error, error_size, "movi destination must be r0..r31");
			goto mvfail;
		}
		if (!ppu_asm_parse_integer(pos[1], "movi immediate", &value1, error, error_size))
			goto mvfail;
		const char *ms;
		bool hm = ppu_asm_get_named_operand(keys, vals, nn, "mode", &ms);
		if (!hm)
			ms = "0";
		if (!ppu_asm_parse_integer(ms, "movi mode", &value2, error, error_size))
			goto mvfail;
		if (value1 < 0 || value1 > 65535 || value2 < 0 || value2 > 15) {
			ppu_asm_error_once(error, error_size,
					   "movi width or immediate/mode out of range");
			goto mvfail;
		}
		*word = ppu_enc_movi(reg1, reg2, field1, (uint64_t)value1, (uint64_t)value2);
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return true;
	mvfail:
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return false;
	}
	if (!strcmp(mnemonic, "clr")) {
		if (operand_count == 1) {
			char *s = ppu_strdup(operands[0]);
			char *colon = strchr(s, ':');
			if (colon && !strchr(s, '[')) {
				*colon = 0;
				char *ap = ppu_asm_trim(s);
				char *bp = ppu_asm_trim(colon + 1);
				if (*ap == 'r' || *ap == 'R')
					ap++;
				if (*bp == 'r' || *bp == 'R')
					bp++;
				int64_t x;
				int64_t y;
				if (!ppu_asm_parse_i64(ap, &x) || !ppu_asm_parse_i64(bp, &y)) {
					free(s);
					return ppu_asm_error_once(error, error_size,
								  "clr register pair must "
								  "be consecutive r1:r2 "
								  ".. r30:r31");
				}
				if (x < 1 || y != x + 1 || y >= 32) {
					free(s);
					return ppu_asm_error_once(error, error_size,
								  "clr register pair must "
								  "be consecutive r1:r2 "
								  ".. r30:r31");
				}
				if (!(y & 1)) {
					free(s);
					return ppu_asm_error_once(error, error_size,
								  "clr register pairs are "
								  "verified only with an "
								  "odd second register");
				}
				*word = UINT64_C(0x0010000000000000) | ((uint64_t)y << 46) |
					(UINT64_C(1) << 16) | 31;
				free(s);
				return true;
			}
			free(s);
		}
		const char *allowed[1] = {NULL};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np = 0;
		size_t nn = 0;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 0, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		if (np != 1 || nn) {
			ppu_asm_free_operands(pos, np);
			return ppu_asm_error_once(error, error_size,
						  "clr expects a register field or a "
						  "consecutive register pair");
		}
		if (strchr(pos[0], '[')) {
			if (!ppu_asm_parse_field(pos[0], &reg1, &reg2, &field1, "register field",
						 error, error_size))
				goto clrfail;
		} else {
			if (!ppu_asm_parse_destination_register(pos[0], &reg1, error, error_size))
				goto clrfail;
			reg2 = 0;
			field1 = 32;
		}
		if (reg1 >= 32) {
			ppu_asm_error_once(error, error_size, "clr destination must be r0..r31");
			goto clrfail;
		}
		*word = UINT64_C(0x0010000000000000) | (reg1 << 46) | (reg2 << 41) | (field1 - 1);
		ppu_asm_free_operands(pos, np);
		return true;
	clrfail:
		ppu_asm_free_operands(pos, np);
		return false;
	}
	return false;
#undef NEED
#undef I
}

static bool encode_cbr(const char *mnemonic, char **operands, size_t operand_count, uint64_t pc,
		       const PpuAssembly *assembly, uint64_t *word, char *error, size_t error_size)
{
	(void)pc;
	(void)assembly;
	*word = 0;
	int64_t value1;
	int64_t value2;
	uint64_t reg1;
	uint64_t reg2;
	uint64_t reg3;
	uint64_t field1;
#define I(value, what) (ppu_asm_parse_integer((value), (what), &value1, error, error_size))
#define NEED(value)                                                                                \
	do {                                                                                       \
		if (!I((value), #value))                                                           \
			return false;                                                              \
	} while (0)
	if (!strcmp(mnemonic, "cbr")) {
		const char *allowed[] = {"imm_hi"};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 1, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		if (np != 1) {
			ppu_asm_free_named(keys, vals, nn);
			ppu_asm_free_operands(pos, np);
			return ppu_asm_error_once(error, error_size,
						  "cbr expects: cbr rN[msb:lsb] == IMM -> TARGET");
		}
		char *s = ppu_strdup(pos[0]);
		char *arrow = strstr(s, "->");
		if (!arrow) {
			free(s);
			ppu_asm_free_named(keys, vals, nn);
			ppu_asm_free_operands(pos, np);
			return ppu_asm_error_once(error, error_size,
						  "cbr expects: cbr rN[msb:lsb] == IMM -> TARGET");
		}
		*arrow = 0;
		char *left = ppu_asm_trim(s);
		char *target = ppu_asm_trim(arrow + 2);
		char *op = NULL;
		size_t oplen = 0;
		const char *opname = NULL;
		static const char *opsym[] = {
			"==", "!=", "<=", ">=", "<", ">",
		};
		for (size_t i = 0; i < 6; i++) {
			char *p = strstr(left, opsym[i]);
			if (p) {
				op = p;
				oplen = strlen(opsym[i]);
				opname = opsym[i];
				break;
			}
		}
		if (!op) {
			free(s);
			ppu_asm_free_named(keys, vals, nn);
			ppu_asm_free_operands(pos, np);
			return ppu_asm_error_once(error, error_size,
						  "cbr expects: cbr rN[msb:lsb] == IMM -> TARGET");
		}
		*op = 0;
		char *src = ppu_asm_trim(left);
		char *imm = ppu_asm_trim(op + oplen);
		if (!ppu_asm_parse_field(src, &reg1, &reg2, &field1, "register field", error,
					 error_size) ||
		    !ppu_asm_parse_integer(imm, "cbr immediate", &value1, error, error_size))
			goto cbrfail;
		if (value1 < 0 || value1 > 65535) {
			ppu_asm_error_once(error, error_size, "cbr immediate must be in 0..65535");
			goto cbrfail;
		}
		uint64_t hi = (uint64_t)value1 >> 5;
		const char *explicit_hi;
		if (ppu_asm_get_named_operand(keys, vals, nn, "imm_hi", &explicit_hi)) {
			if (!ppu_asm_parse_integer(explicit_hi, "cbr imm_hi", &value2, error,
						   error_size))
				goto cbrfail;
			if (value2 != (int64_t)hi) {
				ppu_asm_error_once(error, error_size,
						   "cbr imm_hi=0x%" PRIx64
						   " does not match 16-bit immediate 0x%" PRIx64,
						   (uint64_t)value2, (uint64_t)value1);
				goto cbrfail;
			}
		}
		if (!ppu_asm_resolve_target(target, assembly, &reg3, error, error_size))
			goto cbrfail;
		if (reg3 >= 8192) {
			ppu_asm_error_once(error, error_size,
					   "cbr target %" PRIu64
					   " is not supported: upstream notes "
					   "limit cbr to PCs < 8192; use jmp, "
					   "branch_bit, or breg_branch for a high-PC target",
					   reg3);
			goto cbrfail;
		}
		if (!strcmp(opname, "==") || !strcmp(opname, "!=")) {
			uint64_t imm6 = ((uint64_t)value1 & 31) | (!strcmp(opname, "!=") ? 32 : 0);
			*word = ppu_enc_cbr(reg3, reg1, reg2, field1, imm6, hi);
		} else {
			uint64_t code = !strcmp(opname, ">")	? 4
					: !strcmp(opname, ">=") ? 5
					: !strcmp(opname, "<")	? 6
								: 7;
			*word = UINT64_C(0x0298000000000000) | (((reg3 >> 6) & 255) << 41) |
				(reg1 << 35) | (reg2 << 30) | (hi << 19) | ((reg3 & 63) << 13) |
				(((uint64_t)value1 & 31) << 5) | (code << 10) | (field1 - 1);
		}
		free(s);
		ppu_asm_free_named(keys, vals, nn);
		ppu_asm_free_operands(pos, np);
		return true;
	cbrfail:
		free(s);
		ppu_asm_free_named(keys, vals, nn);
		ppu_asm_free_operands(pos, np);
		return false;
	}
	return false;
#undef NEED
#undef I
}

static bool encode_branch(const char *mnemonic, char **operands, size_t operand_count, uint64_t pc,
			  const PpuAssembly *assembly, uint64_t *word, char *error,
			  size_t error_size)
{
	(void)pc;
	(void)assembly;
	*word = 0;
	int64_t value1;
	uint64_t reg1;
	uint64_t reg2;
	uint64_t reg3;
	uint64_t reg4;
	uint64_t field1;
	bool boolean_value;
#define I(value, what) (ppu_asm_parse_integer((value), (what), &value1, error, error_size))
#define NEED(value)                                                                                \
	do {                                                                                       \
		if (!I((value), #value))                                                           \
			return false;                                                              \
	} while (0)
	if (!strcmp(mnemonic, "call")) {
		const char *allowed[] = {"cond"};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 1, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		const char *c;
		if (np != 1 || !ppu_asm_get_named_operand(keys, vals, nn, "cond", &c)) {
			ppu_asm_free_named(keys, vals, nn);
			ppu_asm_free_operands(pos, np);
			return ppu_asm_error_once(
				error, error_size,
				"call expects TARGET, cond=0x... (raw 15-bit condition)");
		}
		if (!ppu_asm_resolve_target(pos[0], assembly, &reg1, error, error_size) ||
		    !ppu_asm_parse_integer(c, "call condition", &value1, error, error_size))
			goto callfail;
		if (value1 < 0 || value1 > 32767) {
			ppu_asm_error_once(error, error_size, "call field out of range");
			goto callfail;
		}
		*word = ppu_enc_call(reg1, (uint64_t)value1);
		ppu_asm_free_named(keys, vals, nn);
		ppu_asm_free_operands(pos, np);
		return true;
	callfail:
		ppu_asm_free_named(keys, vals, nn);
		ppu_asm_free_operands(pos, np);
		return false;
	}
	if (!strcmp(mnemonic, "branch_bit")) {
		static const char *const allowed[] = {
			"bit",
			"want",
		};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 2, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		const char *bs;
		const char *ws;
		bool hasb = ppu_asm_get_named_operand(keys, vals, nn, "bit", &bs),
		     hasw = ppu_asm_get_named_operand(keys, vals, nn, "want", &ws);
		if (!((np == 4 && !nn) || (np == 2 && hasb && hasw))) {
			ppu_asm_free_named(keys, vals, nn);
			ppu_asm_free_operands(pos, np);
			return ppu_asm_error_once(error, error_size,
						  "branch_bit expects YES, NO, bit=N, want=0|1");
		}
		if (!ppu_asm_resolve_target(pos[0], assembly, &reg1, error, error_size) ||
		    !ppu_asm_resolve_target(pos[1], assembly, &reg2, error, error_size))
			goto bbfail;
		if (!ppu_asm_parse_integer(hasb ? bs : pos[2], "branch bit", &value1, error,
					   error_size) ||
		    !ppu_asm_parse_boolean(hasw ? ws : pos[3], &boolean_value, error, error_size))
			goto bbfail;
		if (value1 < 0 || value1 > 15) {
			ppu_asm_error_once(error, error_size, "branch bit out of range");
			goto bbfail;
		}
		*word = ppu_enc_branch_bit(reg1, reg2, (uint64_t)value1, boolean_value);
		ppu_asm_free_named(keys, vals, nn);
		ppu_asm_free_operands(pos, np);
		return true;
	bbfail:
		ppu_asm_free_named(keys, vals, nn);
		ppu_asm_free_operands(pos, np);
		return false;
	}
	if (!strcmp(mnemonic, "breg_branch")) {
		if (operand_count != 3 && operand_count != 4)
			return ppu_asm_error_once(error, error_size,
						  "breg_branch expects YES, NO, rN[bit]");
		if (!ppu_asm_resolve_target(operands[0], assembly, &reg1, error, error_size) ||
		    !ppu_asm_resolve_target(operands[1], assembly, &reg2, error, error_size))
			return false;
		if (operand_count == 4) {
			if (!ppu_asm_parse_register(operands[2], &reg3, error, error_size) ||
			    !ppu_asm_parse_integer(operands[3], "breg source bit", &value1, error,
						   error_size))
				return false;
			reg4 = (uint64_t)value1;
		} else {
			if (!ppu_asm_parse_field(operands[2], &reg3, &reg4, &field1,
						 "register field", error, error_size))
				return false;
			if (field1 != 1)
				return ppu_asm_error_once(error, error_size,
							  "breg_branch source field must "
							  "select exactly one bit");
		}
		if (reg3 >= 32 || reg4 >= 32)
			return ppu_asm_error_once(error, error_size,
						  "breg_branch field out of range");
		*word = ppu_enc_breg_branch(reg1, reg2, reg3, reg4);
		return true;
	}
	return false;
#undef NEED
#undef I
}

static bool encode_alu(const char *mnemonic, char **operands, size_t operand_count, uint64_t pc,
		       const PpuAssembly *assembly, uint64_t *word, char *error, size_t error_size)
{
	(void)pc;
	(void)assembly;
	*word = 0;
	int64_t value1;
	uint64_t reg1;
	uint64_t reg2;
	uint64_t reg3;
	uint64_t reg4;
	uint64_t reg5;
	uint64_t field1;
	uint64_t field2;
	uint64_t field3 = 0;
	uint64_t field4;
#define I(value, what) (ppu_asm_parse_integer((value), (what), &value1, error, error_size))
#define NEED(value)                                                                                \
	do {                                                                                       \
		if (!I((value), #value))                                                           \
			return false;                                                              \
	} while (0)
	if (!strcmp(mnemonic, "add_imm") || !strcmp(mnemonic, "sub_imm")) {
		ppu_asm_require_count(operand_count, 3, mnemonic, error, error_size);
		if (*error)
			return false;
		if (!ppu_asm_parse_field(operands[0], &reg1, &reg2, &field1, "register field",
					 error, error_size) ||
		    !ppu_asm_parse_field(operands[1], &reg3, &reg4, &field2, "register field",
					 error, error_size))
			return false;
		if (reg1 >= 32)
			return ppu_asm_error_once(error, error_size,
						  "%s destination must be r0..r31", mnemonic);
		if (field2 != field1)
			return ppu_asm_error_once(error, error_size,
						  "%s source and destination widths must match",
						  mnemonic);
		if (!ppu_asm_parse_integer(operands[2], "immediate", &value1, error, error_size))
			return false;
		if (value1 < 0 || value1 > 4095)
			return ppu_asm_error_once(error, error_size,
						  "%s immediate must be in 0..0xfff", mnemonic);
		*word = UINT64_C(0x0200000000000000) | (reg1 << 46) | (reg2 << 41) | (reg3 << 35) |
			(reg4 << 30) | ((uint64_t)!strcmp(mnemonic, "sub_imm") << 52) |
			((uint64_t)value1 << 14) |
			((field1 <= 8	 ? 0xe0
			  : field1 <= 16 ? 0x1e0
					 : 0x3e0) |
			 (field1 - 1));
		return true;
	}
	if (!strcmp(mnemonic, "add_r")) {
		ppu_asm_require_count(operand_count, 3, mnemonic, error, error_size);
		if (*error)
			return false;
		if (!ppu_asm_parse_field(operands[0], &reg1, &reg2, &field1, "register field",
					 error, error_size) ||
		    !ppu_asm_parse_field(operands[1], &reg3, &reg4, &field2, "register field",
					 error, error_size) ||
		    !ppu_asm_parse_field(operands[2], &reg5, &field3, &field4, "register field",
					 error, error_size))
			return false;
		if (reg1 >= 32 || reg3 != reg1 || reg4 != 0)
			return ppu_asm_error_once(
				error, error_size,
				"add_r requires DST_FIELD, the same register's low field, "
				"RHS_FIELD");
		if (field1 != 8 || field2 != 8 || field4 != 8)
			return ppu_asm_error_once(error, error_size,
						  "add_r is verified only for 8-bit fields");
		*word = UINT64_C(0x0600000000000000) | (reg1 << 46) | (reg2 << 41) | (reg5 << 35) |
			(field3 << 30) | UINT64_C(0x14800000) | 0xe7;
		return true;
	}
	if (!strcmp(mnemonic, "xor_r") || !strcmp(mnemonic, "and_r")) {
		ppu_asm_require_count(operand_count, 3, mnemonic, error, error_size);
		if (*error ||
		    !ppu_asm_parse_destination_register(operands[0], &reg1, error, error_size) ||
		    !ppu_asm_parse_register(operands[1], &reg2, error, error_size) ||
		    !ppu_asm_parse_register(operands[2], &reg3, error, error_size))
			return false;
		*word = (!strcmp(mnemonic, "xor_r") ? UINT64_C(0x0620000000000000)
						    : UINT64_C(0x0628000000000000)) |
			(reg1 << 46) | (reg2 << 35) | (reg3 << 24) | 0x3ff;
		return true;
	}
	return false;
#undef NEED
#undef I
}

static bool encode_store(const char *mnemonic, char **operands, size_t operand_count, uint64_t pc,
			 const PpuAssembly *assembly, uint64_t *word, char *error,
			 size_t error_size)
{
	(void)pc;
	(void)assembly;
	*word = 0;
	int64_t value1;
	uint64_t reg1;
	uint64_t reg2;
	uint64_t reg3;
	uint64_t reg4;
	uint64_t field1;
	uint64_t field2;
#define I(value, what) (ppu_asm_parse_integer((value), (what), &value1, error, error_size))
#define NEED(value)                                                                                \
	do {                                                                                       \
		if (!I((value), #value))                                                           \
			return false;                                                              \
	} while (0)
	if (!strcmp(mnemonic, "st_meta")) {
		ppu_asm_require_count(operand_count, 1, mnemonic, error, error_size);
		if (*error)
			return false;
		char *s = ppu_strdup(operands[0]);
		char *arrow = strstr(s, "<-");
		if (!arrow) {
			free(s);
			return ppu_asm_error_once(error, error_size,
						  "st_meta expects META[0xNNNN] <- rN");
		}
		*arrow = 0;
		uint64_t addr;
		if (!ppu_asm_parse_offset(ppu_asm_trim(s), "META", 0, false, &addr, error,
					  error_size)) {
			free(s);
			return false;
		}
		char *src = ppu_asm_trim(arrow + 2);
		if (strchr(src, '[')) {
			if (!ppu_asm_parse_field(src, &reg1, &reg2, &field1, "st_meta source field",
						 error, error_size)) {
				free(s);
				return false;
			}
			if (field1 != 16) {
				free(s);
				return ppu_asm_error_once(error, error_size,
							  "st_meta field stores are "
							  "verified only for 16-bit "
							  "source fields");
			}
			if (addr < 0x1800 || addr > 0x19fc || (addr & 3)) {
				free(s);
				return ppu_asm_error_once(
					error, error_size,
					"st_meta 16-bit address must be 4-aligned in "
					"0x1800..0x19fc");
			}
			*word = UINT64_C(0x0400000000000000) | (reg1 << 35) | (reg2 << 30) |
				((addr - 0x1800 + 1) << 4) | ((addr & 4) ? 0xd9 : 0x99);
		} else {
			if (!ppu_asm_parse_register(src, &reg1, error, error_size)) {
				free(s);
				return false;
			}
			if (addr < 0x1800 || addr > 0x19f8 || (addr & 7)) {
				free(s);
				return ppu_asm_error_once(error, error_size,
							  "st_meta word address must be "
							  "8-aligned in 0x1800..0x19f8");
			}
			*word = UINT64_C(0x040000000000001b) | (reg1 << 35) |
				((addr - 0x1800 + 1) << 4) | ((addr & 8) ? 0x9b : 0);
		}
		free(s);
		return true;
	}
	if (!strcmp(mnemonic, "mov_x") || !strcmp(mnemonic, "copy")) {
		const char *allowed[] = {"mode"};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 1, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		if (np != 2) {
			ppu_asm_free_operands(pos, np);
			ppu_asm_free_named(keys, vals, nn);
			return ppu_asm_error_once(error, error_size,
						  "%s expects DST_FIELD, SRC_FIELD[, mode=0|8]",
						  mnemonic);
		}
		if (!ppu_asm_parse_field(pos[0], &reg1, &reg2, &field1, "register field", error,
					 error_size) ||
		    !ppu_asm_parse_field(pos[1], &reg3, &reg4, &field2, "register field", error,
					 error_size))
			goto mxfail;
		if (reg1 >= 32 || field2 != field1) {
			ppu_asm_error_once(error, error_size,
					   "%s requires matching field widths and an "
					   "r0..r31 destination",
					   mnemonic);
			goto mxfail;
		}
		const char *ms;
		if (!ppu_asm_get_named_operand(keys, vals, nn, "mode", &ms))
			ms = "0";
		if (!ppu_asm_parse_integer(ms, "mode", &value1, error, error_size))
			goto mxfail;
		if (value1 != 0 && value1 != 8) {
			ppu_asm_error_once(error, error_size,
					   "%s is verified only for mode=0 (insert) or "
					   "mode=8 (extract)",
					   mnemonic);
			goto mxfail;
		}
		*word = UINT64_C(0x0500000000000000) | (reg1 << 46) | (reg2 << 41) | (reg3 << 35) |
			(reg4 << 30) | ((uint64_t)value1 << 12) |
			(!strcmp(mnemonic, "mov_x") ? 0x527 : 0x525) | (field1 - 1);
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return true;
	mxfail:
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return false;
	}
	if (!strcmp(mnemonic, "key_copy")) {
		ppu_asm_require_count(operand_count, 1, mnemonic, error, error_size);
		if (*error)
			return false;
		char *s = ppu_strdup(operands[0]);
		char *arrow = strstr(s, "<-");
		if (!arrow || strncasecmp(ppu_asm_trim(s), "KEY[0..", 7)) {
			free(s);
			return ppu_asm_error_once(
				error, error_size,
				"key_copy expects KEY[0..N] <- rN[msb:lsb], N=1..3");
		}
		*arrow = 0;
		char *left = ppu_asm_trim(s);
		char *end = strchr(left + 7, ']');
		if (end)
			*end = 0;
		int64_t last;
		if (!ppu_asm_parse_i64(left + 7, &last)) {
			free(s);
			return ppu_asm_error_once(
				error, error_size,
				"key_copy expects KEY[0..N] <- rN[msb:lsb], N=1..3");
		}
		uint64_t width = (uint64_t)last + 1;
		if (width < 2 || width > 4) {
			free(s);
			return ppu_asm_error_once(error, error_size,
						  "key_copy width must be 2, 3, or 4 bytes");
		}
		if (!ppu_asm_parse_field(ppu_asm_trim(arrow + 2), &reg1, &reg2, &field1,
					 "key_copy source field", error, error_size)) {
			free(s);
			return false;
		}
		if (field1 != width * 8) {
			free(s);
			return ppu_asm_error_once(error, error_size,
						  "key_copy source field width must match "
						  "the key byte range");
		}
		*word = UINT64_C(0x0550000000000000) | (reg1 << 35) | (reg2 << 30) |
			(0x520 | (width - 1));
		free(s);
		return true;
	}
	if (!strcmp(mnemonic, "st_pkt16")) {
		ppu_asm_require_count(operand_count, 1, mnemonic, error, error_size);
		if (*error)
			return false;
		char *s = ppu_strdup(operands[0]);
		char *arrow = strstr(s, "<-");
		if (!arrow) {
			free(s);
			return ppu_asm_error_once(error, error_size,
						  "st_pkt16 only supports the verified "
						  "form: st_pkt16 L2+14 <- rN");
		}
		*arrow = 0;
		char *l = ppu_asm_trim(s);
		char *r = ppu_asm_trim(arrow + 2);
		PpuBuffer canon;
		ppu_buf_init(&canon);
		for (char *p = l; *p; p++)
			if (!isspace((unsigned char)*p))
				ppu_buf_putc(&canon, (char)tolower((unsigned char)*p));
		if (strcmp(ppu_buf_cstr(&canon), "l2+14")) {
			ppu_buf_free(&canon);
			free(s);
			return ppu_asm_error_once(error, error_size,
						  "st_pkt16 only supports the verified "
						  "form: st_pkt16 L2+14 <- rN");
		}
		ppu_buf_free(&canon);
		if (!ppu_asm_parse_register(r, &reg1, error, error_size)) {
			free(s);
			return false;
		}
		*word = UINT64_C(0x04000000000001c9) | (reg1 << 35);
		free(s);
		return true;
	}
	return false;
#undef NEED
#undef I
}

static bool encode_load(const char *mnemonic, char **operands, size_t operand_count, uint64_t pc,
			const PpuAssembly *assembly, uint64_t *word, char *error, size_t error_size)
{
	(void)pc;
	(void)assembly;
	*word = 0;
	int64_t value1;
	int64_t value2;
	int64_t value3;
	int64_t value4;
	uint64_t reg1;
	uint64_t reg2;
	uint64_t reg3;
	uint64_t reg4;
	uint64_t field1;
	uint64_t field2;
	uint64_t field3 = 0;
#define I(value, what) (ppu_asm_parse_integer((value), (what), &value1, error, error_size))
#define NEED(value)                                                                                \
	do {                                                                                       \
		if (!I((value), #value))                                                           \
			return false;                                                              \
	} while (0)
	if (!strcmp(mnemonic, "ld_meta")) {
		const char *allowed[] = {"extra"};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 1, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		if (np != 2) {
			ppu_asm_free_operands(pos, np);
			ppu_asm_free_named(keys, vals, nn);
			return ppu_asm_error_once(
				error, error_size,
				"ld_meta expects rN, META[OFFSET][, extra=0x...]");
		}
		if (!ppu_asm_parse_destination_register(pos[0], &reg1, error, error_size) ||
		    !ppu_asm_parse_offset(pos[1], "META", 0, false, &reg2, error, error_size))
			goto lmdfail;
		if (reg2 >= 0x2000) {
			ppu_asm_error_once(error, error_size,
					   "ld_meta META offset out of range 0..0x1fff");
			goto lmdfail;
		}
		const char *ex;
		if (!ppu_asm_get_named_operand(keys, vals, nn, "extra", &ex))
			ex = "0";
		if (!ppu_asm_parse_integer(ex, "ld_meta extra bits", &value1, error, error_size))
			goto lmdfail;
		uint64_t modeled = UINT64_C(0x0700000000000523) | (reg1 << 46) | (reg2 << 16);
		if (value1 < 0 || ((uint64_t)value1 & modeled)) {
			ppu_asm_error_once(error, error_size,
					   "ld_meta extra bits overlap modeled fields");
			goto lmdfail;
		}
		*word = modeled | (uint64_t)value1;
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return true;
	lmdfail:
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return false;
	}
	if (!strcmp(mnemonic, "ld_pkt")) {
		static const char *const allowed[] = {
			"subop", "extra", "pkt_base", "width", "offset_mode",
		};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 5, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		if (np != 2) {
			ppu_asm_free_operands(pos, np);
			ppu_asm_free_named(keys, vals, nn);
			return ppu_asm_error_once(
				error, error_size,
				"ld_pkt expects rN|rN:rM, PKT[OFFSET][, subop=0x...][, "
				"width=N][, offset_mode=...]");
		}
		bool pair = false;
		char *colon = strchr(pos[0], ':');
		if (colon) {
			*colon = 0;
			char *ap = pos[0];
			char *bp = colon + 1;
			if (*ap == 'r' || *ap == 'R')
				ap++;
			if (*bp == 'r' || *bp == 'R')
				bp++;
			int64_t x;
			int64_t y;
			if (!ppu_asm_parse_i64(ap, &x) || !ppu_asm_parse_i64(bp, &y) || x < 0 ||
			    x >= 32 || y != x + 1) {
				ppu_asm_free_operands(pos, np);
				ppu_asm_free_named(keys, vals, nn);
				return ppu_asm_error_once(
					error, error_size,
					"ld_pkt register pair must be consecutive r0..r31 "
					"registers");
			}
			reg1 = (uint64_t)y;
			pair = true;
		} else {
			if (!ppu_asm_parse_destination_register(pos[0], &reg1, error, error_size))
				goto lpkfail;
		}
		const char *ns;
		if (!ppu_asm_get_named_operand(keys, vals, nn, "pkt_base", &ns))
			ns = "0x2800";
		if (!ppu_asm_parse_integer(ns, "ld_pkt pkt_base", &value1, error, error_size))
			goto lpkfail;
		if (value1 < 0 || value1 >= 0x3000) {
			ppu_asm_error_once(error, error_size,
					   "ld_pkt pkt_base out of range 0..0x2fff");
			goto lpkfail;
		}
		uint64_t base = (uint64_t)value1;
		if (!ppu_asm_parse_offset_range(pos[1], "PKT", base, true, &reg2, &field1, error,
						error_size))
			goto lpkfail;
		if (reg2 >= 0x3000) {
			ppu_asm_error_once(error, error_size,
					   "ld_pkt PKT offset out of range 0..0x2fff");
			goto lpkfail;
		}
		if (!ppu_asm_get_named_operand(keys, vals, nn, "subop", &ns))
			ns = "0x520";
		if (!ppu_asm_parse_integer(ns, "ld_pkt subop", &value1, error, error_size))
			goto lpkfail;
		if (value1 < 0 || value1 > 4095) {
			ppu_asm_error_once(error, error_size, "ld_pkt subop out of range 0..0xfff");
			goto lpkfail;
		}
		uint64_t sub = (uint64_t)value1;
		uint64_t width = (sub & 31) + 1;
		if (ppu_asm_get_named_operand(keys, vals, nn, "width", &ns)) {
			if (!ppu_asm_parse_integer(ns, "ld_pkt width", &value1, error, error_size))
				goto lpkfail;
			if ((uint64_t)value1 != width) {
				ppu_asm_error_once(
					error, error_size,
					"ld_pkt width does not match subop low five bits");
				goto lpkfail;
			}
		}
		if (pair && width != 8) {
			ppu_asm_error_once(error, error_size,
					   "ld_pkt register-pair form requires width=8 "
					   "(subop low five "
					   "bits 7)");
			goto lpkfail;
		}
		if (field1 && width != field1) {
			ppu_asm_error_once(error, error_size,
					   "ld_pkt subop low five bits do not match the packet "
					   "byte-range width");
			goto lpkfail;
		}
		if (ppu_asm_get_named_operand(keys, vals, nn, "offset_mode", &ns)) {
			const char *expected =
				width == 8 ? "low8_halfword" : "r6_base_low7_halfword";
			if (strcmp(ns, expected)) {
				ppu_asm_error_once(error, error_size,
						   "ld_pkt offset_mode must be '%s' for "
						   "width=%" PRIu64,
						   expected, width);
				goto lpkfail;
			}
		}
		if (!ppu_asm_get_named_operand(keys, vals, nn, "extra", &ns))
			ns = "0";
		if (!ppu_asm_parse_integer(ns, "ld_pkt extra bits", &value1, error, error_size))
			goto lpkfail;
		uint64_t modeled = UINT64_C(0x0700000000000000) | (reg1 << 46) | (reg2 << 16) | sub;
		if (value1 < 0 || ((uint64_t)value1 & modeled)) {
			ppu_asm_error_once(error, error_size,
					   "ld_pkt extra bits overlap modeled fields");
			goto lpkfail;
		}
		*word = modeled | (uint64_t)value1;
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return true;
	lpkfail:
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return false;
	}
	if (!strcmp(mnemonic, "ld_key")) {
		const char *allowed[] = {"low16"};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 1, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		const char *low;
		bool has = ppu_asm_get_named_operand(keys, vals, nn, "low16", &low);
		if (!((np == 3 && !nn) || (np == 2 && has))) {
			ppu_asm_free_operands(pos, np);
			ppu_asm_free_named(keys, vals, nn);
			return ppu_asm_error_once(
				error, error_size,
				"ld_key expects KEY[N], PKT[OFFSET], low16=0x...");
		}
		if (!ppu_asm_parse_key_selector(pos[0], &reg1, error, error_size) ||
		    !ppu_asm_parse_offset(pos[1], "PKT", 0x800, true, &reg2, error, error_size) ||
		    !ppu_asm_parse_integer(has ? low : pos[2], "ld_key low16", &value1, error,
					   error_size))
			goto lkyfail;
		if (reg2 >= 0x3000) {
			ppu_asm_error_once(error, error_size,
					   "ld_key PKT offset out of range 0..0x2fff");
			goto lkyfail;
		}
		if (value1 < 0 || value1 > 65535) {
			ppu_asm_error_once(error, error_size,
					   "ld_key low16 out of range 0..0xffff");
			goto lkyfail;
		}
		*word = UINT64_C(0x0750000000000000) | (reg1 << 44) | (reg2 << 16) |
			(uint64_t)value1;
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return true;
	lkyfail:
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return false;
	}
	if (!strcmp(mnemonic, "reg_copy")) {
		static const char *const allowed[] = {
			"mode",
			"subop",
		};
		char **pos = NULL;
		char *keys[16];
		char *vals[16];
		size_t np;
		size_t nn;
		if (!ppu_asm_split_named(operands, operand_count, allowed, 2, &pos, &np, keys, vals,
					 &nn, error, error_size))
			return false;
		const char *ms;
		const char *ss;
		bool hm = ppu_asm_get_named_operand(keys, vals, nn, "mode", &ms),
		     hs = ppu_asm_get_named_operand(keys, vals, nn, "subop", &ss);
		uint64_t width;
		if (np == 6 && !nn) {
			if (!ppu_asm_parse_destination_register(pos[0], &reg1, error, error_size) ||
			    !ppu_asm_parse_register(pos[2], &reg2, error, error_size))
				goto rcpfail;
			if (!ppu_asm_parse_integer(pos[1], "destination bit", &value1, error,
						   error_size) ||
			    !ppu_asm_parse_integer(pos[3], "source bit", &value2, error,
						   error_size) ||
			    !ppu_asm_parse_integer(pos[4], "reg_copy mode", &value3, error,
						   error_size) ||
			    !ppu_asm_parse_integer(pos[5], "reg_copy subop", &value4, error,
						   error_size))
				goto rcpfail;
			reg3 = (uint64_t)value2;
			reg4 = (uint64_t)value3;
			field2 = (uint64_t)value4;
			field1 = field2;
			width = (field1 & 31) + 1;
		} else if (np == 2 && hm && hs) {
			if (!ppu_asm_parse_field(pos[0], &reg1, &reg3, &width, "register field",
						 error, error_size) ||
			    !ppu_asm_parse_field(pos[1], &reg2, &reg4, &field2, "register field",
						 error, error_size))
				goto rcpfail;
			if (reg1 >= 32) {
				ppu_asm_error_once(error, error_size,
						   "reg_copy destination must be r0..r31");
				goto rcpfail;
			}
			if (field2 != width) {
				ppu_asm_error_once(error, error_size,
						   "reg_copy source and destination field "
						   "widths must match");
				goto rcpfail;
			}
			if (!ppu_asm_parse_integer(ms, "reg_copy mode", &value1, error,
						   error_size) ||
			    !ppu_asm_parse_integer(ss, "reg_copy subop", &value2, error,
						   error_size))
				goto rcpfail;
			field3 = (uint64_t)value1;
			field1 = (uint64_t)value2;
			if ((field1 & 31) + 1 != width) {
				ppu_asm_error_once(error, error_size,
						   "reg_copy subop low five bits do not match the "
						   "field width");
				goto rcpfail;
			}
		} else {
			ppu_asm_free_operands(pos, np);
			ppu_asm_free_named(keys, vals, nn);
			return ppu_asm_error_once(error, error_size,
						  "reg_copy expects DST_FIELD, SRC_FIELD, "
						  "mode=N, subop=0x...");
		}
		if (reg3 >= 32 || reg4 >= 32) {
			ppu_asm_error_once(error, error_size, "reg_copy field out of range");
			goto rcpfail;
		}
		if (np == 6)
			field3 = reg4;
		if (field3 > 15 || field1 > 4095) {
			ppu_asm_error_once(error, error_size, "reg_copy field out of range");
			goto rcpfail;
		}
		*word = ppu_enc_reg_copy(reg1, reg3, reg2, reg4, field3, field1);
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return true;
	rcpfail:
		ppu_asm_free_operands(pos, np);
		ppu_asm_free_named(keys, vals, nn);
		return false;
	}
	return ppu_asm_error_once(error, error_size, "unsupported instruction '%s'", mnemonic);
	return false;
#undef NEED
#undef I
}

bool ppu_asm_encode_instruction(const char *mnemonic, char **operands, size_t operand_count,
				uint64_t pc, const PpuAssembly *assembly, uint64_t *word,
				char *error, size_t error_size)
{
	if (encode_basic(mnemonic, operands, operand_count, pc, assembly, word, error, error_size))
		return true;
	if (*error)
		return false;
	if (encode_movi(mnemonic, operands, operand_count, pc, assembly, word, error, error_size))
		return true;
	if (*error)
		return false;
	if (encode_cbr(mnemonic, operands, operand_count, pc, assembly, word, error, error_size))
		return true;
	if (*error)
		return false;
	if (encode_branch(mnemonic, operands, operand_count, pc, assembly, word, error, error_size))
		return true;
	if (*error)
		return false;
	if (encode_alu(mnemonic, operands, operand_count, pc, assembly, word, error, error_size))
		return true;
	if (*error)
		return false;
	if (encode_store(mnemonic, operands, operand_count, pc, assembly, word, error, error_size))
		return true;
	if (*error)
		return false;
	if (encode_load(mnemonic, operands, operand_count, pc, assembly, word, error, error_size))
		return true;
	if (*error)
		return false;
	return ppu_asm_error_once(error, error_size, "unsupported instruction '%s'", mnemonic);
}
