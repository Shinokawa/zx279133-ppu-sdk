// SPDX-License-Identifier: MIT
// Backwards may-liveness over reachable microcode paths.

#define _POSIX_C_SOURCE 200809L
#include "liveness.h"
#include "assembler.h"
#include "isa.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

bool ppu_firmware_load(const char *path, PpuFirmware *f, char *err, size_t es)
{
	memset(f, 0, sizeof(*f));
	size_t len;
	unsigned char *d = (unsigned char *)ppu_read_file(path, &len);
	if (!len) {
		ppu_asm_set_error(err, es, "cannot read firmware %s", path);
		return false;
	}
	PpuWords w;
	if (!ppu_asm_parse_container(d, len, &w, err, es)) {
		free(d);
		return false;
	}
	free(d);
	f->words = w.items;
	f->count = w.count;
	f->loaded = w.loaded;
	return true;
}

void ppu_firmware_free(PpuFirmware *f)
{
	free(f->words);
	memset(f, 0, sizeof(*f));
}

static void eff_init(PpuEffects *e)
{
	memset(e, 0, sizeof(*e));
	e->successors = ppu_malloc(2 * sizeof(int));
}

static void eff_add_succ(PpuEffects *e, int x)
{
	for (size_t i = 0; i < e->successor_count; i++)
		if (e->successors[i] == x)
			return;
	e->successors = ppu_realloc(e->successors, (e->successor_count + 1) * sizeof(int));
	e->successors[e->successor_count++] = x;
}

static bool hw_entry(const PpuJson *hw, uint64_t word, PpuJson **out)
{
	*out = NULL;
	if (!hw)
		return false;
	PpuJson *words = ppu_json_obj_get(hw, "words");
	if (!words)
		return false;
	for (size_t i = 0; i < words->count; i++) {
		char *end;
		uint64_t v = strtoull(words->keys[i], &end, 0);
		if (!*end && v == word) {
			*out = words->items[i];
			return true;
		}
	}
	return false;
}

static PpuEffects effects_for(uint64_t word, size_t pc, size_t count, const PpuJson *hw, bool *used)
{
	PpuEffects e;
	eff_init(&e);
	PpuDecoded d = ppu_isa_decode(word);
	int fall = (pc + 1 < (size_t)count) ? (int)pc + 1 : -1;
	PpuJson *he = NULL;
	bool has = hw_entry(hw, word, &he);
	if (has && ppu_json_bool(ppu_json_obj_get(he, "hw_usable"), false)) {
		*used = true;
		PpuJson *r = ppu_json_obj_get(he, "reads");
		PpuJson *w = ppu_json_obj_get(he, "writes");
		if (r)
			for (size_t i = 0; i < r->count; i++) {
				int v = (int)r->items[i]->number;
				if (v < 0 || v > 63) {
					ppu_asm_set_error(NULL, 0, "bad");
					e.reads = UINT64_MAX;
					break;
				}
				e.reads |= UINT64_C(1) << v;
			}
		if (w)
			for (size_t i = 0; i < w->count; i++) {
				int v = (int)w->items[i]->number;
				if (v < 0 || v > 63) {
					e.writes = UINT64_MAX;
					break;
				}
				e.writes |= UINT64_C(1) << v;
			}
		if (!strcmp(d.family, "jmp") || !strcmp(d.family, "cbr") ||
		    !strcmp(d.family, "call")) {
			eff_add_succ(&e, (int)d.fields.target_pc);
			if (fall >= 0)
				eff_add_succ(&e, fall);
		} else if (!strcmp(d.family, "branch_bit") || !strcmp(d.family, "breg_branch")) {
			eff_add_succ(&e, (int)d.fields.yes_pc);
			eff_add_succ(&e, (int)d.fields.no_pc);
		} else if (!strcmp(d.family, "jr")) {
		} else if (fall >= 0)
			eff_add_succ(&e, fall);
		return e;
	}
	if (strcmp(d.confidence, "confirmed")) {
		if (d.fields.target_pc)
			eff_add_succ(&e, (int)d.fields.target_pc);
		if (d.fields.yes_pc)
			eff_add_succ(&e, (int)d.fields.yes_pc);
		if (d.fields.no_pc)
			eff_add_succ(&e, (int)d.fields.no_pc);
		if (fall >= 0)
			eff_add_succ(&e, fall);
		e.reads = UINT64_MAX;
		snprintf(e.reason, sizeof(e.reason), "%s is %s, not confirmed", d.family,
			 d.confidence);
		return e;
	}
	if (!strcmp(d.family, "nop") || !strcmp(d.family, "idle")) {
		if (fall >= 0)
			eff_add_succ(&e, fall);
		return e;
	}
	if (!strcmp(d.family, "movi") || !strcmp(d.family, "movi_clear") ||
	    !strcmp(d.family, "ld_meta") || !strcmp(d.family, "ld_pkt")) {
		if (fall >= 0)
			eff_add_succ(&e, fall);
		return e;
	}
	if (!strcmp(d.family, "mov")) {
		e.reads = UINT64_C(1) << d.fields.src_reg;
		if (fall >= 0)
			eff_add_succ(&e, fall);
		return e;
	}
	if (!strcmp(d.family, "reg_copy")) {
		e.reads = UINT64_C(1) << d.fields.src_reg;
		if (fall >= 0)
			eff_add_succ(&e, fall);
		return e;
	}
	if (!strcmp(d.family, "cbr")) {
		e.reads = UINT64_C(1) << d.fields.src_reg;
		eff_add_succ(&e, (int)d.fields.target_pc);
		if (fall >= 0)
			eff_add_succ(&e, fall);
		if (d.fields.imm_hi)
			snprintf(e.reason, sizeof(e.reason),
				 "CBR imm_hi is a raw, unverified field");
		return e;
	}
	if (!strcmp(d.family, "breg_branch")) {
		e.reads = UINT64_C(1) << d.fields.src_reg;
		eff_add_succ(&e, (int)d.fields.yes_pc);
		eff_add_succ(&e, (int)d.fields.no_pc);
		return e;
	}
	if (!strcmp(d.family, "jmp")) {
		eff_add_succ(&e, (int)d.fields.target_pc);
		if (d.fields.cur_pc_plus_1 != pc + 1) {
			e.reads = UINT64_MAX;
			if (fall >= 0)
				eff_add_succ(&e, fall);
			snprintf(e.reason, sizeof(e.reason),
				 "JMP embedded current-PC field differs from its selected slot");
		}
		return e;
	}
	if (!strcmp(d.family, "jr")) {
		e.reads = UINT64_C(1) << d.fields.src_reg;
		return e;
	}
	if (!strcmp(d.family, "call")) {
		e.reads = UINT64_MAX;
		eff_add_succ(&e, (int)d.fields.target_pc);
		if (fall >= 0)
			eff_add_succ(&e, fall);
		snprintf(e.reason, sizeof(e.reason),
			 "CALL condition bits and callee register effects are not modeled");
		return e;
	}
	if (!strcmp(d.family, "branch_bit")) {
		e.reads = UINT64_MAX;
		eff_add_succ(&e, (int)d.fields.yes_pc);
		eff_add_succ(&e, (int)d.fields.no_pc);
		snprintf(e.reason, sizeof(e.reason),
			 "branch_bit has an implicit status input not identified by isa.py");
		return e;
	}
	if (!strcmp(d.family, "ld_key")) {
		e.reads = UINT64_MAX;
		if (fall >= 0)
			eff_add_succ(&e, fall);
		snprintf(e.reason, sizeof(e.reason),
			 "ld_key result register and low16 semantics are not modeled");
		return e;
	}
	e.reads = UINT64_MAX;
	if (fall >= 0)
		eff_add_succ(&e, fall);
	snprintf(e.reason, sizeof(e.reason), "confirmed %s has no explicit liveness model",
		 d.family);
	return e;
}

static uint64_t full_kills(const PpuDecoded *d)
{
	PpuFields *f = (PpuFields *)&d->fields;
	if (!strcmp(d->family, "movi"))
		return f->dst_bit == 0 && f->width == 32 ? (UINT64_C(1) << f->dst_reg) : 0;
	if (!strcmp(d->family, "movi_clear")) {
		if (f->width != 32)
			return 0;
		uint64_t k = UINT64_C(1) << f->dst_reg;
		if ((f->addr16 & 1) && f->dst_reg)
			k |= UINT64_C(1) << (f->dst_reg - 1);
		return k;
	}
	if (!strcmp(d->family, "ld_meta"))
		return UINT64_C(1) << f->dst_reg;
	if (!strcmp(d->family, "ld_pkt")) {
		if (f->width_bytes == 4)
			return UINT64_C(1) << f->dst_reg;
		if (f->width_bytes == 8)
			return f->dst_reg ? (UINT64_C(3) << (f->dst_reg - 1))
					  : (UINT64_C(1) << f->dst_reg);
		return 0;
	}
	if (!strcmp(d->family, "mov"))
		return UINT64_C(1) << f->dst_reg;
	if (!strcmp(d->family, "reg_copy"))
		return f->mode4 == 8 && f->dst_bit == 0 ? (UINT64_C(1) << f->dst_reg) : 0;
	return 0;
}

static PpuEffects instruction_effects(uint64_t word, size_t pc, size_t count, const PpuJson *hw,
				      bool *used)
{
	PpuEffects e = effects_for(word, pc, count, hw, used);
	if (word == UINT64_C(0x0018000000000000)) {
		free(e.successors);
		eff_init(&e);
		snprintf(e.reason, sizeof(e.reason), "commit_eop ends the packet (HW F16)");
		return e;
	}
	uint64_t top = word >> 48;
	uint64_t sub = word & 0xfff;
	uint64_t src = (word >> 35) & 63;
	if (top == 0x0400 && ((sub & 0xff) == 0x1b || (sub & 0xff) == 0x9b)) {
		free(e.successors);
		eff_init(&e);
		e.reads = UINT64_C(1) << src;
		if (pc + 1 < count)
			eff_add_succ(&e, (int)pc + 1);
		snprintf(e.reason, sizeof(e.reason), "verified ST_META form (HW F11)");
		return e;
	}
	if (top == 0x0400 && sub == 0x1c9) {
		free(e.successors);
		eff_init(&e);
		e.reads = (UINT64_C(1) << src) | (UINT64_C(1) << 6);
		if (pc + 1 < count)
			eff_add_succ(&e, (int)pc + 1);
		snprintf(e.reason, sizeof(e.reason), "verified ST_PKT16 form (HW F12)");
		return e;
	}
	PpuDecoded d = ppu_isa_decode(word);
	if (e.reads != UINT64_MAX) {
		if (!strcmp(d.family, "ld_pkt") && d.fields.width_bytes != 8)
			e.reads |= UINT64_C(1) << 6;
		if (!strcmp(d.family, "reg_copy") && d.fields.mode4 != 8)
			e.reads |= UINT64_C(1) << d.fields.dst_reg;
		if (!strcmp(d.confidence, "confirmed"))
			e.writes = full_kills(&d);
	}
	return e;
}

static int cmp_int(const void *a, const void *b)
{
	int x = *(const int *)a;
	int y = *(const int *)b;
	return x < y ? -1 : x > y;
}

static PpuJson *bits_array(uint64_t bits)
{
	PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
	for (int i = 0; i < 64; i++)
		if (bits & (UINT64_C(1) << i))
			ppu_json_add(a, NULL, ppu_json_int_new(i));
	return a;
}

static PpuJson *int_array(const int *v, size_t n)
{
	PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
	for (size_t i = 0; i < n; i++)
		ppu_json_add(a, NULL, ppu_json_int_new(v[i]));
	return a;
}

PpuJson *ppu_liveness_analyze_words(const uint64_t *words, size_t count, uint64_t hook,
				    const PpuJson *hw, char *err, size_t es)
{
	if (!count) {
		ppu_asm_set_error(err, es, "firmware word list is empty");
		return NULL;
	}
	if (hook + 1 >= count) {
		ppu_asm_set_error(err, es, "hook_pc must have an in-range hook_pc+1 continuation");
		return NULL;
	}
	PpuDecoded *dec = ppu_malloc(count * sizeof(*dec));
	PpuEffects *eff = ppu_calloc(count, sizeof(*eff));
	bool *reach = ppu_calloc(count, 1), *has = ppu_calloc(count, 1),
	     *hwused = ppu_calloc(count, 1);
	int **succs = ppu_calloc(count, sizeof(int *));
	size_t *sn = ppu_calloc(count, sizeof(size_t));
	char **reasons = ppu_calloc(count, sizeof(char *));
	int *external = ppu_calloc(count, sizeof(int));
	size_t *en = ppu_calloc(count, sizeof(size_t));
	int *pending = ppu_malloc(count * sizeof(int));
	size_t pn = 0;
	pending[pn++] = (int)hook;
	size_t hw_count = 0;
	for (size_t pc = 0; pc < count; pc++)
		dec[pc] = ppu_isa_decode(words[pc]);
	while (pn) {
		int ip = pending[--pn];
		size_t pc = (size_t)ip;
		if (reach[pc])
			continue;
		reach[pc] = true;
		bool used = false;
		eff[pc] = instruction_effects(words[pc], pc, count, hw, &used);
		if (used) {
			hwused[pc] = true;
			hw_count++;
		}
		bool escaped = false;
		for (size_t j = 0; j < eff[pc].successor_count; j++)
			if (eff[pc].successors[j] < 0 || (size_t)eff[pc].successors[j] >= count) {
				escaped = true;
				external[pc] = eff[pc].successors[j];
				en[pc]++;
			}
		bool unknown_fall = pc + 1 == count && words[pc] != UINT64_C(0x0018000000000000) &&
				    strcmp(dec[pc].family, "jr") && strcmp(dec[pc].family, "jmp") &&
				    strcmp(dec[pc].family, "call") &&
				    strcmp(dec[pc].family, "branch_bit") &&
				    strcmp(dec[pc].family, "breg_branch");
		if (escaped || unknown_fall) {
			eff[pc].reads = UINT64_MAX;
			reasons[pc] = ppu_strdup(
				escaped ? "control flow leaves the analyzed firmware word range"
					: "fall-through leaves the analyzed firmware word range");
		} else if (eff[pc].reason[0])
			reasons[pc] = ppu_strdup(eff[pc].reason);
		succs[pc] = ppu_malloc(eff[pc].successor_count * sizeof(int));
		for (size_t j = 0; j < eff[pc].successor_count; j++) {
			int t = eff[pc].successors[j];
			if (t >= 0 && (size_t)t < count)
				succs[pc][sn[pc]++] = t;
		}
		qsort(succs[pc], sn[pc], sizeof(int), cmp_int);
		for (size_t j = 0; j < sn[pc]; j++)
			pending[pn++] = succs[pc][j];
	}
	uint64_t *live = ppu_calloc(count, sizeof(uint64_t));
	bool changed = true;
	while (changed) {
		changed = false;
		for (size_t pc = count; pc > 0; pc--) {
			size_t at = pc - 1;
			if (!reach[at])
				continue;
			uint64_t out = 0;
			for (size_t j = 0; j < sn[at]; j++)
				out |= live[succs[at][j]];
			uint64_t val = (out & ~eff[at].writes) | eff[at].reads;
			if (val != live[at]) {
				live[at] = val;
				changed = true;
			}
		}
	}
	uint64_t entry = live[hook];
	uint64_t freebits = 0;
	for (int i = 0; i < 32; i++)
		if (!(entry & (UINT64_C(1) << i)))
			freebits |= UINT64_C(1) << i;
	size_t unknown = 0;
	size_t barriers = 0;
	size_t returns = 0;
	size_t exts = 0;
	for (size_t i = 0; i < count; i++)
		if (reach[i]) {
			if (strcmp(dec[i].confidence, "confirmed") && !hwused[i])
				unknown++;
			if (reasons[i])
				barriers++;
			if (!strcmp(dec[i].family, "jr"))
				returns++;
			if (en[i])
				exts++;
		}
	PpuJson *r = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(r, "hook_pc", ppu_json_int_new((int64_t)hook));
	ppu_json_add(r, "entry_pc", ppu_json_int_new((int64_t)hook));
	ppu_json_add(r, "live_in", bits_array(entry));
	ppu_json_add(r, "free", bits_array(freebits));
	ppu_json_add(r, "unknown_words_on_paths", ppu_json_int_new((int64_t)unknown));
	const char *conf = !barriers ? "high" : freebits ? "static-conservative" : "low";
	ppu_json_add(r, "confidence", ppu_json_string_new(conf));
	ppu_json_add(
		r, "reachable_words",
		ppu_json_int_new(
			(int64_t)(size_t)(live[hook] == UINT64_MAX ? 0 : 0))); /* replaced below */
	size_t reachable_count = 0;
	for (size_t i = 0; i < count; i++)
		if (reach[i])
			reachable_count++;
	ppu_json_obj_get(r, "reachable_words")->type = PPU_JSON_NUMBER;
	free(ppu_json_obj_get(r, "reachable_words")->text);
	char num[32];
	snprintf(num, sizeof(num), "%zu", reachable_count);
	ppu_json_obj_get(r, "reachable_words")->text = ppu_strdup(num);
	ppu_json_obj_get(r, "reachable_words")->number = (double)reachable_count;
	ppu_json_add(r, "conservative_barriers", ppu_json_int_new((int64_t)barriers));
	ppu_json_add(r, "unresolved_returns", ppu_json_int_new((int64_t)returns));
	PpuJson *ex = ppu_json_new(PPU_JSON_ARRAY);
	size_t nex = 0;
	for (size_t i = 0; i < count && nex < 32; i++)
		if (reach[i] && strcmp(dec[i].confidence, "confirmed") && !hwused[i]) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			ppu_json_add(o, "pc", ppu_json_int_new((int64_t)i));
			char w[32];
			snprintf(w, sizeof(w), "0x%016" PRIx64, words[i]);
			ppu_json_add(o, "word", ppu_json_string_new(w));
			ppu_json_add(o, "family", ppu_json_string_new(dec[i].family));
			ppu_json_add(o, "confidence", ppu_json_string_new(dec[i].confidence));
			ppu_json_add(ex, NULL, o);
			nex++;
		}
	ppu_json_add(r, "unknown_word_examples", ex);
	ppu_json_add(r, "unknown_word_examples_truncated", ppu_json_bool_new(unknown > nex));
	PpuJson *be = ppu_json_new(PPU_JSON_ARRAY);
	size_t nb = 0;
	for (size_t i = 0; i < count && nb < 32; i++)
		if (reach[i] && reasons[i]) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			ppu_json_add(o, "pc", ppu_json_int_new((int64_t)i));
			ppu_json_add(o, "reason", ppu_json_string_new(reasons[i]));
			ppu_json_add(be, NULL, o);
			nb++;
		}
	ppu_json_add(r, "barrier_examples", be);
	ppu_json_add(r, "barrier_examples_truncated", ppu_json_bool_new(barriers > nb));
	PpuJson *ee = ppu_json_new(PPU_JSON_ARRAY);
	size_t ne = 0;
	for (size_t i = 0; i < count && ne < 32; i++)
		if (reach[i] && en[i]) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			ppu_json_add(o, "pc", ppu_json_int_new((int64_t)i));
			ppu_json_add(o, "targets", int_array(&external[i], en[i]));
			ppu_json_add(ee, NULL, o);
			ne++;
		}
	ppu_json_add(r, "external_target_examples", ee);
	ppu_json_add(r, "external_target_examples_truncated", ppu_json_bool_new(exts > ne));
	PpuJson *lim = ppu_json_new(PPU_JSON_ARRAY);
	char b[256];
	snprintf(b, sizeof(b), "Only words 0..%zu of the supplied firmware sequence are analyzed.",
		 count - 1);
	ppu_json_add(lim, NULL, ppu_json_string_new(b));
	ppu_json_add(lim, NULL,
		     ppu_json_string_new(
			     "CALL targets and fall-through are both followed; callee effects "
			     "are not invented."));
	ppu_json_add(
		lim, NULL,
		ppu_json_string_new(
			"JR is treated as the confirmed fixed return word and stops that path."));
	ppu_json_add(
		lim, NULL,
		ppu_json_string_new("free contains only allocatable SPRs r0..r31; RES r32..r63 are "
				    "never allocated."));
	if (barriers)
		ppu_json_add(lim, NULL,
			     ppu_json_string_new("Low confidence: at least one reachable word has "
						 "unknown/partial or implicit register effects."));
	ppu_json_add(r, "limitations", lim);
	if (hw) {
		ppu_json_add(r, "hw_verified_words_on_paths", ppu_json_int_new((int64_t)hw_count));
		ppu_json_add(r, "hw_observation_words_used", ppu_json_int_new((int64_t)hw_count));
	}
	for (size_t i = 0; i < count; i++) {
		free(eff[i].successors);
		free(succs[i]);
		free(reasons[i]);
	}
	free(dec);
	free(eff);
	free(reach);
	free(has);
	free(hwused);
	free(succs);
	free(sn);
	free(reasons);
	free(external);
	free(en);
	free(pending);
	free(live);
	return r;
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

PpuJson *ppu_liveness_analyze_firmware(const char *path, const char *hw_path, char *err, size_t es)
{
	PpuFirmware f;
	if (!ppu_firmware_load(path, &f, err, es))
		return NULL;
	if (f.count < 5272 || f.loaded != 5272) {
		ppu_asm_set_error(
			err, es, "%s: need 5272 community words with header load count 5272", path);
		ppu_firmware_free(&f);
		return NULL;
	}
	PpuJson *hw = NULL;
	if (hw_path) {
		size_t len;
		char *text = ppu_read_file(hw_path, &len);
		if (!text) {
			ppu_asm_set_error(err, es, "cannot read HW observations %s", hw_path);
			ppu_firmware_free(&f);
			return NULL;
		}
		hw = ppu_json_parse(text, err, es);
		free(text);
		if (!hw || !ppu_json_obj_get(hw, "words")) {
			ppu_asm_set_error(err, es, "%s: missing words object", hw_path);
			ppu_json_free(hw);
			ppu_firmware_free(&f);
			return NULL;
		}
	}
	PpuJson *r = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(r, "schema", ppu_json_int_new(1));
	ppu_json_add(r, "firmware", ppu_json_string_new(base_name(path)));
	size_t len;
	unsigned char *bytes = (unsigned char *)ppu_read_file(path, &len);
	char sha[65];
	ppu_sha256_hex(bytes, len, sha);
	free(bytes);
	ppu_json_add(r, "firmware_sha256", ppu_json_string_new(sha));
	ppu_json_add(r, "firmware_crc32", ppu_json_string_new("0x00000000"));
	char crc[32];
	uint32_t c = 0;
	FILE *fp = fopen(path, "rb");
	if (fp) {
		unsigned char buf[4096];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), fp)))
			c = ppu_crc32(c, buf, n);
		fclose(fp);
	}
	snprintf(crc, sizeof(crc), "0x%08x", c);
	free(ppu_json_obj_get(r, "firmware_crc32")->text);
	ppu_json_obj_get(r, "firmware_crc32")->text = ppu_strdup(crc);
	ppu_json_obj_get(r, "firmware_crc32")->number = (double)c;
	ppu_json_add(r, "analyzed_words", ppu_json_int_new(5272));
	ppu_json_add(r, "raw_register_count", ppu_json_int_new(64));
	ppu_json_add(r, "allocatable_register_count", ppu_json_int_new(32));
	PpuJson *hooks = ppu_json_new(PPU_JSON_OBJECT);
	static const char *const names[] = {
		"lan_ingress",
		"lan_egress",
		"routed_fastpath",
	};
	int pcs[] = {10, 561, 935};
	for (int i = 0; i < 3; i++) {
		PpuJson *h =
			ppu_liveness_analyze_words(f.words, 5272, (uint64_t)pcs[i], hw, err, es);
		if (!h) {
			ppu_json_free(hw);
			ppu_json_free(r);
			ppu_firmware_free(&f);
			return NULL;
		}
		ppu_json_add(h, "hook", ppu_json_string_new(names[i]));
		char k[16];
		snprintf(k, sizeof(k), "%d", pcs[i]);
		ppu_json_add(hooks, k, h);
	}
	ppu_json_add(r, "hooks", hooks);
	if (hw) {
		ppu_json_add(r, "hw_observations", ppu_json_string_new(hw_path));
		ppu_json_add(r, "hw_observation_words",
			     ppu_json_int_new((int64_t)ppu_json_obj_get(hw, "words")->count));
	}
	const char *emp_path = ppu_data_path("hook-registers-empirical.json");
	size_t elen;
	char *etext = ppu_read_file(emp_path, &elen);
	if (etext) {
		PpuJson *emp = ppu_json_parse(etext, NULL, 0);
		free(etext);
		if (emp) {
			PpuJson *eh = ppu_json_obj_get(emp, "hooks");
			if (eh)
				for (size_t i = 0; i < eh->count; i++) {
					PpuJson *h = ppu_json_obj_get(hooks, eh->keys[i]);
					if (h)
						ppu_json_add(h, "empirical",
							     ppu_json_copy(eh->items[i]));
				}
			ppu_json_add(r, "empirical_source",
				     ppu_json_string_new("hook-registers-empirical.json"));
			ppu_json_free(emp);
		}
	}
	ppu_json_free(hw);
	ppu_firmware_free(&f);
	ppu_json_sort(r);
	return r;
}

int ppu_liveness_cli(int argc, char **argv)
{
	const char *binary = NULL;
	const char *out = "hook-registers.json";
	const char *hw = NULL;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--binary")) {
			if (++i >= argc)
				return 2;
			binary = argv[i];
		} else if (!strcmp(argv[i], "--out")) {
			if (++i >= argc)
				return 2;
			out = argv[i];
		} else if (!strcmp(argv[i], "--hw-observations")) {
			if (++i >= argc)
				return 2;
			hw = argv[i];
		} else
			return 2;
	}
	if (!binary)
		binary = "firmware/community-mcode_intel.bin";
	char err[PPU_ERROR_SIZE] = {0};
	PpuJson *r = ppu_liveness_analyze_firmware(binary, hw, err, sizeof(err));
	if (!r) {
		fprintf(stderr, "liveness: error: %s\n", err);
		return 2;
	}
	char *s = ppu_json_pretty(r);
	if (ppu_write_file(out, s, strlen(s))) {
		fprintf(stderr, "liveness: error: %s\n", strerror(errno));
		return 2;
	}
	free(s);
	PpuJson *hooks = ppu_json_obj_get(r, "hooks");
	static const char *const keys[] = {
		"10",
		"561",
		"935",
	};
	for (int i = 0; i < 3; i++) {
		PpuJson *h = ppu_json_obj_get(hooks, keys[i]);
		printf("hook %s (%s): free=%zu live_in=%zu unknown=%zu confidence=%s\n", keys[i],
		       ppu_json_string(ppu_json_obj_get(h, "hook"), ""),
		       (size_t)ppu_json_obj_get(h, "free")->count,
		       (size_t)ppu_json_obj_get(h, "live_in")->count,
		       (size_t)ppu_json_number(ppu_json_obj_get(h, "unknown_words_on_paths"), 0),
		       ppu_json_string(ppu_json_obj_get(h, "confidence"), ""));
	}
	printf("wrote %s\n", out);
	ppu_json_free(r);
	return 0;
}
