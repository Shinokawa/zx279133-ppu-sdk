// SPDX-License-Identifier: MIT
// JSON and human-readable formatting for PPU Lab results.

#define _POSIX_C_SOURCE 200809L
#include "sdk_internal.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

PpuJson *ppu_lab_json_u32_array(const uint32_t *v, size_t n)
{
	PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
	for (size_t i = 0; i < n; i++)
		ppu_json_add(a, NULL, ppu_json_int_new(v[i]));
	return a;
}

static PpuJson *json_int_array(const int *v, size_t n)
{
	PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
	for (size_t i = 0; i < n; i++)
		ppu_json_add(a, NULL, ppu_json_int_new(v[i]));
	return a;
}

PpuJson *ppu_lab_json_block(const PpuLabBlock *b)
{
	PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(o, "pc", ppu_json_int_new(b->pc));
	uint64_t w[4];
	for (int i = 0; i < 4; i++)
		w[i] = b->words[i];
	(void)w;
	PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
	for (int i = 0; i < 4; i++)
		ppu_json_add(a, NULL, ppu_json_int_new((int64_t)b->words[i]));
	ppu_json_add(o, "words", a);
	return o;
}

PpuJson *ppu_lab_json_info(const PpuLabInfo *i)
{
	PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(o, "firmware_crc", ppu_json_int_new(i->firmware_crc));
	ppu_json_add(o, "version_major", ppu_json_int_new(i->version_major));
	ppu_json_add(o, "version_minor", ppu_json_int_new(i->version_minor));
	ppu_json_add(o, "abi", ppu_json_int_new(i->abi));
	ppu_json_add(o, "region", json_int_array(i->region, 2));
	ppu_json_add(o, "program", json_int_array(i->program, 2));
	ppu_json_add(o, "tramp", ppu_json_int_new(i->tramp));
	ppu_json_add(o, "guard", json_int_array(i->guard, 2));
	ppu_json_add(o, "trap", ppu_json_int_new((int64_t)i->trap));
	ppu_json_add(o, "shadow_valid", ppu_json_bool_new(i->shadow_valid));
	ppu_json_add(o, "attached", ppu_json_int_new(i->attached));
	ppu_json_add(o, "entry", ppu_json_int_new(i->entry));
	ppu_json_add(o, "lease_left_ms", ppu_json_int_new(i->lease_left_ms));
	ppu_json_add(o, "imask_owned", ppu_json_bool_new(i->imask_owned));
	PpuJson *h = ppu_json_new(PPU_JSON_ARRAY);
	for (size_t k = 0; k < i->hook_count; k++) {
		PpuJson *x = ppu_json_new(PPU_JSON_OBJECT);
		ppu_json_add(x, "pc", ppu_json_int_new(i->hooks[k].pc));
		ppu_json_add(x, "word", ppu_json_int_new((int64_t)i->hooks[k].word));
		ppu_json_add(x, "attach", ppu_json_bool_new(i->hooks[k].attach));
		ppu_json_add(h, NULL, x);
	}
	ppu_json_add(o, "hooks", h);
	PpuJson *c = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(c, "attaches", ppu_json_int_new(i->counters.attaches));
	ppu_json_add(c, "detaches", ppu_json_int_new(i->counters.detaches));
	ppu_json_add(c, "recovered", ppu_json_int_new(i->counters.recovered));
	ppu_json_add(c, "last_detach_reason", ppu_json_string_new(i->counters.last_detach_reason));
	ppu_json_add(c, "last_detach_rc", ppu_json_int_new(i->counters.last_detach_rc));
	ppu_json_add(o, "counters", c);
	return o;
}

static PpuJson *json_registers(const uint32_t w[129])
{
	uint32_t r[64];
	if (!ppu_lab_decode_registers(w, r, NULL, 0))
		return NULL;
	PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
	for (int i = 0; i < 64; i++) {
		char k[16];
		snprintf(k, sizeof(k), "r%d", i);
		ppu_json_add(o, k, ppu_json_int_new(r[i]));
	}
	return o;
}

PpuJson *ppu_lab_json_run(const PpuLabRun *r)
{
	PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(o, "rc", ppu_json_int_new(r->rc));
	ppu_json_add(o, "hook", ppu_json_int_new(r->hook));
	ppu_json_add(o, "entry", ppu_json_int_new(r->entry));
	ppu_json_add(o, "me", ppu_json_int_new(r->me));
	ppu_json_add(o, "trap_pc", ppu_json_int_new(r->trap_pc));
	ppu_json_add(o, "stage", ppu_json_int_new(r->stage));
	ppu_json_add(o, "stopped_before", ppu_json_int_new(r->stopped_before));
	ppu_json_add(o, "stopped_after", ppu_json_int_new(r->stopped_after));
	ppu_json_add(o, "stopped_final", ppu_json_int_new(r->stopped_final));
	PpuJson *fl = ppu_json_new(PPU_JSON_ARRAY);
	ppu_json_add(fl, NULL, ppu_json_bool_new(r->restored));
	ppu_json_add(fl, NULL, ppu_json_bool_new(r->resume));
	ppu_json_add(fl, NULL, ppu_json_bool_new(r->mask));
	ppu_json_add(o, "flags", fl);
	ppu_json_add(o, "resumed", ppu_json_int_new(r->resumed));
	ppu_json_add(o, "swept", ppu_json_bool_new(r->swept));
	ppu_json_add(o, "sweep_rc", ppu_json_int_new(r->sweep_rc));
	ppu_json_add(o, "words",
		     r->words ? ppu_lab_json_u32_array(r->words, 129)
			      : ppu_json_new(PPU_JSON_ARRAY));
	ppu_json_add(o, "key",
		     r->key ? ppu_lab_json_u32_array(r->key, 17) : ppu_json_new(PPU_JSON_ARRAY));
	ppu_json_add(o, "key_rc", ppu_json_int_new(r->key_rc));
	ppu_json_add(o, "bank", ppu_json_int_new(r->bank));
	if (r->words) {
		PpuJson *regs = json_registers(r->words);
		if (regs)
			ppu_json_add(o, "registers", regs);
	}
	return o;
}

PpuJson *ppu_lab_json_context(const PpuLabContext *c)
{
	PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(o, "me", ppu_json_int_new(c->me));
	ppu_json_add(o, "pc_before", ppu_json_int_new(c->pc_before));
	ppu_json_add(o, "pc_after", ppu_json_int_new(c->pc_after));
	ppu_json_add(o, "stopped_before", ppu_json_int_new(c->stopped_before));
	ppu_json_add(o, "stopped_after", ppu_json_int_new(c->stopped_after));
	ppu_json_add(o, "interrupt_mask", ppu_json_int_new(c->interrupt_mask));
	ppu_json_add(o, "words", ppu_lab_json_u32_array(c->words, 129));
	ppu_json_add(o, "key", ppu_lab_json_u32_array(c->key, 17));
	ppu_json_add(o, "key_rc", ppu_json_int_new(c->key_rc));
	ppu_json_add(o, "bank", ppu_json_int_new(c->bank));
	PpuJson *regs = json_registers(c->words);
	if (regs)
		ppu_json_add(o, "registers", regs);
	return o;
}

PpuJson *ppu_lab_json_trace(const PpuLabTrace *t)
{
	PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(o, "rc", ppu_json_int_new(t->rc));
	ppu_json_add(o, "hook", ppu_json_int_new(t->hook));
	ppu_json_add(o, "entry", ppu_json_int_new(t->entry));
	ppu_json_add(o, "me", ppu_json_int_new(t->me));
	ppu_json_add(o, "dbg", ppu_json_int_new(t->dbg));
	ppu_json_add(o, "initial_context",
		     t->me == 8 && t->count == 0 ? ppu_json_new(PPU_JSON_ARRAY)
						 : ppu_lab_json_u32_array(t->initial, 129));
	PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
	for (size_t i = 0; i < t->count; i++) {
		PpuLabTraceStep *s = &t->steps[i];
		PpuJson *x = ppu_json_new(PPU_JSON_OBJECT);
		ppu_json_add(x, "index", ppu_json_int_new(s->index));
		ppu_json_add(x, "pc", ppu_json_int_new(s->pc));
		ppu_json_add(x, "word", ppu_json_int_new((int64_t)s->word));
		ppu_json_add(x, "next_pc", ppu_json_int_new(s->next_pc));
		ppu_json_add(x, "before", ppu_lab_json_u32_array(s->before, 129));
		ppu_json_add(x, "after", ppu_lab_json_u32_array(s->after, 129));
		PpuJson *ch = ppu_json_new(PPU_JSON_ARRAY);
		for (size_t k = 0; k < s->change_count; k++) {
			PpuJson *c = ppu_json_new(PPU_JSON_ARRAY);
			ppu_json_add(c, NULL, ppu_json_int_new(s->change_idx[k]));
			ppu_json_add(c, NULL, ppu_json_int_new(s->before[s->change_idx[k]]));
			ppu_json_add(c, NULL, ppu_json_int_new(s->change_new[k]));
			ppu_json_add(ch, NULL, c);
		}
		ppu_json_add(x, "changes", ch);
		ppu_json_add(a, NULL, x);
	}
	ppu_json_add(o, "steps", a);
	ppu_json_add(o, "stop", ppu_json_string_new(t->stop));
	ppu_json_add(o, "resumed", ppu_json_int_new(t->resumed));
	ppu_json_add(o, "final", ppu_json_int_new(t->final));
	ppu_json_add(o, "us", ppu_json_int_new(t->us));
	return o;
}

void ppu_lab_print_json(PpuJson *j)
{
	ppu_json_sort(j);
	char *s = ppu_json_compact(j);
	puts(s);
	free(s);
	ppu_json_free(j);
}

void ppu_lab_print_error_json(const char *msg, int op, int en, bool cmd)
{
	PpuJson *e = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(e, "type", ppu_json_string_new(cmd ? "PPUCommandError" : "PPUError"));
	ppu_json_add(e, "message", ppu_json_string_new(msg));
	ppu_json_add(e, "op", op ? ppu_json_int_new(op) : ppu_json_new(PPU_JSON_NULL));
	ppu_json_add(e, "errno", en ? ppu_json_int_new(en) : ppu_json_new(PPU_JSON_NULL));
	PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(o, "error", e);
	ppu_lab_print_json(o);
}

void ppu_lab_human_info(const PpuLabInfo *i)
{
	printf("firmware_crc=%08x version=%08x.%08x abi=%d\n", i->firmware_crc, i->version_major,
	       i->version_minor, i->abi);
	printf("region=%d-%d program=%d-%d tramp=%d guard=%d-%d trap=%016" PRIx64 "\n",
	       i->region[0], i->region[1], i->program[0], i->program[1], i->tramp, i->guard[0],
	       i->guard[1], i->trap);
	printf("shadow_valid=%d attached=%d entry=%d lease_left_ms=%d imask_owned=%d\n",
	       i->shadow_valid, i->attached, i->entry, i->lease_left_ms, i->imask_owned);
	printf("attaches=%d detaches=%d recovered=%d last_detach=%s:%d\n", i->counters.attaches,
	       i->counters.detaches, i->counters.recovered, i->counters.last_detach_reason,
	       i->counters.last_detach_rc);
	printf("hooks ");
	for (size_t k = 0; k < i->hook_count; k++)
		printf("%s%d:%016" PRIx64 ":%s", k ? " " : "", i->hooks[k].pc, i->hooks[k].word,
		       i->hooks[k].attach ? "attach" : "run");
	putchar('\n');
}

static void human_registers(const uint32_t w[129])
{
	uint32_t r[64];
	if (!ppu_lab_decode_registers(w, r, NULL, 0))
		return;
	printf("registers ");
	for (int i = 0; i < 64; i++)
		printf("%sr%d=%08x", i ? " " : "", i, r[i]);
	putchar('\n');
}

void ppu_lab_human_run(const PpuLabRun *r)
{
	printf("run rc=%d hook=%d entry=%d me=%d trap_pc=%d stage=%d stopped=%02x->%02x final=%02x "
	       "restored=%d resume=%d mask=%d resumed=%02x swept=%d sweep_rc=%d\n",
	       r->rc, r->hook, r->entry, r->me, r->trap_pc, r->stage, r->stopped_before,
	       r->stopped_after, r->stopped_final, r->restored, r->resume, r->mask, r->resumed,
	       r->swept, r->sweep_rc);
	if (r->words) {
		printf("words ");
		for (int i = 0; i < 129; i++)
			printf("%s%08x", i ? " " : "", r->words[i]);
		putchar('\n');
		printf("key rc=%d bank=%d ", r->key_rc, r->bank);
		for (int i = 0; i < 17; i++)
			printf("%s%08x", i ? " " : "", r->key[i]);
		putchar('\n');
		human_registers(r->words);
	}
}

void ppu_lab_human_context(const PpuLabContext *c)
{
	printf("me=%d pc=%d->%d stopped=%d->%d irq_mask=%08x\n", c->me, c->pc_before, c->pc_after,
	       c->stopped_before, c->stopped_after, c->interrupt_mask);
	printf("words ");
	for (int i = 0; i < 129; i++)
		printf("%s%08x", i ? " " : "", c->words[i]);
	putchar('\n');
	printf("key rc=%d bank=%d ", c->key_rc, c->bank);
	for (int i = 0; i < 17; i++)
		printf("%s%08x", i ? " " : "", c->key[i]);
	putchar('\n');
	human_registers(c->words);
}

PpuJson *ppu_lab_json_recorded_since(const PpuLab *lab, size_t start)
{
	PpuJson *array = ppu_json_new(PPU_JSON_ARRAY);

	for (size_t i = start; i < lab->recorded_count; i++) {
		const PpuLabRecordedBatch *batch = &lab->recorded_batches[i];
		PpuJson *object = ppu_json_new(PPU_JSON_OBJECT);
		PpuJson *commands = ppu_json_new(PPU_JSON_ARRAY);

		for (size_t j = 0; j < batch->command_count; j++)
			ppu_json_add(commands, NULL, ppu_json_string_new(batch->commands[j]));
		ppu_json_add(object, "commands", commands);
		ppu_json_add(object, "output", ppu_json_string_new(batch->output));
		ppu_json_add(array, NULL, object);
	}
	return array;
}
