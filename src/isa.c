// SPDX-License-Identifier: MIT
// Instruction decoders, register effects, and word encoders.

#define _POSIX_C_SOURCE 200809L
#include "isa.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static PpuDecoded isa_raw_decoded(uint64_t w, const char *family)
{
	PpuDecoded d = {0};
	d.word = w;
	d.opcode = (unsigned)(w >> 56);
	d.top16 = (unsigned)((w >> 48) & 0xffff);
	d.family = family;
	d.mnemonic = "raw";
	d.confidence = "encoding-only";
	d.fields.dst_reg = (w >> 46) & 31;
	d.fields.dst_bit = (w >> 41) & 31;
	d.fields.src_reg = (w >> 35) & 63;
	d.fields.src_bit = (w >> 30) & 31;
	d.fields.addr16 = (w >> 16) & 0x3fff;
	d.fields.subop12 = w & 0xfff;
	return d;
}

static uint64_t alu_subop(uint64_t width)
{
	return (width <= 8 ? 0xe0 : width <= 16 ? 0x1e0 : 0x3e0) | (width - 1);
}

static bool st_meta_fields(uint64_t w, PpuFields *f, char **err)
{
	(void)err;
	if ((w >> 48) != 0x0400)
		return false;
	uint64_t sub = w & 0xfff;
	uint64_t low = sub & 0xff;
	uint64_t addr = 0x1800 + ((sub >> 4) - 1);
	uint64_t src = (w >> 35) & 63;
	if ((low == 0x1b || low == 0x9b) && !(addr & 7)) {
		uint64_t expected = (addr & 8) ? 0x9b : 0x1b;
		uint64_t modeled = UINT64_C(0x0400000000000000) | (src << 35) | sub;
		if (low == expected && !(w & ~modeled)) {
			memset(f, 0, sizeof(*f));
			f->src_reg = src;
			f->meta_addr = addr;
			f->width = 32;
			f->lane = "word";
			f->subop12 = sub;
			return true;
		}
	}
	if ((low == 0x99 || low == 0xd9) && !(addr & 3)) {
		uint64_t expected = (addr & 4) ? 0xd9 : 0x99;
		uint64_t sbit = (w >> 30) & 31;
		uint64_t modeled = UINT64_C(0x0400000000000000) | (src << 35) | (sbit << 30) | sub;
		if (low == expected && !(w & ~modeled)) {
			memset(f, 0, sizeof(*f));
			f->src_reg = src;
			f->src_bit = sbit;
			f->meta_addr = addr;
			f->width = 16;
			f->lane = (addr & 4) ? "lo" : "hi";
			f->subop12 = sub;
			return true;
		}
	}
	return false;
}

static void cbr_fields(uint64_t w, PpuFields *f)
{
	f->imm6 = (w >> 5) & 63;
	f->imm5 = f->imm6 & 31;
	f->imm_hi = (w >> 19) & 0x7ff;
	f->target_pc = (((w >> 41) & 0xff) << 6) | ((w >> 13) & 63);
	f->src_reg = (w >> 35) & 63;
	f->src_bit = (w >> 30) & 31;
	f->imm16 = (f->imm_hi << 5) | f->imm5;
	f->width = (w & 31) + 1;
}

PpuDecoded ppu_isa_decode(uint64_t w)
{
	PpuDecoded d = {0};
	d.word = w;
	d.opcode = (unsigned)(w >> 56);
	d.top16 = (unsigned)((w >> 48) & 0xffff);
	PpuFields f = {0};
	f.dst_reg = (w >> 46) & 31;
	f.dst_bit = (w >> 41) & 31;
	f.src_reg = (w >> 35) & 63;
	f.src_bit = (w >> 30) & 31;
	f.addr16 = (w >> 16) & 0x3fff;
	f.subop12 = w & 0xfff;
	if (w == PPU_NOP_WORD) {
		d.family = "nop";
		d.mnemonic = "nop";
		d.confidence = "confirmed";
		return d;
	}
	if (w == PPU_IDLE_WORD) {
		d.family = "idle";
		d.mnemonic = "idle";
		d.confidence = "confirmed";
		return d;
	}
	if (w == PPU_RET_WORD) {
		d.family = "jr";
		d.mnemonic = "jr";
		d.confidence = "confirmed";
		f.src_reg = 1;
		d.fields = f;
		d.note = "The fixed word is used as both ret and jr r1 in community sources.";
		return d;
	}
	if (w == UINT64_C(0x0018000000000000)) {
		d.family = "commit_eop";
		d.mnemonic = "commit_eop";
		d.confidence = "confirmed";
		return d;
	}
	uint64_t zsdt = (w >> 29) & 0x7ff;
	uint64_t zmodel = UINT64_C(0x0018000000000004) | UINT64_C(0x00800000) | (zsdt << 29);
	if (d.opcode == 0 && d.top16 == 0x0018 && (w & 0xfff) == 4 && w == zmodel) {
		d.family = "zcam_lookup";
		d.mnemonic = "zcam_lookup";
		d.confidence = "confirmed";
		f.sdt = zsdt;
		d.fields = f;
		return d;
	}
	if (d.opcode == 0) {
		if (d.top16 >= 0x0010 && d.top16 <= 0x0017) {
			f.width = (w & 31) + 1;
			f.imm16 = 0;
			f.pair_clear = (f.width == 32 && (f.addr16 & 1));
			d.family = "movi_clear";
			d.mnemonic = "movi";
			d.confidence = "confirmed";
			d.fields = f;
			d.pair_clear = f.pair_clear;
			d.note = "Zero-immediate MOVI clears a field, or r[dst-1]:r[dst] when "
				 "width=32 and addr16 bit0=1 (HW-observed).";
			return d;
		}
		d = isa_raw_decoded(w, "raw_op00");
		return d;
	}
	if (d.opcode == 1) {
		if ((w & UINT64_C(0xffff800000007fff)) ==
		    (UINT64_C(0x0108000000000520) & UINT64_C(0xffff800000007fff))) {
			d.family = "jmp";
			d.mnemonic = "jmp";
			d.confidence = "confirmed";
			f.target_pc = (w >> 15) & 0xffff;
			f.cur_pc_plus_1 = (w >> 31) & 0xffff;
			d.fields = f;
			return d;
		}
		if (d.top16 == 0x0108 && (w & 31) == 0) {
			d.family = "breg_branch";
			d.mnemonic = "breg_branch";
			d.confidence = "confirmed";
			f.yes_pc = (w >> 15) & 0xffff;
			f.no_pc = (w >> 31) & 0xffff;
			f.src_reg = (w >> 10) & 31;
			f.src_bit = (w >> 5) & 31;
			d.fields = f;
			d.note = "Field layout is confirmed; branch polarity is preserved by "
				 "yes/no ordering in annotations.";
			return d;
		}
		if (d.top16 >= 0x0100 && d.top16 <= 0x0107 && f.subop12 >= 0x520 &&
		    f.subop12 <= 0x52f) {
			d.family = "movi";
			d.mnemonic = "movi";
			d.confidence = "confirmed";
			f.imm16 = (w >> 25) & 0xffff;
			f.mode4 = (w >> 12) & 15;
			f.width = (w & 31) + 1;
			d.fields = f;
			d.note = "mode4=8 zero-extends the immediate; other modes replace the "
				 "decoded field (HW-observed).";
			return d;
		}
		if ((w & UINT64_C(0xffff0000000000)) ==
		    (UINT64_C(0x0110000000000000) & UINT64_C(0xffff0000000000))) {
			d.family = "call";
			d.mnemonic = "call";
			d.confidence = "confirmed";
			f.target_pc = (w >> 15) & 0xffff;
			f.cond_bits = w & 0x7fff;
			d.fields = f;
			return d;
		}
		if ((w & UINT64_C(0xffff000000f800)) ==
		    ((UINT64_C(0x0108000000000000) | 0x2800) & UINT64_C(0x00ffff000000f800))) {
			d.family = "branch_bit";
			d.mnemonic = "branch_bit";
			d.confidence = "confirmed";
			f.yes_pc = (w >> 15) & 0xffff;
			f.no_pc = (w >> 31) & 0xffff;
			f.bit = (w >> 5) & 15;
			f.want_one = (w & 0x2800) != 0;
			d.fields = f;
			d.want_one = f.want_one;
			return d;
		}
		d = isa_raw_decoded(w, "raw_op01");
		return d;
	}
	if (d.opcode == 2) {
		if ((w & UINT64_C(0xfff0000000000000)) == UINT64_C(0x0290000000000000)) {
			cbr_fields(w, &f);
			if (d.top16 == 0x0290) {
				d.family = "cbr";
				d.mnemonic = "cbr";
				d.confidence = "confirmed";
				f.neq = (f.imm6 & 0x20) != 0;
				d.fields = f;
				d.neq = f.neq;
				d.note = "Bit 10 selects NEQ; the 16-bit immediate is (imm_hi << "
					 "5) | imm5.";
				return d;
			}
			f.cond_bits = (w >> 5) & 0x7ff;
			uint64_t cond = (w >> 10) & 7;
			d.family = "cbr";
			d.mnemonic = "cbr";
			if (d.top16 == 0x0298 && cond >= 4 && cond <= 7) {
				f.condition = cond == 4	  ? "gt"
					      : cond == 5 ? "ge"
					      : cond == 6 ? "lt"
							  : "le";
				f.neq = false;
				d.has_condition = true;
				d.confidence = "confirmed";
				d.note = "Unsigned extended compare; condition codes 4/5/6/7 are "
					 ">/>=/</<=.";
			} else {
				d.confidence = "partial";
				d.note = "Extended compare conditions reuse bits beyond the "
					 "confirmed equality layout.";
			}
			d.fields = f;
			return d;
		}
		if (d.top16 >= 0x0200 && d.top16 <= 0x021f) {
			f.imm8 = (w >> 14) & 0xff;
			f.imm12 = (w >> 14) & 0xfff;
			f.width = (w & 31) + 1;
			f.op_field = (w >> 48) & 0xff;
			f.subtract = ((w >> 52) & 1) != 0;
			d.family = "alu_imm";
			d.mnemonic = "alu_imm";
			d.confidence = f.subop12 == alu_subop(f.width) ? "confirmed" : "partial";
			d.fields = f;
			d.subtract = f.subtract;
			d.note = "Field add/sub immediate; hardware conformance covers 8/16-bit "
				 "fields.";
			return d;
		}
		d = isa_raw_decoded(w, "raw_op02");
		return d;
	}
	if (d.opcode == 3) {
		f.imm_raw16 = (w >> 16) & 0xffff;
		d.family = "st_pkt_imm";
		d.mnemonic = "st_pkt_imm";
		d.confidence = "partial";
		d.fields = f;
		d.note = "Packet immediate store family is confirmed; full offset/immediate "
			 "packing is pending.";
		return d;
	}
	if (d.opcode == 4) {
		if (w == UINT64_C(0x0408000018d8061f)) {
			d.family = "clr_meta";
			d.mnemonic = "clr_meta";
			d.confidence = "annotated";
			f.meta_addr = 0x18d8;
			d.fields = f;
			return d;
		}
		if (d.top16 == 0x0408 && (f.subop12 == 0x00d || f.subop12 == 0x08d ||
					  f.subop12 == 0x0cd || f.subop12 == 0x14d)) {
			d.family = "memmove";
			d.mnemonic = "memmove";
			d.confidence = "partial";
			d.fields = f;
			d.note = "Six-byte packet memmove family; operand packing is pending.";
			return d;
		}
		if (f.subop12 == 0x1c9) {
			d.family = "st_pkt_reg";
			d.mnemonic = "st_pkt_reg";
			d.confidence = "partial";
			d.fields = f;
			d.note = "Packet store from SPR low 16 bits; offset packing is pending.";
			return d;
		}
		if (st_meta_fields(w, &f, NULL)) {
			d.family = "st_meta";
			d.mnemonic = "st_meta";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "32-bit word store or 16-bit source-field store; address selects "
				 "the lane.";
			return d;
		}
		if (d.top16 == 0x0400) {
			d.family = "st_meta";
			d.mnemonic = "st_meta";
			d.confidence = "partial";
			d.fields = f;
			d.note = "Unmodeled metadata-store variant.";
			return d;
		}
		d = isa_raw_decoded(w, "raw_op04");
		return d;
	}
	if (d.opcode == 5) {
		uint64_t mm = UINT64_C(0x050000000000053f) | (f.dst_reg << 46) | (f.src_reg << 35);
		if (f.subop12 == 0x53f && d.top16 >= 0x0500 && d.top16 <= 0x0507 && !(w & ~mm)) {
			d.family = "mov";
			d.mnemonic = "mov";
			d.confidence = "confirmed";
			d.fields = f;
			return d;
		}
		if (f.subop12 == 0x527 && d.top16 >= 0x0500 && d.top16 <= 0x0507) {
			f.width = (w & 31) + 1;
			f.mode4 = (w >> 12) & 15;
			d.family = "mov_x";
			d.mnemonic = "mov_x";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "mode4=0 inserts the field; mode4=8 zero-extends it into the "
				 "destination.";
			return d;
		}
		if (f.subop12 == 0x525 && d.top16 >= 0x0500 && d.top16 <= 0x0507) {
			f.width = (w & 31) + 1;
			f.mode4 = (w >> 12) & 15;
			d.family = "copy";
			d.mnemonic = "copy";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "mode4=0 inserts the field; mode4=8 zero-extends it into the "
				 "destination.";
			return d;
		}
		if (d.top16 >= 0x0500 && d.top16 <= 0x0507 && f.subop12 >= 0x520 &&
		    f.subop12 <= 0x52f) {
			f.width = (w & 31) + 1;
			f.mode4 = (w >> 12) & 15;
			d.family = "reg_copy";
			d.mnemonic = "reg_copy";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "Generic register-field copy layout; semantics vary by subop12.";
			return d;
		}
		uint64_t km = UINT64_C(0x0550000000000000) | (f.src_reg << 35) | (f.src_bit << 30) |
			      f.subop12;
		if (d.top16 == 0x0550 &&
		    (f.subop12 == 0x521 || f.subop12 == 0x522 || f.subop12 == 0x523) &&
		    !(w & ~km)) {
			f.width_bytes = (f.subop12 & 31) + 1;
			f.width = f.width_bytes * 8;
			f.key_first = 0;
			d.family = "key_copy";
			d.mnemonic = "key_copy";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "Copies a 2/3/4-byte low source field to KEY[0..width-1].";
			return d;
		}
		d = isa_raw_decoded(w, "raw_op05");
		return d;
	}
	if (d.opcode == 6) {
		if (d.top16 == 0x0690) {
			d.family = "breg";
			d.mnemonic = "breg";
			d.confidence = "partial";
			d.fields = f;
			d.note = "BREG compare/branch family; condition packing is pending.";
			return d;
		}
		f.operation = (w >> 52) & 15;
		f.width = (w & 31) + 1;
		f.aux16 = (w >> 16) & 0xffff;
		f.aux_low8 = (w >> 16) & 0xff;
		f.src_b_reg = (w >> 24) & 63;
		uint64_t model = (f.dst_reg << 46) | (f.src_reg << 35) | (f.src_b_reg << 24) |
				 (f.aux_low8 << 16) | f.subop12;
		uint64_t residual = w & ~model;
		if (f.operation == 0 && f.aux_low8 == 0x80 && f.src_b_reg == 20 && f.width == 8) {
			d.family = "alu_add";
			d.mnemonic = "alu_add";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "r[dst][23:16] = r[dst][7:0] + r[src][src_bit+7:src_bit].";
			return d;
		}
		if (residual == UINT64_C(0x0620000000000000) && f.width == 32) {
			d.family = "xor_r";
			d.mnemonic = "xor_r";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "Full-word XOR of the two decoded source registers.";
			return d;
		}
		if (residual == UINT64_C(0x0628000000000000) && f.width == 32 &&
		    f.subop12 == 0x3ff) {
			d.family = "and_r";
			d.mnemonic = "and_r";
			d.confidence = "confirmed";
			d.fields = f;
			d.note = "Full-word AND of the two decoded source registers.";
			return d;
		}
		d.family = "alu_reg";
		d.mnemonic = "alu_reg";
		d.confidence = "partial";
		d.fields = f;
		return d;
	}
	if (d.opcode == 7) {
		if (d.top16 >= 0x0750 && d.top16 <= 0x0755) {
			d.family = "ld_key";
			d.mnemonic = "ld_key";
			d.confidence = "confirmed";
			f.selector = (w >> 44) & 63;
			f.offset = f.addr16;
			f.low16 = w & 0xffff;
			d.fields = f;
			return d;
		}
		if (f.addr16 < 0x2000 && f.subop12 == 0x523) {
			uint64_t modeled =
				UINT64_C(0x0700000000000523) | (f.dst_reg << 46) | (f.addr16 << 16);
			uint64_t extra = w & ~modeled;
			f.meta_addr = f.addr16;
			f.extra_bits = extra;
			d.has_extra = extra != 0;
			d.family = "ld_meta";
			d.mnemonic = "ld_meta";
			d.confidence = "confirmed";
			d.fields = f;
			return d;
		}
		bool confirmed = (w & 0xf000) == 0;
		f.offset = f.addr16;
		f.high4 = (w >> 12) & 15;
		f.width_bytes = (f.subop12 & 31) + 1;
		f.offset_mode = (f.subop12 & 31) == 7 ? "low8_halfword" : "r6_base_low7_halfword";
		f.key_first = 0;
		f.width_bytes = (f.subop12 & 31) + 1;
		f.register_count = (f.subop12 & 31) == 7 ? 2 : 1;
		uint64_t modeled = UINT64_C(0x0700000000000000) | (f.dst_reg << 46) |
				   (f.addr16 << 16) | f.subop12;
		uint64_t extra = w & ~modeled;
		f.extra_bits = extra;
		d.has_extra = extra != 0;
		d.family = "ld_pkt";
		d.mnemonic = "ld_pkt";
		d.confidence = confirmed ? "confirmed" : "partial";
		d.fields = f;
		d.note = "Width 1/4 byte offset = r6[23:16] + ((addr16 & 0x7f) >> 1); width 1 "
			 "replaces the low 8 bits; width 8 uses (addr16 & 0xff) >> 1 and writes "
			 "r[dst-1]:r[dst] (HW-observed).";
		return d;
	}
	return isa_raw_decoded(w, "unknown");
}

PpuRegAccess ppu_isa_register_accesses(const PpuDecoded *d)
{
	PpuRegAccess a = {0};
	PpuFields *f = (PpuFields *)&d->fields;
	const char *fam = d->family;
	if (d->word == PPU_TRAP_WORD || !strcmp(fam, "nop") || !strcmp(fam, "idle") ||
	    !strcmp(fam, "jmp") || !strcmp(fam, "branch_bit") || !strcmp(fam, "commit_eop") ||
	    !strcmp(fam, "clr_meta"))
		return a;
	if (!strcmp(fam, "jr")) {
		a.reads = UINT64_C(1) << f->src_reg;
		return a;
	}
	if (!strcmp(fam, "movi") || !strcmp(fam, "movi_clear")) {
		a.writes = UINT64_C(1) << f->dst_reg;
		if (!strcmp(fam, "movi_clear") && d->pair_clear && f->dst_reg)
			a.writes |= UINT64_C(1) << (f->dst_reg - 1);
		return a;
	}
	if (!strcmp(fam, "ld_meta")) {
		a.writes = UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "ld_pkt")) {
		a.writes = UINT64_C(1) << f->dst_reg;
		if (f->register_count == 2 && f->dst_reg)
			a.writes |= UINT64_C(1) << (f->dst_reg - 1);
		if (f->width_bytes != 8)
			a.reads |= UINT64_C(1) << 6;
		return a;
	}
	if (!strcmp(fam, "mov")) {
		a.reads = UINT64_C(1) << f->src_reg;
		a.writes = UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "reg_copy")) {
		a.reads = UINT64_C(1) << f->src_reg;
		a.writes = UINT64_C(1) << f->dst_reg;
		if (f->mode4 != 8)
			a.reads |= UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "cbr") || !strcmp(fam, "breg_branch")) {
		a.reads = UINT64_C(1) << f->src_reg;
		return a;
	}
	if (!strcmp(fam, "alu_imm")) {
		a.reads = UINT64_C(1) << f->src_reg;
		a.writes = UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "alu_add")) {
		a.reads = (UINT64_C(1) << f->dst_reg) | (UINT64_C(1) << f->src_reg);
		a.writes = UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "xor_r") || !strcmp(fam, "and_r")) {
		a.reads = (UINT64_C(1) << f->src_reg) | (UINT64_C(1) << f->src_b_reg);
		a.writes = UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "alu_reg")) {
		a.writes = UINT64_C(1) << f->dst_reg;
		if (d->top16 == 0x0620) {
			a.reads = (UINT64_C(1) << f->dst_reg) |
				  (UINT64_C(1) << ((d->word >> 24) & 31));
			return a;
		}
		if (d->top16 == 0x0601) {
			a.reads = (UINT64_C(1) << f->dst_reg) | (UINT64_C(1) << f->src_reg);
			return a;
		}
		a.reads_unknown = a.writes_unknown = true;
		return a;
	}
	if (!strcmp(fam, "breg")) {
		a.reads = (UINT64_C(1) << f->src_reg) | (UINT64_C(1) << f->dst_reg);
		return a;
	}
	if (!strcmp(fam, "mov_x")) {
		a.reads = UINT64_C(1) << f->src_reg;
		a.writes = UINT64_C(1) << f->dst_reg;
		if (f->mode4 != 8)
			a.reads |= UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "copy")) {
		a.reads = UINT64_C(1) << f->src_reg;
		a.writes = UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "key_copy")) {
		a.reads = UINT64_C(1) << f->src_reg;
		return a;
	}
	if (!strcmp(fam, "st_meta")) {
		a.reads = UINT64_C(1) << f->src_reg;
		return a;
	}
	if (!strcmp(fam, "st_pkt_reg")) {
		a.reads = (UINT64_C(1) << f->src_reg) | (UINT64_C(1) << 6);
		return a;
	}
	if (!strcmp(fam, "st_pkt_imm") || !strcmp(fam, "memmove")) {
		a.reads = UINT64_C(1) << 6;
		return a;
	}
	if (!strcmp(fam, "zcam_lookup")) {
		a.writes = (UINT64_C(1) << 36) | (UINT64_C(1) << 37) | (UINT64_C(1) << 38) |
			   (UINT64_C(1) << 39);
		return a;
	}
	if (!strcmp(fam, "raw_op05") && (f->subop12 == 0x53f || f->subop12 == 0x537 ||
					 f->subop12 == 0x53b || f->subop12 == 0x53c)) {
		a.reads = UINT64_C(1) << f->src_reg;
		a.writes = UINT64_C(1) << f->dst_reg;
		return a;
	}
	if (!strcmp(fam, "call") || !strcmp(fam, "ld_key")) {
		a.reads_unknown = a.writes_unknown = true;
		return a;
	}
	a.reads_unknown = a.writes_unknown = true;
	return a;
}

uint64_t ppu_enc_jmp(uint64_t t, uint64_t c)
{
	return UINT64_C(0x0108000000000520) | ((c + 1) << 31) | (t << 15);
}

uint64_t ppu_enc_cbr(uint64_t t, uint64_t s, uint64_t l, uint64_t w, uint64_t i, uint64_t h)
{
	return UINT64_C(0x0290000000000000) | (((t >> 6) & 255) << 41) | ((s & 63) << 35) |
	       ((l & 31) << 30) | (h << 19) | ((t & 63) << 13) | ((i & 63) << 5) | ((w - 1) & 31);
}

uint64_t ppu_enc_movi(uint64_t d, uint64_t b, uint64_t w, uint64_t i, uint64_t m)
{
	uint64_t mask = w >= 16 ? 0xffff : ((UINT64_C(1) << w) - 1);
	return UINT64_C(0x0100000000000520) | ((d & 31) << 46) | ((b & 31) << 41) |
	       ((i & mask) << 25) | ((m & 15) << 12) | ((w - 1) & 31);
}

uint64_t ppu_enc_branch_bit(uint64_t y, uint64_t n, uint64_t b, bool one)
{
	uint64_t yes = one ? y : n;
	uint64_t no = one ? n : y;
	return UINT64_C(0x0108000000000000) | (no << 31) | (yes << 15) | UINT64_C(0x2800) |
	       ((b & 15) << 5);
}

uint64_t ppu_enc_breg_branch(uint64_t y, uint64_t n, uint64_t s, uint64_t b)
{
	return UINT64_C(0x0108000000000000) | (n << 31) | (y << 15) | ((s & 31) << 10) |
	       ((b & 31) << 5);
}

uint64_t ppu_enc_call(uint64_t t, uint64_t c)
{
	return UINT64_C(0x0110000000000000) | (t << 15) | (c & 0x7fff);
}

uint64_t ppu_enc_reg_copy(uint64_t d, uint64_t db, uint64_t s, uint64_t sb, uint64_t m,
			  uint64_t sub)
{
	return UINT64_C(0x0500000000000000) | ((d & 31) << 46) | ((db & 31) << 41) |
	       ((s & 63) << 35) | ((sb & 31) << 30) | ((m & 15) << 12) | sub;
}
