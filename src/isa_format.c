// SPDX-License-Identifier: MIT
// Canonical assembler-v2 text and verified-store formatting.

#define _POSIX_C_SOURCE 200809L
#include "isa.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static void field_name(PpuBuffer *b, uint64_t r, uint64_t lsb, uint64_t width)
{
	if (width == 1)
		ppu_buf_printf(b, "r%" PRIu64 "[%" PRIu64 "]", r, lsb);
	else
		ppu_buf_printf(b, "r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "]", r, lsb + width - 1, lsb);
}

static const char *target_name(uint64_t v, const char *(*fmt)(uint64_t, void *), void *arg,
			       char tmp[32])
{
	if (fmt)
		return fmt(v, arg);
	snprintf(tmp, 32, "%" PRIu64, v);
	return tmp;
}

bool ppu_isa_encodable(const PpuDecoded *d)
{
	static const char *names[] = {
		"nop",	   "idle",    "jr",	     "jmp",	    "movi",
		"cbr",	   "call",    "branch_bit",  "ld_meta",	    "ld_pkt",
		"ld_key",  "mov",     "breg_branch", "reg_copy",    "movi_clear",
		"alu_imm", "alu_add", "xor_r",	     "and_r",	    "st_meta",
		"mov_x",   "copy",    "key_copy",    "zcam_lookup", "commit_eop"};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (!strcmp(d->family, names[i]))
			return true;
	return false;
}

static uint64_t alu_subop(uint64_t w)
{
	return (w <= 8 ? 0xe0 : w <= 16 ? 0x1e0 : 0x3e0) | (w - 1);
}

uint64_t ppu_isa_encode_decoded(const PpuDecoded *d, char *err, size_t errsz)
{
	PpuFields *f = (PpuFields *)&d->fields;
	const char *fam = d->family;
	if (!strcmp(fam, "nop"))
		return 0;
	if (!strcmp(fam, "idle"))
		return PPU_IDLE_WORD;
	if (!strcmp(fam, "jr"))
		return PPU_RET_WORD;
	if (!strcmp(fam, "jmp"))
		return ppu_enc_jmp(f->target_pc, f->cur_pc_plus_1 - 1);
	if (!strcmp(fam, "movi"))
		return ppu_enc_movi(f->dst_reg, f->dst_bit, f->width, f->imm16, f->mode4);
	if (!strcmp(fam, "movi_clear")) {
		uint64_t w = UINT64_C(0x0010000000000000) | (f->dst_reg << 46) |
			     (f->dst_bit << 41) | f->addr16 | (f->width - 1);
		if (d->pair_clear)
			w |= UINT64_C(1) << 16;
		return w;
	}
	if (!strcmp(fam, "cbr")) {
		if (strcmp(d->confidence, "confirmed")) {
			snprintf(err, errsz, "extended CBR conditions are not encodable yet");
			return 0;
		}
		if (d->has_condition) {
			uint64_t code = !strcmp(f->condition, "gt")   ? 4
					: !strcmp(f->condition, "ge") ? 5
					: !strcmp(f->condition, "lt") ? 6
								      : 7;
			return UINT64_C(0x0298000000000000) | (((f->target_pc >> 6) & 255) << 41) |
			       (f->src_reg << 35) | (f->src_bit << 30) | (f->imm_hi << 19) |
			       ((f->target_pc & 63) << 13) | ((f->imm16 & 31) << 5) | (code << 10) |
			       (f->width - 1);
		}
		return ppu_enc_cbr(f->target_pc, f->src_reg, f->src_bit, f->width, f->imm6,
				   f->imm_hi);
	}
	if (!strcmp(fam, "call"))
		return ppu_enc_call(f->target_pc, f->cond_bits);
	if (!strcmp(fam, "branch_bit"))
		return ppu_enc_branch_bit(f->yes_pc, f->no_pc, f->bit, f->want_one);
	if (!strcmp(fam, "breg_branch"))
		return ppu_enc_breg_branch(f->yes_pc, f->no_pc, f->src_reg, f->src_bit);
	if (!strcmp(fam, "ld_meta"))
		return UINT64_C(0x0700000000000523) | (f->dst_reg << 46) | (f->meta_addr << 16) |
		       (d->has_extra ? f->extra_bits : 0);
	if (!strcmp(fam, "ld_pkt")) {
		if (f->high4) {
			snprintf(err, errsz, "extended LD_PKT high bits are not encodable yet");
			return 0;
		}
		return UINT64_C(0x0700000000000000) | (f->dst_reg << 46) | (f->offset << 16) |
		       f->subop12 | (d->has_extra ? f->extra_bits : 0);
	}
	if (!strcmp(fam, "ld_key"))
		return UINT64_C(0x0750000000000000) | (f->selector << 44) | (f->offset << 16) |
		       f->low16;
	if (!strcmp(fam, "mov"))
		return UINT64_C(0x050000000000053f) | (f->dst_reg << 46) | (f->src_reg << 35);
	if (!strcmp(fam, "alu_imm"))
		return UINT64_C(0x0200000000000000) | (f->dst_reg << 46) | (f->dst_bit << 41) |
		       (f->src_reg << 35) | (f->src_bit << 30) | ((uint64_t)d->subtract << 52) |
		       (f->imm12 << 14) | alu_subop(f->width);
	if (!strcmp(fam, "alu_add"))
		return UINT64_C(0x0600000000000000) | (f->dst_reg << 46) | (f->dst_bit << 41) |
		       (f->src_reg << 35) | (f->src_bit << 30) | UINT64_C(0x14800000) |
		       alu_subop(f->width);
	if (!strcmp(fam, "xor_r") || !strcmp(fam, "and_r"))
		return (!strcmp(fam, "xor_r") ? UINT64_C(0x0620000000000000)
					      : UINT64_C(0x0628000000000000)) |
		       (f->dst_reg << 46) | (f->src_reg << 35) | (f->aux16 << 16) | UINT64_C(0x3ff);
	if (!strcmp(fam, "st_meta")) {
		uint64_t addr = f->meta_addr;
		uint64_t low =
			f->width == 32 ? ((addr & 8) ? 0x9b : 0x1b) : ((addr & 4) ? 0xd9 : 0x99);
		uint64_t sb = f->width == 32 ? 0 : f->src_bit;
		return UINT64_C(0x0400000000000000) | (f->src_reg << 35) | (sb << 30) |
		       ((addr - 0x1800 + 1) << 4) | low;
	}
	if (!strcmp(fam, "mov_x") || !strcmp(fam, "copy"))
		return UINT64_C(0x0500000000000000) | (f->dst_reg << 46) | (f->dst_bit << 41) |
		       (f->src_reg << 35) | (f->src_bit << 30) | (f->mode4 << 12) |
		       (!strcmp(fam, "mov_x") ? 0x527 : 0x525) | (f->width - 1);
	if (!strcmp(fam, "key_copy"))
		return UINT64_C(0x0550000000000000) | (f->src_reg << 35) | (f->src_bit << 30) |
		       f->subop12;
	if (!strcmp(fam, "zcam_lookup"))
		return UINT64_C(0x0018000000000004) | UINT64_C(0x00800000) | (f->sdt << 29);
	if (!strcmp(fam, "commit_eop"))
		return UINT64_C(0x0018000000000000);
	if (!strcmp(fam, "reg_copy"))
		return ppu_enc_reg_copy(f->dst_reg, f->dst_bit, f->src_reg, f->src_bit, f->mode4,
					f->subop12);
	snprintf(err, errsz, "family '%s' is not encodable", fam);
	return 0;
}

char *ppu_isa_format_instruction(const PpuDecoded *d, const char *(*fmt)(uint64_t, void *),
				 void *arg)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	PpuFields *f = (PpuFields *)&d->fields;
	const char *fam = d->family;
	if (d->word == PPU_TRAP_WORD) {
		ppu_buf_puts(&b, "trap");
		return ppu_buf_take(&b);
	}
	if (!ppu_isa_encodable(d) || strcmp(d->confidence, "confirmed")) {
		ppu_buf_printf(&b, ".word 0x%016" PRIx64 " ; %s (%s)", d->word, fam, d->confidence);
		if (d->note && *d->note)
			ppu_buf_printf(&b, ": %s", d->note);
		return ppu_buf_take(&b);
	}
	if (!strcmp(fam, "nop"))
		ppu_buf_puts(&b, "nop");
	else if (!strcmp(fam, "idle"))
		ppu_buf_puts(&b, "idle");
	else if (!strcmp(fam, "jr"))
		ppu_buf_puts(&b, "jr");
	else if (!strcmp(fam, "jmp")) {
		char t[32];
		ppu_buf_printf(&b, "jmp %s", target_name(f->target_pc, fmt, arg, t));
	} else if (!strcmp(fam, "movi")) {
		ppu_buf_puts(&b, "movi ");
		field_name(&b, f->dst_reg, f->dst_bit, f->width);
		ppu_buf_printf(&b, ", 0x%" PRIx64, f->imm16);
		if (f->mode4)
			ppu_buf_printf(&b, ", mode=%" PRIu64, f->mode4);
	} else if (!strcmp(fam, "movi_clear")) {
		if (d->pair_clear)
			ppu_buf_printf(&b, "clr r%" PRIu64 ":r%" PRIu64, f->dst_reg - 1,
				       f->dst_reg);
		else {
			ppu_buf_puts(&b, "clr ");
			field_name(&b, f->dst_reg, f->dst_bit, f->width);
		}
	} else if (!strcmp(fam, "cbr")) {
		const char *op = d->has_condition ? f->condition : (d->neq ? "!=" : "==");
		if (!strcmp(op, "gt"))
			op = ">";
		else if (!strcmp(op, "ge"))
			op = ">=";
		else if (!strcmp(op, "lt"))
			op = "<";
		else if (!strcmp(op, "le"))
			op = "<=";
		char t[32];
		if (f->width == 1)
			ppu_buf_printf(&b, "cbr r%" PRIu64 "[%" PRIu64 "] %s 0x%" PRIx64 " -> %s",
				       f->src_reg, f->src_bit, op, f->imm16,
				       target_name(f->target_pc, fmt, arg, t));
		else
			ppu_buf_printf(&b,
				       "cbr r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "] %s 0x%" PRIx64
				       " -> %s",
				       f->src_reg, f->src_bit + f->width - 1, f->src_bit, op,
				       f->imm16, target_name(f->target_pc, fmt, arg, t));
	} else if (!strcmp(fam, "call")) {
		char t[32];
		ppu_buf_printf(&b, "call %s, cond=0x%04" PRIx64,
			       target_name(f->target_pc, fmt, arg, t), f->cond_bits);
	} else if (!strcmp(fam, "branch_bit")) {
		char y[32];
		char n[32];
		ppu_buf_printf(&b, "branch_bit %s, %s, bit=%" PRIu64 ", want=%d",
			       target_name(f->yes_pc, fmt, arg, y),
			       target_name(f->no_pc, fmt, arg, n), f->bit, f->want_one);
	} else if (!strcmp(fam, "breg_branch")) {
		char y[32];
		char n[32];
		ppu_buf_printf(&b, "breg_branch %s, %s, r%" PRIu64 "[%" PRIu64 "]",
			       target_name(f->yes_pc, fmt, arg, y),
			       target_name(f->no_pc, fmt, arg, n), f->src_reg, f->src_bit);
	} else if (!strcmp(fam, "ld_meta")) {
		ppu_buf_printf(&b, "ld_meta r%" PRIu64 ", META[0x%" PRIx64 "]", f->dst_reg,
			       f->meta_addr);
		if (d->has_extra)
			ppu_buf_printf(&b, ", extra=0x%" PRIx64, f->extra_bits);
	} else if (!strcmp(fam, "ld_pkt")) {
		ppu_buf_puts(&b, "ld_pkt ");
		if (f->register_count == 2)
			ppu_buf_printf(&b, "r%" PRIu64 ":r%" PRIu64, f->dst_reg - 1, f->dst_reg);
		else
			ppu_buf_printf(&b, "r%" PRIu64, f->dst_reg);
		ppu_buf_printf(&b,
			       ", PKT[0x%" PRIx64 "], subop=0x%03" PRIx64 ", width=%" PRIu64
			       ", offset_mode=%s",
			       f->offset, f->subop12, f->width_bytes, f->offset_mode);
		if (d->has_extra)
			ppu_buf_printf(&b, ", extra=0x%" PRIx64, f->extra_bits);
	} else if (!strcmp(fam, "ld_key"))
		ppu_buf_printf(&b,
			       "ld_key KEY[%" PRIu64 "], PKT[0x%" PRIx64 "], low16=0x%04" PRIx64,
			       f->selector, f->offset, f->low16);
	else if (!strcmp(fam, "mov"))
		ppu_buf_printf(&b, "mov r%" PRIu64 ", r%" PRIu64, f->dst_reg, f->src_reg);
	else if (!strcmp(fam, "alu_imm")) {
		ppu_buf_printf(&b,
			       "%s r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "], r%" PRIu64 "[%" PRIu64
			       ":%" PRIu64 "], 0x%" PRIx64,
			       d->subtract ? "sub_imm" : "add_imm", f->dst_reg,
			       f->dst_bit + f->width - 1, f->dst_bit, f->src_reg,
			       f->src_bit + f->width - 1, f->src_bit, f->imm12);
	} else if (!strcmp(fam, "alu_add"))
		ppu_buf_printf(&b,
			       "add_r r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "], r%" PRIu64 "[%" PRIu64
			       ":0], r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "]",
			       f->dst_reg, f->dst_bit + f->width - 1, f->dst_bit, f->dst_reg,
			       f->width - 1, f->src_reg, f->src_bit + f->width - 1, f->src_bit);
	else if (!strcmp(fam, "xor_r") || !strcmp(fam, "and_r"))
		ppu_buf_printf(&b, "%s r%" PRIu64 ", r%" PRIu64 ", r%" PRIu64, fam, f->dst_reg,
			       f->src_reg, f->src_b_reg);
	else if (!strcmp(fam, "st_meta")) {
		ppu_buf_printf(&b, "st_meta META[0x%" PRIx64 "] <- ", f->meta_addr);
		if (f->width == 16)
			ppu_buf_printf(&b, "r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "]", f->src_reg,
				       f->src_bit + 15, f->src_bit);
		else
			ppu_buf_printf(&b, "r%" PRIu64, f->src_reg);
	} else if (!strcmp(fam, "mov_x") || !strcmp(fam, "copy")) {
		ppu_buf_printf(&b, "%s ", fam);
		field_name(&b, f->dst_reg, f->dst_bit, f->width);
		ppu_buf_puts(&b, ", ");
		field_name(&b, f->src_reg, f->src_bit, f->width);
		ppu_buf_printf(&b, ", mode=%" PRIu64, f->mode4);
	} else if (!strcmp(fam, "key_copy")) {
		field_name(&b, f->src_reg, f->src_bit, f->width);
		ppu_buf_printf(
			&b, "key_copy KEY[0..%" PRIu64 "] <- r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "]",
			f->width_bytes - 1, f->src_reg, f->src_bit + f->width - 1,
			f->src_bit); /* rebuilt below */
	} else if (!strcmp(fam, "zcam_lookup"))
		ppu_buf_printf(&b, "zcam_lookup %" PRIu64, f->sdt);
	else if (!strcmp(fam, "commit_eop"))
		ppu_buf_puts(&b, "commit_eop");
	else if (!strcmp(fam, "reg_copy")) {
		ppu_buf_puts(&b, "reg_copy ");
		field_name(&b, f->dst_reg, f->dst_bit, f->width);
		ppu_buf_puts(&b, ", ");
		field_name(&b, f->src_reg, f->src_bit, f->width);
		ppu_buf_printf(&b, ", mode=%" PRIu64 ", subop=0x%03" PRIx64, f->mode4, f->subop12);
	}
	/* key_copy needs KEY before the source; fix the one deliberately simple case. */
	if (!strcmp(fam, "key_copy")) {
		ppu_buf_free(&b);
		ppu_buf_init(&b);
		ppu_buf_printf(
			&b, "key_copy KEY[0..%" PRIu64 "] <- r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "]",
			f->width_bytes - 1, f->src_reg, f->src_bit + f->width - 1, f->src_bit);
	}
	return ppu_buf_take(&b);
}

char *ppu_isa_format_decoded(const PpuDecoded *d)
{
	char *s = ppu_isa_format_instruction(d, NULL, NULL);
	return s;
}

bool ppu_isa_decode_st_meta(uint64_t w, uint64_t *address, uint64_t *reg)
{
	if ((w >> 48) != 0x0400)
		return false;
	uint64_t sub = w & 0xfff;
	uint64_t low = sub & 0xff;
	if (low != 0x1b && low != 0x9b)
		return false;
	uint64_t hi = sub >> 4;
	uint64_t addr = 0x1800 | (hi & 0xf8);
	if (hi != addr - 0x1800 + 1 || low != ((addr & 8) ? 0x9b : 0x1b))
		return false;
	uint64_t r = (w >> 35) & 63;
	uint64_t modeled = UINT64_C(0x0400000000000000) | (r << 35) | sub;
	if (w & ~modeled & PPU_WORD_MASK)
		return false;
	*address = addr;
	*reg = r;
	return true;
}

bool ppu_isa_decode_st_pkt16(uint64_t w, uint64_t *r)
{
	if ((w & ~UINT64_C(0x000001f800000000)) != UINT64_C(0x04000000000001c9))
		return false;
	*r = (w >> 35) & 63;
	return true;
}

char *ppu_isa_format_verified_store(uint64_t w)
{
	uint64_t a;
	uint64_t r;
	if (ppu_isa_decode_st_meta(w, &a, &r)) {
		char *s = ppu_malloc(80);
		snprintf(s, 80, "st_meta META[0x%" PRIx64 "] <- r%" PRIu64, a, r);
		return s;
	}
	if (ppu_isa_decode_st_pkt16(w, &r)) {
		char *s = ppu_malloc(80);
		snprintf(s, 80, "st_pkt16 L2+14 <- r%" PRIu64, r);
		return s;
	}
	return NULL;
}
