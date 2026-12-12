// SPDX-License-Identifier: MIT
// Parsers for PPU Lab ABI 2 kernel responses.

#define _POSIX_C_SOURCE 200809L
#include "sdk.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static bool fail(char *e, size_t n, const char *fmt, ...)
{
	if (e && n) {
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(e, n, fmt, ap);
		va_end(ap);
	}
	return false;
}

static char **split_lines(const char *s, size_t *n)
{
	char **v = NULL;
	*n = 0;
	size_t cap = 0;
	char *copy = ppu_strdup(s);
	char *p = copy;
	while (1) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *end = p + strlen(p);
		if (end > p && end[-1] == '\r')
			end[-1] = 0;
		if (*n == cap) {
			cap = cap ? cap * 2 : 16;
			v = ppu_realloc(v, cap * sizeof(*v));
		}
		v[(*n)++] = ppu_strdup(p);
		if (!nl)
			break;
		p = nl + 1;
	}
	if (*n && !*v[*n - 1] && (*n == 1 || s[strlen(s) - 1] == '\n')) {
		free(v[--(*n)]);
	}
	free(copy);
	return v;
}

static void free_lines(char **v, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

static bool full_re(const char *pat, const char *s)
{
	regex_t r;
	if (regcomp(&r, pat, REG_EXTENDED))
		return false;
	bool ok = regexec(&r, s, 0, NULL, 0) == 0;
	regfree(&r);
	return ok;
}

static bool hexn(const char *s, size_t n)
{
	if (strlen(s) != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!isxdigit((unsigned char)s[i]))
			return false;
	return true;
}

void ppu_lab_info_free(PpuLabInfo *i)
{
	free(i->hooks);
	free(i->counters.last_detach_reason);
	memset(i, 0, sizeof(*i));
}

void ppu_lab_load_free(PpuLabLoad *l)
{
	free(l->blocks);
	memset(l, 0, sizeof(*l));
}

void ppu_lab_run_free(PpuLabRun *r)
{
	free(r->words);
	free(r->key);
	memset(r, 0, sizeof(*r));
}

void ppu_lab_trace_free(PpuLabTrace *t)
{
	for (size_t i = 0; i < t->count; i++) {
		free(t->steps[i].change_idx);
		free(t->steps[i].change_new);
	}
	free(t->steps);
	memset(t, 0, sizeof(*t));
}

void ppu_lab_batch_free(PpuLabBatch *b)
{
	for (size_t i = 0; i < b->count; i++) {
		free(b->items[i].command);
		free(b->items[i].output);
	}
	free(b->items);
	memset(b, 0, sizeof(*b));
}

/* Parse already split info output; the caller owns the lines and frees them. */
static bool parse_info_lines(char **l, size_t n, const char *out, PpuLabInfo *i, char *err,
			     size_t es)
{
	if (!n)
		return fail(err, es, "ABI 2 required; info response is empty");
	const char *abi = strstr(l[0], "abi=");
	if (!abi)
		return fail(err, es, "ABI 2 required; info response lacks abi=2: '%s'", l[0]);
	int av = atoi(abi + 4);
	if (av != 2)
		return fail(err, es, "ABI 2 required; device reports abi=%d", av);
	if (n != 5)
		return fail(err, es, "unexpected info output: '%s'", out);
	if (!full_re("firmware_crc=[0-9a-fA-F]{8} version=[0-9a-fA-F]{8}\\.[0-9a-fA-F]{8} "
		     "abi=[0-9]+",
		     l[0]))
		return fail(err, es, "unexpected info header: '%s'", l[0]);
	unsigned crc;
	unsigned maj;
	unsigned min;
	int abi2;
	if (sscanf(l[0], "firmware_crc=%x version=%x.%x abi=%d", &crc, &maj, &min, &abi2) != 4)
		return false;
	i->firmware_crc = crc;
	i->version_major = maj;
	i->version_minor = min;
	i->abi = abi2;
	if (!full_re("region=[0-9]+-[0-9]+ program=[0-9]+-[0-9]+ tramp=[0-9]+ guard=[0-9]+-[0-9]+ "
		     "trap=[0-9a-fA-F]{16}",
		     l[1]))
		return fail(err, es, "unexpected info body: '%s'", out);
	unsigned long trap;
	if (sscanf(l[1], "region=%d-%d program=%d-%d tramp=%d guard=%d-%d trap=%lx", &i->region[0],
		   &i->region[1], &i->program[0], &i->program[1], &i->tramp, &i->guard[0],
		   &i->guard[1], &trap) != 8)
		return false;
	i->trap = trap;
	if (!(i->region[0] % 4 == 0 && i->region[0] <= i->program[0] &&
	      i->program[0] <= i->program[1] && i->program[1] < i->tramp &&
	      i->tramp == i->guard[0] - 4 && i->guard[0] <= i->guard[1] &&
	      i->guard[1] == i->region[1] && i->region[1] < 16384 &&
	      i->program[0] == i->region[0] && i->program[1] == i->tramp - 1 &&
	      i->guard[0] == i->region[1] - 3 && i->trap <= PPU_WORD_MASK))
		return fail(err, es, "inconsistent ABI 2 region layout: '%s'", l[1]);
	if (!full_re("shadow_valid=[01] attached=-?[0-9]+ entry=[0-9]+ lease_left_ms=[0-9]+ "
		     "imask_owned=[01]",
		     l[2]))
		return fail(err, es, "unexpected info body: '%s'", out);
	int sv;
	int io;
	if (sscanf(l[2], "shadow_valid=%d attached=%d entry=%d lease_left_ms=%d imask_owned=%d",
		   &sv, &i->attached, &i->entry, &i->lease_left_ms, &io) != 5)
		return false;
	i->shadow_valid = sv;
	i->imask_owned = io;
	if (!full_re("attaches=[0-9]+ detaches=[0-9]+ recovered=[0-9]+ "
		     "last_detach=[^:[:space:]]+:-?[0-9]+",
		     l[3]))
		return fail(err, es, "unexpected info body: '%s'", out);
	char reason[128];
	if (sscanf(l[3], "attaches=%d detaches=%d recovered=%d last_detach=%127[^:]:%d",
		   &i->counters.attaches, &i->counters.detaches, &i->counters.recovered, reason,
		   &i->counters.last_detach_rc) != 5)
		return false;
	i->counters.last_detach_reason = ppu_strdup(reason);
	if (strncmp(l[4], "hooks ", 6))
		return fail(err, es, "unexpected hooks line: '%s'", l[4]);
	char *save;
	char *tok = strtok_r(l[4] + 6, " ", &save);
	while (tok) {
		int pc;
		unsigned long word;
		char mode[16];
		if (sscanf(tok, "%d:%lx:%15s", &pc, &word, mode) != 3 || pc < 0 || pc >= 16384 ||
		    word > PPU_WORD_MASK || (strcmp(mode, "attach") && strcmp(mode, "run")))
			return fail(err, es, "invalid hook entry: '%s'", tok);
		for (size_t k = 0; k < i->hook_count; k++)
			if (i->hooks[k].pc == pc)
				return fail(err, es, "duplicate hook PC in info output");
		i->hooks = ppu_realloc(i->hooks, (i->hook_count + 1) * sizeof(*i->hooks));
		i->hooks[i->hook_count++] = (PpuLabHook){pc, word, !strcmp(mode, "attach")};
		tok = strtok_r(NULL, " ", &save);
	}
	return true;
}

bool ppu_lab_parse_info(const char *out, PpuLabInfo *i, char *err, size_t es)
{
	size_t count;
	char **lines;
	bool ok;

	memset(i, 0, sizeof(*i));
	lines = split_lines(out, &count);
	ok = parse_info_lines(lines, count, out, i, err, es);
	free_lines(lines, count);
	if (!ok)
		ppu_lab_info_free(i);
	return ok;
}

bool ppu_lab_parse_release(const char *out, const PpuLabInfo *i, PpuLabRelease *r, char *err,
			   size_t es)
{
	if (!full_re("released pc=[0-9]+-[0-9]+ idle=[0-9a-fA-F]{16}", out))
		return fail(err, es, "unexpected release output: '%s'", out);
	unsigned long idle;
	if (sscanf(out, "released pc=%d-%d idle=%lx", &r->first, &r->last, &idle) != 3)
		return false;
	r->idle = idle;
	if (r->first != i->region[0] || r->last != i->region[1])
		return fail(err, es, "release range does not match info");
	if (r->idle != PPU_IDLE_WORD)
		return fail(err, es, "release idle word mismatch");
	return true;
}

static bool block_line(const char *line, PpuLabBlock *b, char *err, size_t es)
{
	char **f = NULL;
	size_t n = 0;
	size_t cap = 0;
	char *copy = ppu_strdup(line);
	char *save = NULL;
	for (char *t = strtok_r(copy, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
		if (n == cap) {
			cap = cap ? cap * 2 : 8;
			f = ppu_realloc(f, cap * sizeof(*f));
		}
		f[n++] = t;
	}
	if (n == 6 && !strcmp(f[0], "wblock")) {
		for (size_t k = 0; k < 5; k++)
			f[k] = f[k + 1];
		n = 5;
	}
	if (n != 5 || strncmp(f[0], "pc=", 3)) {
		free(f);
		free(copy);
		return fail(err, es, "unexpected block line: '%s'", line);
	}
	char *end;
	long pc = strtol(f[0] + 3, &end, 10);
	if (*end) {
		free(f);
		free(copy);
		return fail(err, es, "invalid block PC");
	}
	b->pc = (int)pc;
	for (int k = 0; k < 4; k++) {
		if (!hexn(f[k + 1], 16)) {
			free(f);
			free(copy);
			return fail(err, es, "invalid microcode word");
		}
		b->words[k] = strtoull(f[k + 1], NULL, 16);
	}
	free(f);
	free(copy);
	return true;
}

bool ppu_lab_parse_dump(const char *out, int pc, int count, PpuLabBlock **blocks, size_t *n,
			char *err, size_t es)
{
	size_t nl;
	char **l = split_lines(out, &nl);
	size_t expected = (size_t)(pc + count - (pc & ~3) + 3) / 4;
	if (nl != expected) {
		free_lines(l, nl);
		return fail(err, es, "dump returned %zu blocks, expected %zu", nl, expected);
	}
	*blocks = ppu_calloc(nl, sizeof(**blocks));
	*n = nl;
	int ep = pc & ~3;
	for (size_t k = 0; k < nl; k++) {
		if (!block_line(l[k], &(*blocks)[k], err, es) || (*blocks)[k].pc != ep) {
			free_lines(l, nl);
			return fail(err, es, "dump block PC mismatch");
		}
		ep += 4;
	}
	free_lines(l, nl);
	return true;
}

bool ppu_lab_parse_regs(const char *out, int samples, PpuLabRegSample **samples_out, size_t *n,
			char *err, size_t es)
{
	size_t nl;
	char **l = split_lines(out, &nl);
	if (nl != (size_t)samples)
		return fail(err, es, "regs returned %zu samples, expected %d", nl, samples);
	*samples_out = ppu_calloc(nl, sizeof(**samples_out));
	*n = nl;
	for (size_t k = 0; k < nl; k++) {
		if (!full_re("s=[0-9]+ stopped=[0-9a-fA-F]{8} imask=[0-9a-fA-F]{8} "
			     "bank=[0-9a-fA-F]{8} pc( [0-9a-fA-F]{8}){8}",
			     l[k]))
			return fail(err, es, "unexpected regs line: '%s'", l[k]);
		PpuLabRegSample *s = &(*samples_out)[k];
		int off = 0;
		if (sscanf(l[k], "s=%d stopped=%x imask=%x bank=%x pc %n", &s->sample, &s->stopped,
			   &s->imask, &s->bank, &off) != 4)
			return false;
		if (s->sample != (int)k)
			return fail(err, es, "regs sample mismatch");
		char *p = l[k] + off;
		for (int j = 0; j < 8; j++) {
			s->pcs[j] = (uint32_t)strtoul(p, NULL, 16);
			p += 9;
		}
	}
	free_lines(l, nl);
	return true;
}

bool ppu_lab_parse_resume(const char *out, int pc, PpuLabResume *r, char *err, size_t es)
{
	if (!full_re("resume pc=[0-9]+ stopped=[0-9a-fA-F]{2}->[0-9a-fA-F]{2} "
		     "resumed=[0-9a-fA-F]{2} imask=[0-9a-fA-F]{8}",
		     out))
		return fail(err, es, "unexpected resume output: '%s'", out);
	int rp;
	unsigned sb;
	unsigned sa;
	unsigned res;
	unsigned im;
	if (sscanf(out, "resume pc=%d stopped=%x->%x resumed=%x imask=%x", &rp, &sb, &sa, &res,
		   &im) != 5)
		return false;
	if (rp != pc)
		return fail(err, es, "resume response does not match the requested PC");
	r->pc = pc;
	r->stopped_before = sb;
	r->stopped_after = sa;
	r->resumed = res;
	r->imask = im;
	return true;
}

bool ppu_lab_parse_peek(const char *out, int offset, int count, int **offsets, uint32_t **values,
			size_t *n, char *err, size_t es)
{
	size_t nl;
	char **l = split_lines(out, &nl);
	size_t expected = (size_t)(count + 3) / 4;
	if (nl != expected)
		return fail(err, es, "peek returned wrong line count");
	*offsets = ppu_malloc((size_t)count * sizeof(int));
	*values = ppu_malloc((size_t)count * sizeof(uint32_t));
	*n = (size_t)count;
	size_t at = 0;
	for (size_t k = 0; k < nl; k++) {
		char *copy = ppu_strdup(l[k]);
		char *save = NULL;
		int fields = 0;
		for (char *t = strtok_r(copy, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
			unsigned off;
			unsigned val;
			if (strlen(t) != 14 || t[5] != '=' || !hexn(t + 6, 8) ||
			    sscanf(t, "%x=%x", &off, &val) != 2)
				return fail(err, es, "unexpected peek field: '%s'", t);
			int want = offset + 4 * (int)(k * 4 + fields);
			if ((int)off != want)
				return fail(err, es, "peek offset mismatch");
			(*offsets)[at] = (int)off;
			(*values)[at++] = val;
			fields++;
		}
		free(copy);
		size_t want = (size_t)(count - (int)(k * 4));
		if (want > 4)
			want = 4;
		if (fields != (int)want)
			return fail(err, es, "peek line field count mismatch");
	}
	free_lines(l, nl);
	return true;
}

static bool words_line(const char *line, uint32_t *out, size_t count, const char *what, char *err,
		       size_t es)
{
	if (strncmp(line, "words ", 6))
		return fail(err, es, "unexpected %s line: '%s'", what, line);
	char *copy = ppu_strdup(line + 6);
	char *save = NULL;
	size_t n = 0;
	for (char *t = strtok_r(copy, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
		if (n >= count || !hexn(t, 8)) {
			free(copy);
			return fail(err, es, "expected %zu %s", count, what);
		}
		out[n++] = (uint32_t)strtoul(t, NULL, 16);
	}
	free(copy);
	if (n != count)
		return fail(err, es, "expected %zu %s", count, what);
	return true;
}

static bool key_line(const char *line, int *rc, int *bank, uint32_t *key, char *err, size_t es)
{
	if (!full_re("key rc=-?[0-9]+ bank=[0-9]+( [0-9a-fA-F]{8}){17}", line))
		return fail(err, es, "unexpected key line: '%s'", line);
	int off = 0;
	if (sscanf(line, "key rc=%d bank=%d %n", rc, bank, &off) != 2)
		return false;
	const char *p = line + off;
	for (int i = 0; i < 17; i++) {
		key[i] = (uint32_t)strtoul(p, NULL, 16);
		p += 9;
	}
	return true;
}

bool ppu_lab_parse_context(const char *out, int me, PpuLabContext *c, char *err, size_t es)
{
	size_t n;
	char **l = split_lines(out, &n);
	if (n != 3)
		return fail(err, es, "unexpected context output: '%s'", out);
	if (!full_re("me=[0-9]+ pc=[0-9]+->[0-9]+ stopped=[0-9]+->[0-9]+ irq_mask=[0-9a-fA-F]{8}",
		     l[0]))
		return fail(err, es, "unexpected context header: '%s'", l[0]);
	int rm;
	unsigned im;
	if (sscanf(l[0], "me=%d pc=%d->%d stopped=%d->%d irq_mask=%x", &rm, &c->pc_before,
		   &c->pc_after, &c->stopped_before, &c->stopped_after, &im) != 6)
		return false;
	if (rm != me)
		return fail(err, es, "context is for ME %d, requested %d", rm, me);
	c->me = me;
	c->interrupt_mask = im;
	if (!words_line(l[1], c->words, 129, "context word", err, es) ||
	    !key_line(l[2], &c->key_rc, &c->bank, c->key, err, es))
		return false;
	free_lines(l, n);
	return true;
}

bool ppu_lab_parse_run(const char *out, int hook, int entry, PpuLabRun *r, char *err, size_t es)
{
	memset(r, 0, sizeof(*r));
	size_t n;
	char **l = split_lines(out, &n);
	if (!n)
		return fail(err, es, "empty run output");
	const char *pat =
		"run rc=-?[0-9]+ hook=[0-9]+ entry=[0-9]+ me=[0-9]+ trap_pc=[0-9]+ stage=[0-9]+ "
		"stopped=[0-9a-fA-F]{2}->[0-9a-fA-F]{2} final=[0-9a-fA-F]{2} restored=[01] "
		"resume=[01] mask=[01] resumed=[0-9a-fA-F]{2} swept=[01] sweep_rc=-?[0-9]+";
	if (!full_re(pat, l[0]))
		return fail(err, es, "unexpected run header: '%s'", l[0]);
	int rh;
	int re;
	int rest;
	int resu;
	int mask;
	int swept;
	unsigned sb;
	unsigned sa;
	unsigned sf;
	unsigned res;
	if (sscanf(l[0],
		   "run rc=%d hook=%d entry=%d me=%d trap_pc=%d stage=%d stopped=%x->%x final=%x "
		   "restored=%d resume=%d mask=%d resumed=%x swept=%d sweep_rc=%d",
		   &r->rc, &rh, &re, &r->me, &r->trap_pc, &r->stage, &sb, &sa, &sf, &rest, &resu,
		   &mask, &res, &swept, &r->sweep_rc) != 15)
		return false;
	if (rh != hook || re != entry)
		return fail(err, es, "run response does not match the requested hook/entry");
	r->hook = hook;
	r->entry = entry;
	r->stopped_before = sb;
	r->stopped_after = sa;
	r->stopped_final = sf;
	r->restored = rest;
	r->resume = resu;
	r->mask = mask;
	r->resumed = res;
	r->swept = swept;
	r->key_rc = -ENODATA;
	r->bank = 0;
	const char *wline = NULL;
	const char *kline = NULL;
	if (n == 3) {
		wline = l[1];
		kline = l[2];
	} else if (n == 4) {
		int cm;
		if (!full_re("me=[0-9]+ pc=[0-9]+->[0-9]+ stopped=[0-9]+->[0-9]+ "
			     "irq_mask=[0-9a-fA-F]{8}",
			     l[1]) ||
		    sscanf(l[1], "me=%d", &cm) != 1 || cm != r->me)
			return fail(err, es, "unexpected run context header: '%s'", l[1]);
		wline = l[2];
		kline = l[3];
	} else if (n != 1)
		return fail(err, es, "unexpected run body");
	if (wline) {
		r->words = ppu_malloc(129 * sizeof(uint32_t));
		if (!words_line(wline, r->words, 129, "run context word", err, es))
			return false;
		r->key = ppu_malloc(17 * sizeof(uint32_t));
		if (!key_line(kline, &r->key_rc, &r->bank, r->key, err, es))
			return false;
	}
	if (r->me != 255) {
		if (!wline || r->me < 0 || r->me >= 8 || r->stage < 3)
			return fail(err, es,
				    "captured run lacks a complete context or valid stage");
	} else if (wline)
		return fail(err, es, "uncaptured run unexpectedly contains context data");
	if (r->rc == 0 && r->me == 255)
		return fail(err, es, "successful run did not capture an ME");
	free_lines(l, n);
	return true;
}

/* Parse already split trace output; the caller owns the lines and frees them. */
static bool parse_trace_lines(char **l, size_t n, const char *out, int hook, int entry, int nsteps,
			      PpuLabTrace *t, char *err, size_t es)
{
	size_t start = 0;
	if (n && !strcmp(l[0], "rc=0"))
		start = 1;
	if (n - start == 1) {
		int rc;
		int me;
		int steps;
		int res;
		int fin;
		int us;
		char stop[32];
		if (!full_re("end rc=-?[0-9]+ me=[0-9]+ steps=[0-9]+ "
			     "stop=(steps|trap|running|no-step|read) resumed=[0-9a-fA-F]{2} "
			     "final=[0-9a-fA-F]{2} us=-?[0-9]+",
			     l[start]) ||
		    sscanf(l[start], "end rc=%d me=%d steps=%d stop=%31s resumed=%x final=%x us=%d",
			   &rc, &me, &steps, stop, &res, &fin, &us) != 7)
			return fail(err, es, "unexpected uncaptured trace output: '%s'", out);
		if (me != 8 || steps != 0 || rc >= 0 || res || fin)
			return fail(err, es, "uncaptured trace has inconsistent status fields");
		t->rc = rc;
		t->me = 8;
		strcpy(t->stop, stop);
		t->final = fin;
		t->us = us;
		return true;
	}
	if (n - start < 2)
		return fail(err, es, "trace output is incomplete: '%s'", out);
	if (!full_re("trace hook=[0-9]+ entry=[0-9]+ me=[0-9]+ dbg=[01] ctx( [0-9a-fA-F]{8}){129}",
		     l[start]))
		return fail(err, es, "unexpected trace header: '%s'", l[start]);
	int rh;
	int re;
	int me;
	int dbg;
	int off = 0;
	if (sscanf(l[start], "trace hook=%d entry=%d me=%d dbg=%d ctx %n", &rh, &re, &me, &dbg,
		   &off) != 4)
		return false;
	if (rh != hook || re != entry)
		return fail(err, es, "trace response does not match the requested hook/entry");
	if (me < 0 || me >= 8)
		return fail(err, es, "trace header has an invalid ME or debug value");
	t->me = me;
	t->dbg = dbg;
	char *p = l[start] + off;
	for (int i = 0; i < 129; i++) {
		t->initial[i] = (uint32_t)strtoul(p, NULL, 16);
		p += 9;
	}
	uint32_t cur[129];
	memcpy(cur, t->initial, sizeof(cur));
	size_t steps_cap = 0;
	for (size_t k = start + 1; k + 1 < n; k++) {
		int idx;
		int pc;
		int next;
		int xoff = 0;
		uint64_t word;
		if (sscanf(l[k], "s=%d pc=%d w=%" SCNx64 " next=%d %n", &idx, &pc, &word, &next,
			   &xoff) != 4)
			return fail(err, es, "unexpected trace step line: '%s'", l[k]);
		if (idx != (int)t->count)
			return fail(err, es, "trace step index mismatch");
		if (pc < 0 || pc >= 16384 || next < 0 || next >= 16384)
			return fail(err, es, "trace step has an out-of-range PC");
		if (word > PPU_WORD_MASK)
			return fail(err, es, "trace step word exceeds 59 bits");
		if (t->count == steps_cap) {
			steps_cap = steps_cap ? steps_cap * 2 : 32;
			t->steps = ppu_realloc(t->steps, steps_cap * sizeof(*t->steps));
		}
		PpuLabTraceStep *s = &t->steps[t->count];
		memset(s, 0, sizeof(*s));
		s->index = idx;
		s->pc = pc;
		s->next_pc = next;
		s->word = word;
		memcpy(s->before, cur, sizeof(cur));
		memcpy(s->after, cur, sizeof(cur));
		char *q = l[k] + xoff;
		while (*q) {
			while (isspace((unsigned char)*q))
				q++;
			int ci;
			unsigned val;
			int used = 0;
			if (sscanf(q, "c%d=%x%n", &ci, &val, &used) != 2)
				return fail(err, es, "unexpected trace change");
			q += used;
			if (ci < 0 || ci >= 129)
				return fail(err, es, "trace step context index is out of range");
			bool seen = false;
			for (size_t z = 0; z < s->change_count; z++)
				if (s->change_idx[z] == ci)
					seen = true;
			if (seen)
				return fail(err, es, "trace step repeats context word");
			if (cur[ci] == val)
				return fail(err, es, "trace step reports unchanged context word");
			s->change_idx =
				ppu_realloc(s->change_idx, (s->change_count + 1) * sizeof(int));
			s->change_new = ppu_realloc(s->change_new,
						    (s->change_count + 1) * sizeof(uint32_t));
			s->change_idx[s->change_count] = ci;
			s->change_new[s->change_count++] = val;
			s->after[ci] = val;
			cur[ci] = val;
		}
		t->count++;
	}
	if (t->count > (size_t)nsteps)
		return fail(err, es, "trace returned too many steps");
	int rc;
	int eme;
	int steps;
	int res;
	int fin;
	int us;
	char stop[32];
	const char *end = l[n - 1];
	if (!full_re(
		    "end rc=-?[0-9]+ me=[0-9]+ steps=[0-9]+ stop=(steps|trap|running|no-step|read) "
		    "resumed=[0-9a-fA-F]{2} final=[0-9a-fA-F]{2} us=-?[0-9]+",
		    end) ||
	    sscanf(end, "end rc=%d me=%d steps=%d stop=%31s resumed=%x final=%x us=%d", &rc, &eme,
		   &steps, stop, &res, &fin, &us) != 7)
		return fail(err, es, "unexpected trace trailer: '%s'", end);
	if (eme != me || steps != (int)t->count)
		return fail(err, es, "trace trailer ME/step count does not match its body");
	t->rc = rc;
	strcpy(t->stop, stop);
	t->resumed = res;
	t->final = fin;
	t->us = us;
	return true;
}

bool ppu_lab_parse_trace(const char *out, int hook, int entry, int nsteps, PpuLabTrace *t,
			 char *err, size_t es)
{
	size_t count;
	char **lines;
	bool ok;

	memset(t, 0, sizeof(*t));
	t->hook = hook;
	t->entry = entry;
	lines = split_lines(out, &count);
	ok = parse_trace_lines(lines, count, out, hook, entry, nsteps, t, err, es);
	free_lines(lines, count);
	if (!ok) {
		/* Drop the partially parsed steps but keep the request identity. */
		ppu_lab_trace_free(t);
		t->hook = hook;
		t->entry = entry;
	}
	return ok;
}

char *ppu_lab_format_trace(const PpuLabTrace *t)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	if (!t->steps && t->me == 8) {
		ppu_buf_printf(&b, "end rc=%d me=%d steps=0 stop=%s resumed=%02x final=%02x us=%d",
			       t->rc, t->me, t->stop, t->resumed, t->final, t->us);
		return ppu_buf_take(&b);
	}
	ppu_buf_puts(&b, "rc=0\n");
	ppu_buf_printf(&b, "trace hook=%d entry=%d me=%d dbg=%d ctx ", t->hook, t->entry, t->me,
		       t->dbg);
	for (int i = 0; i < 129; i++)
		ppu_buf_printf(&b, "%s%08x", i ? " " : "", t->initial[i]);
	ppu_buf_putc(&b, '\n');
	for (size_t i = 0; i < t->count; i++) {
		PpuLabTraceStep *s = &t->steps[i];
		ppu_buf_printf(&b, "s=%d pc=%d w=%016" PRIx64 " next=%d", s->index, s->pc, s->word,
			       s->next_pc);
		for (size_t k = 0; k < s->change_count; k++)
			ppu_buf_printf(&b, " c%d=%08x", s->change_idx[k], s->change_new[k]);
		ppu_buf_putc(&b, '\n');
	}
	ppu_buf_printf(&b, "end rc=%d me=%d steps=%zu stop=%s resumed=%02x final=%02x us=%d\n",
		       t->rc, t->me, t->count, t->stop, t->resumed, t->final, t->us);
	return ppu_buf_take(&b);
}
