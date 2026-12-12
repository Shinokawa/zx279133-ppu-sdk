// SPDX-License-Identifier: MIT
// Raw/JSONL trace parsing, annotation, and rendering.

#define _POSIX_C_SOURCE 200809L
#include "trace_view.h"
#include "assembler.h"
#include "isa.h"
#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>

#define PPU_TRACE_CONTEXT_WORDS 129

typedef struct {
	int index;
	bool old_known;
	uint32_t old, new;
} Change;

typedef struct {
	int index, pc, next_pc;
	uint64_t word;
	uint32_t before[PPU_TRACE_CONTEXT_WORDS], after[PPU_TRACE_CONTEXT_WORDS];
	bool before_known[PPU_TRACE_CONTEXT_WORDS], after_known[PPU_TRACE_CONTEXT_WORDS];
	Change changes[PPU_TRACE_CONTEXT_WORDS];
	size_t change_count;
} ViewStep;

typedef struct {
	char *source;
	int hook, entry, me, dbg;
	bool has_hook, has_entry, has_initial;
	uint32_t initial[PPU_TRACE_CONTEXT_WORDS];
	ViewStep *steps;
	size_t count, cap;
	char *stop;
	int rc, resumed, final, us;
	bool has_rc, has_resumed, has_final, has_us;
	char *trace_id, *traffic, *raw;
} Trace;

typedef struct {
	bool mapped[PPU_TRACE_CONTEXT_WORDS];
	char *name[PPU_TRACE_CONTEXT_WORDS];
} ContextMap;

static char *dup2s(const char *s)
{
	return ppu_strdup(s ? s : "");
}

static void trace_free(Trace *t)
{
	free(t->steps);
	free(t->source);
	free(t->stop);
	free(t->trace_id);
	free(t->traffic);
	free(t->raw);
	memset(t, 0, sizeof(*t));
}

/* Steps use embedded arrays; keep a no-op-compatible free helper. */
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

static int64_t jint(PpuJson *j, const char *what, char *err, size_t es)
{
	if (!j)
		return fail(err, es, "%s must be an integer", what);
	if (j->type == PPU_JSON_NUMBER)
		return (int64_t)j->number;
	if (j->type == PPU_JSON_STRING) {
		char *end;
		int64_t v = strtoll(j->text, &end, 0);
		if (end && !*end)
			return v;
		v = strtoll(j->text, &end, 10);
		if (end && !*end)
			return v;
	}
	return fail(err, es, "%s is not an integer", what);
}

static bool get_context(PpuJson *j, uint32_t out[PPU_TRACE_CONTEXT_WORDS],
			bool known[PPU_TRACE_CONTEXT_WORDS], const char *what, char *err, size_t es)
{
	if (!j || j->type != PPU_JSON_ARRAY || j->count != PPU_TRACE_CONTEXT_WORDS) {
		size_t n = j && j->type == PPU_JSON_ARRAY ? j->count : 0;
		return fail(err, es, "%s must contain 129 words, got %zu", what, n);
	}
	for (size_t i = 0; i < PPU_TRACE_CONTEXT_WORDS; i++) {
		PpuJson *v = j->items[i];
		int64_t x;
		if (v->type == PPU_JSON_STRING)
			x = strtoll(v->text, NULL, 16);
		else
			x = jint(v, what, err, es);
		if (x < 0 || x > UINT32_MAX)
			return fail(err, es, "%s[%zu] is not an unsigned 32-bit word", what, i);
		out[i] = (uint32_t)x;
		known[i] = true;
	}
	return true;
}

static void add_step(Trace *t, ViewStep *s)
{
	if (t->count == t->cap) {
		t->cap = t->cap ? t->cap * 2 : 64;
		t->steps = ppu_realloc(t->steps, t->cap * sizeof(*t->steps));
	}
	t->steps[t->count++] = *s;
}

static bool validate_steps(Trace *t, char *err, size_t es)
{
	bool have_prev = t->has_initial;
	uint32_t prev[PPU_TRACE_CONTEXT_WORDS];
	bool prev_known[PPU_TRACE_CONTEXT_WORDS];
	if (have_prev) {
		memcpy(prev, t->initial, sizeof(prev));
		memset(prev_known, 1, sizeof(prev_known));
	}
	for (size_t i = 0; i < t->count; i++) {
		ViewStep *s = &t->steps[i];
		if (s->index != (int)i)
			return fail(err, es, "%s: step index %d, expected %zu", t->source, s->index,
				    i);
		if (s->pc < 0 || s->pc >= 16384 || s->next_pc < 0 || s->next_pc >= 16384)
			return fail(err, es, "%s: s=%d has an out-of-range PC", t->source,
				    s->index);
		if (s->word >= PPU_WORD_LIMIT)
			return fail(err, es, "%s: s=%d word exceeds 59 bits", t->source, s->index);
		if (!have_prev) {
			for (int k = 0; k < PPU_TRACE_CONTEXT_WORDS; k++)
				if (s->before_known[k])
					return fail(err, es,
						    "%s: s=%d invents an unknown initial context",
						    t->source, s->index);
		} else
			for (int k = 0; k < PPU_TRACE_CONTEXT_WORDS; k++)
				if (s->before_known[k] != prev_known[k] ||
				    (s->before_known[k] && s->before[k] != prev[k]))
					return fail(err, es,
						    "%s: s=%d before-context is discontinuous",
						    t->source, s->index);
		size_t ci = 0;
		for (int k = 0; k < PPU_TRACE_CONTEXT_WORDS; k++) {
			bool diff = s->before_known[k] != s->after_known[k] ||
				    (s->before_known[k] && s->before[k] != s->after[k]);
			if (diff) {
				if (ci >= s->change_count || s->changes[ci].index != k)
					return fail(err, es,
						    "%s: s=%d change list is not the exact diff",
						    t->source, s->index);
				ci++;
			}
		}
		if (ci != s->change_count)
			return fail(err, es, "%s: s=%d change list is not the exact diff",
				    t->source, s->index);
		if (i + 1 < t->count && s->next_pc != t->steps[i + 1].pc)
			return fail(err, es, "%s: s=%d next PC is discontinuous", t->source,
				    s->index);
		memcpy(prev, s->after, sizeof(prev));
		memcpy(prev_known, s->after_known, sizeof(prev_known));
		have_prev = true;
	}
	return true;
}

static bool parse_trailer(const char *line, Trace *t, char *err, size_t es)
{
	int rc;
	int me;
	int steps;
	int us;
	int resumed;
	int final;
	char stop[32];
	if (sscanf(line, "end rc=%d me=%d steps=%d stop=%31s resumed=%x final=%x us=%d", &rc, &me,
		   &steps, stop, &resumed, &final, &us) != 7)
		return fail(err, es, "malformed trace trailer: '%s'", line);
	t->rc = rc;
	t->has_rc = true;
	t->me = me;
	t->stop = dup2s(stop);
	t->resumed = resumed;
	t->has_resumed = true;
	t->final = final;
	t->has_final = true;
	t->us = us;
	t->has_us = true;
	return true;
}

static bool parse_changes(const char *p, ViewStep *s, bool headerless, char *err, size_t es)
{
	bool seen[PPU_TRACE_CONTEXT_WORDS] = {0};
	s->change_count = 0;
	while (*p) {
		while (isspace((unsigned char)*p))
			p++;
		if (!*p)
			break;
		int idx;
		unsigned val;
		int n = 0;
		if (sscanf(p, "c%d=%x%n", &idx, &val, &n) != 2 || !n)
			return fail(err, es, "invalid change list");
		p += n;
		if (idx < 0 || idx >= PPU_TRACE_CONTEXT_WORDS || seen[idx])
			return fail(err, es, "s=%d has an invalid change list", s->index);
		if (s->before_known[idx] && s->before[idx] == val)
			return fail(err, es, "s=%d reports an unchanged word", s->index);
		seen[idx] = true;
		Change *c = &s->changes[s->change_count++];
		c->index = idx;
		c->old_known = s->before_known[idx];
		c->old = s->before[idx];
		c->new = val;
		s->after[idx] = val;
		s->after_known[idx] = true;
		(void)headerless;
	}
	return true;
}

static char *trim(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	return s;
}

static bool step_baseline(const char *line, const ViewStep *cur, ViewStep *s, char *err, size_t es)
{
	int index;
	int pc;
	int next;
	int off = 0;
	uint64_t word;
	if (sscanf(line, "s=%d pc=%d w=%" SCNx64 " next=%d %n", &index, &pc, &word, &next, &off) !=
	    4)
		return fail(err, es, "unexpected trace line: '%s'", line);
	memset(s, 0, sizeof(*s));
	s->index = index;
	s->pc = pc;
	s->word = word;
	s->next_pc = next;
	memcpy(s->before, cur->after, sizeof(s->before));
	memcpy(s->before_known, cur->after_known, sizeof(s->before_known));
	memcpy(s->after, cur->after, sizeof(s->after));
	memcpy(s->after_known, cur->after_known, sizeof(s->after_known));
	return parse_changes(line + off, s, false, err, es);
}

static bool parse_raw(const char *text, const char *source, Trace *t, char *err, size_t es)
{
	memset(t, 0, sizeof(*t));
	t->source = dup2s(source);
	t->me = 8;
	t->dbg = 0;
	char **lines = NULL;
	size_t n = 0;
	size_t cap = 0;
	char *copy = dup2s(text);
	char *p = copy;
	while (1) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		if (n == cap) {
			cap = cap ? cap * 2 : 256;
			lines = ppu_realloc(lines, cap * sizeof(*lines));
		}
		lines[n++] = p;
		if (!nl)
			break;
		p = nl + 1;
	}
	size_t header = SIZE_MAX;
	size_t end = SIZE_MAX;
	for (size_t i = 0; i < n; i++) {
		if (header == SIZE_MAX && !strncmp(lines[i], "trace hook=", 11))
			header = i;
		if (!strncmp(lines[i], "end ", 4)) {
			end = i;
			break;
		}
	}
	if (end == SIZE_MAX) {
		free(lines);
		free(copy);
		return fail(err, es, "%s: no trace header or trailer found", source);
	}
	Trace tail = {0};
	if (!parse_trailer(lines[end], &tail, err, es)) {
		free(lines);
		free(copy);
		return false;
	}
	int count = 0;
	sscanf(lines[end], "end rc=%*d me=%*d steps=%d", &count);
	if (header == SIZE_MAX) {
		if (count == 0) {
			if (tail.rc >= 0 || tail.me != 8 || tail.resumed || tail.final) {
				free(lines);
				free(copy);
				return fail(err, es, "%s: inconsistent uncaptured trace", source);
			}
			*t = tail;
			t->source = dup2s(source);
			t->has_initial = false;
			free(lines);
			free(copy);
			return true;
		}
		ViewStep cur = {0};
		for (size_t i = 0; i < end; i++) {
			if (!*trim(lines[i]) || !strcmp(lines[i], "rc=0"))
				continue;
			ViewStep s;
			if (!step_baseline(lines[i], &cur, &s, err, es)) {
				free(lines);
				free(copy);
				return false;
			}
			add_step(t, &s);
			cur = s;
		}
		if (count != (int)t->count) {
			free(lines);
			free(copy);
			return fail(err, es,
				    "%s: trailer step count does not match headerless body",
				    source);
		}
		t->me = tail.me;
		t->stop = tail.stop;
		t->rc = tail.rc;
		t->resumed = tail.resumed;
		t->final = tail.final;
		t->us = tail.us;
		t->has_rc = t->has_resumed = t->has_final = t->has_us = true;
		t->has_initial = false;
		free(lines);
		free(copy);
		return validate_steps(t, err, es);
	}
	int hook;
	int entry;
	int me;
	int dbg;
	int off = 0;
	if (sscanf(lines[header], "trace hook=%d entry=%d me=%d dbg=%d ctx %n", &hook, &entry, &me,
		   &dbg, &off) != 4) {
		bool result =
			fail(err, es, "%s: malformed trace header: '%s'", source, lines[header]);
		free(lines);
		free(copy);
		return result;
	}
	t->hook = hook;
	t->entry = entry;
	t->me = me;
	t->dbg = dbg;
	t->has_hook = t->has_entry = t->has_initial = true;
	char *q = lines[header] + off;
	for (int i = 0; i < PPU_TRACE_CONTEXT_WORDS; i++) {
		while (isspace((unsigned char)*q))
			q++;
		char *e;
		unsigned long v = strtoul(q, &e, 16);
		if (e == q) {
			free(lines);
			free(copy);
			return fail(err, es, "%s: malformed trace header", source);
		}
		t->initial[i] = (uint32_t)v;
		q = e;
	}
	ViewStep cur = {0};
	memcpy(cur.after, t->initial, sizeof(cur.after));
	memset(cur.after_known, 1, sizeof(cur.after_known));
	for (size_t i = header + 1; i < end; i++) {
		if (!*trim(lines[i]))
			continue;
		ViewStep s;
		if (!step_baseline(lines[i], &cur, &s, err, es)) {
			free(lines);
			free(copy);
			return false;
		}
		add_step(t, &s);
		cur = s;
	}
	if (tail.me != me) {
		free(lines);
		free(copy);
		return fail(err, es, "%s: trailer ME/step count does not match the body", source);
	}
	if (count != (int)t->count) {
		free(lines);
		free(copy);
		return fail(err, es, "%s: trailer ME/step count does not match the body", source);
	}
	t->stop = tail.stop;
	t->rc = tail.rc;
	t->resumed = tail.resumed;
	t->final = tail.final;
	t->us = tail.us;
	t->has_rc = t->has_resumed = t->has_final = t->has_us = true;
	free(lines);
	free(copy);
	return validate_steps(t, err, es);
}

static char *json_meta_string(PpuJson *j)
{
	if (!j)
		return dup2s("None");
	if (j->type == PPU_JSON_STRING)
		return dup2s(j->text);
	if (j->type == PPU_JSON_NULL)
		return dup2s("None");
	if (j->type == PPU_JSON_BOOL)
		return dup2s(j->boolean ? "True" : "False");
	return ppu_json_compact(j);
}

static bool parse_jsonl(const char *text, const char *source, Trace **out, size_t *outn, char *err,
			size_t es)
{
	PpuJson **records = NULL;
	size_t n = 0;
	size_t cap = 0;
	char *copy = dup2s(text);
	char *save = NULL;
	size_t line_no = 0;
	for (char *line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		line_no++;
		if (!*trim(line))
			continue;
		char je[256] = {0};
		PpuJson *j = ppu_json_parse(line, je, sizeof(je));
		if (!j || j->type != PPU_JSON_OBJECT)
			return fail(err, es, "%s:%zu: invalid JSON: %s", source, line_no, je);
		if (n == cap) {
			cap = cap ? cap * 2 : 64;
			records = ppu_realloc(records, cap * sizeof(*records));
		}
		records[n++] = j;
	}
	char **ids = NULL;
	size_t ni = 0;
	size_t idcap = 0;
	for (size_t i = 0; i < n; i++) {
		PpuJson *v = ppu_json_obj_get(records[i], "trace_id");
		char *id = v ? (v->type == PPU_JSON_STRING ? dup2s(v->text) : ppu_json_compact(v))
			     : dup2s("default");
		bool found = false;
		for (size_t k = 0; k < ni; k++)
			if (!strcmp(ids[k], id)) {
				found = true;
				free(id);
				break;
			}
		if (!found) {
			if (ni == idcap) {
				idcap = idcap ? idcap * 2 : 8;
				ids = ppu_realloc(ids, idcap * sizeof(*ids));
			}
			ids[ni++] = id;
		}
	}
	Trace *traces = ppu_calloc(ni ? ni : 1, sizeof(Trace));
	for (size_t g = 0; g < ni; g++) {
		Trace *t = &traces[g];
		t->source = dup2s(source);
		t->stop = dup2s("jsonl");
		t->has_hook = t->has_entry = true;
		t->trace_id = dup2s(ids[g]);
		PpuJson *first = NULL;
		size_t offset = 0;
		for (size_t i = 0; i < n; i++) {
			PpuJson *v = ppu_json_obj_get(records[i], "trace_id");
			char *id = v ? (v->type == PPU_JSON_STRING ? dup2s(v->text)
								   : ppu_json_compact(v))
				     : dup2s("default");
			bool same = !strcmp(id, ids[g]);
			free(id);
			if (!same)
				continue;
			if (!first)
				first = records[i];
			ViewStep s = {0};
			char what[256];
			snprintf(what, sizeof(what), "%s:%s:s=%zu:before", source, ids[g], offset);
			if (!get_context(ppu_json_obj_get(records[i], "before_ctx"), s.before,
					 s.before_known, what, err, es))
				goto bad;
			snprintf(what, sizeof(what), "%s:%s:s=%zu:after", source, ids[g], offset);
			if (!get_context(ppu_json_obj_get(records[i], "after_ctx"), s.after,
					 s.after_known, what, err, es))
				goto bad;
			PpuJson *step = ppu_json_obj_get(records[i], "step");
			if (!step)
				step = ppu_json_obj_get(records[i], "index");
			s.index = step ? (int)jint(step, "step index", err, es) : (int)offset;
			s.pc = (int)jint(ppu_json_obj_get(records[i], "pc"), "pc", err, es);
			s.word = (uint64_t)jint(ppu_json_obj_get(records[i], "word"), "word", err,
						es);
			s.next_pc = (int)jint(ppu_json_obj_get(records[i], "next_pc"), "next_pc",
					      err, es);
			PpuJson *ch = ppu_json_obj_get(records[i], "changes");
			if (ch) {
				if (ch->type != PPU_JSON_ARRAY)
					return fail(err, es, "changes must be a list");
				for (size_t k = 0; k < ch->count; k++) {
					PpuJson *c = ch->items[k];
					Change *x = &s.changes[s.change_count++];
					x->index = (int)jint(ppu_json_obj_get(c, "index"),
							     "change index", err, es);
					x->old = (uint32_t)jint(ppu_json_obj_get(c, "before"),
								"change before", err, es);
					x->new = (uint32_t)jint(ppu_json_obj_get(c, "after"),
								"change after", err, es);
					x->old_known = true;
				}
			} else {
				for (int k = 0; k < PPU_TRACE_CONTEXT_WORDS; k++)
					if (s.before[k] != s.after[k]) {
						Change *x = &s.changes[s.change_count++];
						x->index = k;
						x->old = s.before[k];
						x->new = s.after[k];
						x->old_known = true;
					}
			}
			add_step(t, &s);
			offset++;
		}
		if (!t->count)
			return fail(err, es, "%s:%s: empty JSONL trace group", source, ids[g]);
		t->hook = (int)jint(ppu_json_obj_get(first, "hook"), "hook", err, es);
		PpuJson *e = ppu_json_obj_get(first, "entry");
		t->entry = e ? (int)jint(e, "entry", err, es) : 0;
		t->me = (int)jint(ppu_json_obj_get(first, "me"), "me", err, es);
		PpuJson *d = ppu_json_obj_get(first, "dbg");
		t->dbg = d ? (int)jint(d, "dbg", err, es) : 0;
		PpuJson *st = ppu_json_obj_get(first, "stop");
		if (st) {
			free(t->stop);
			t->stop = st->type == PPU_JSON_STRING ? dup2s(st->text)
							      : ppu_json_compact(st);
		}
		PpuJson *r = ppu_json_obj_get(first, "rc");
		if (r) {
			t->rc = (int)jint(r, "rc", err, es);
			t->has_rc = true;
		}
		PpuJson *rs = ppu_json_obj_get(first, "resumed");
		if (rs) {
			t->resumed = (int)jint(rs, "resumed", err, es);
			t->has_resumed = true;
		}
		PpuJson *f = ppu_json_obj_get(first, "final");
		if (f) {
			t->final = (int)jint(f, "final", err, es);
			t->has_final = true;
		}
		PpuJson *u = ppu_json_obj_get(first, "us");
		if (u) {
			t->us = (int)jint(u, "us", err, es);
			t->has_us = true;
		}
		t->traffic = json_meta_string(ppu_json_obj_get(first, "traffic"));
		t->raw = json_meta_string(ppu_json_obj_get(first, "raw"));
		t->has_initial = true;
		memcpy(t->initial, t->steps[0].before, sizeof(t->initial));
		char *esource = ppu_malloc(strlen(source) + strlen(ids[g]) + 2);
		sprintf(esource, "%s:%s", source, ids[g]);
		free(t->source);
		t->source = esource;
		if (!validate_steps(t, err, es))
			goto bad;
		free(t->source);
		t->source = dup2s(source);
		continue;
	bad:
		return false;
	}
	if (!ni)
		return fail(err, es, "%s: JSONL input contains no trace records", source);
	*out = traces;
	*outn = ni;
	for (size_t i = 0; i < ni; i++)
		free(ids[i]);
	free(ids);
	for (size_t i = 0; i < n; i++)
		ppu_json_free(records[i]);
	free(records);
	free(copy);
	return true;
}

static bool load_context_map(const char *path, ContextMap *m, char *err, size_t es)
{
	memset(m, 0, sizeof(*m));
	size_t len;
	char *text = ppu_read_file(path, &len);
	if (!text)
		return fail(err, es, "cannot read context map %s", path);
	PpuJson *j = ppu_json_parse(text, err, es);
	free(text);
	if (!j)
		return false;
	PpuJson *r = ppu_json_obj_get(j, "registers");
	if (!r || r->type != PPU_JSON_OBJECT) {
		ppu_json_free(j);
		return fail(err, es, "%s: missing registers object", path);
	}
	for (size_t i = 0; i < r->count; i++) {
		PpuJson *e = r->items[i];
		PpuJson *w = ppu_json_obj_get(e, "word");
		if (!e || e->type != PPU_JSON_OBJECT || !w || w->type != PPU_JSON_NUMBER) {
			ppu_json_free(j);
			return fail(err, es, "%s: invalid entry for %s", path, r->keys[i]);
		}
		int v = (int)w->number;
		if (v < 0 || v >= PPU_TRACE_CONTEXT_WORDS) {
			ppu_json_free(j);
			return fail(err, es, "%s: invalid entry for %s", path, r->keys[i]);
		}
		m->mapped[v] = true;
		m->name[v] = dup2s(r->keys[i]);
	}
	ppu_json_free(j);
	return true;
}

/* Release the register names loaded by load_context_map(). */
static void context_map_free(ContextMap *m)
{
	for (int i = 0; i < PPU_TRACE_CONTEXT_WORDS; i++) {
		free(m->name[i]);
		m->name[i] = NULL;
	}
}

static char *read_input(const char *path, char *err, size_t es)
{
	if (!strcmp(path, "-")) {
		PpuBuffer b;
		ppu_buf_init(&b);
		char buf[4096];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), stdin)))
			ppu_buf_append(&b, buf, n);
		return ppu_buf_take(&b);
	}
	size_t len = strlen(path);
	if (len >= 3 && !strcmp(path + len - 3, ".gz")) {
		PpuBuffer cmd;
		ppu_buf_init(&cmd);
		ppu_buf_printf(&cmd, "gzip -dc -- '");
		for (const char *p = path; *p; p++) {
			if (*p == '\'')
				ppu_buf_puts(&cmd, "'\\''");
			else
				ppu_buf_putc(&cmd, *p);
		}
		ppu_buf_putc(&cmd, '\'');
		FILE *f = popen(cmd.data, "r");
		free(cmd.data);
		if (!f) {
			fail(err, es, "cannot run gzip");
			return NULL;
		}
		PpuBuffer b;
		ppu_buf_init(&b);
		char buf[4096];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)))
			ppu_buf_append(&b, buf, n);
		int rc = pclose(f);
		if (rc) {
			ppu_buf_free(&b);
			fail(err, es, "gzip failed");
			return NULL;
		}
		return ppu_buf_take(&b);
	}
	char *s = ppu_read_file(path, &len);
	if (!s) {
		fail(err, es, "%s", strerror(errno));
		return NULL;
	}
	return s;
}

static char *step_syntax(const ViewStep *s, const Trace *t)
{
	PpuDecoded d = ppu_isa_decode(s->word);
	char *text = ppu_isa_format_instruction(&d, NULL, NULL);
	if (s->index == 0 && t->entry && t->has_hook && s->pc == t->hook &&
	    !strcmp(d.family, "jmp")) {
		PpuBuffer b;
		ppu_buf_init(&b);
		ppu_buf_puts(&b, text);
		ppu_buf_puts(&b, " ; injected entry jump");
		free(text);
		return ppu_buf_take(&b);
	}
	return text;
}

static void reg_names(PpuBuffer *b, uint64_t bits)
{
	bool any = false;
	for (int i = 0; i < 64; i++)
		if (bits & (UINT64_C(1) << i)) {
			ppu_buf_printf(b, "%sr%d", any ? ", " : "", i);
			any = true;
		}
	if (!any)
		ppu_buf_puts(b, "(none)");
}

static void int_list(PpuBuffer *b, const int *v, size_t n)
{
	ppu_buf_putc(b, '[');
	for (size_t i = 0; i < n; i++)
		ppu_buf_printf(b, "%s%d", i ? ", " : "", v[i]);
	ppu_buf_putc(b, ']');
}

static int cmp_int_trace(const void *a, const void *b)
{
	int x = *(const int *)a;
	int y = *(const int *)b;
	return x < y ? -1 : x > y;
}

static char *render_listing(const Trace *t, const ContextMap *m)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	ppu_buf_printf(&b, "Trace %s hook=", t->source);
	if (t->has_hook)
		ppu_buf_printf(&b, "%d", t->hook);
	else
		ppu_buf_puts(&b, "unknown");
	ppu_buf_puts(&b, " entry=");
	if (t->has_entry)
		ppu_buf_printf(&b, "%d", t->entry);
	else
		ppu_buf_puts(&b, "unknown");
	ppu_buf_printf(&b, " me=%d dbg=%d stop=%s final=", t->me, t->dbg,
		       t->stop ? t->stop : "unknown");
	if (t->has_final)
		ppu_buf_printf(&b, "%02x", t->final);
	else
		ppu_buf_puts(&b, "unknown");
	ppu_buf_puts(&b, " us=");
	if (t->has_us)
		ppu_buf_printf(&b, "%d", t->us);
	else
		ppu_buf_puts(&b, "unknown");
	if (t->trace_id)
		ppu_buf_printf(&b, "\n  trace_id=%s traffic=%s raw=%s", t->trace_id,
			       t->traffic ? t->traffic : "None", t->raw ? t->raw : "None");
	uint64_t reads = 0;
	uint64_t writes = 0;
	uint64_t observed = 0;
	int packet[4096];
	int branches[4096];
	int others[4096];
	int cbrs[4096];
	size_t np = 0;
	size_t nb = 0;
	size_t no = 0;
	size_t nc = 0;
	int cbr_target[4096];
	int cbr_next[4096];
	char *cbr_outcome[4096];
	for (size_t i = 0; i < t->count; i++) {
		const ViewStep *s = &t->steps[i];
		char *syntax = step_syntax(s, t);
		PpuDecoded d = ppu_isa_decode(s->word);
		ppu_buf_printf(&b, "\ns=%-3d pc=%04d w=%016" PRIx64 " next=%04d", s->index, s->pc,
			       s->word, s->next_pc);
		if (s->next_pc != s->pc + 1)
			ppu_buf_printf(&b, " --> %04d", s->next_pc);
		ppu_buf_printf(&b, "  %s  [family=%s, confidence=%s]", syntax, d.family,
			       d.confidence);
		free(syntax);
		PpuRegAccess a = ppu_isa_register_accesses(&d);
		reads |= a.reads;
		writes |= a.writes;
		if (!strcmp(d.family, "ld_pkt") && d.fields.register_count == 2 &&
		    d.fields.dst_reg > 0)
			writes |= UINT64_C(1) << (d.fields.dst_reg - 1);
		for (size_t k = 0; k < s->change_count; k++) {
			const Change *c = &s->changes[k];
			int idx = c->index;
			if (m->mapped[idx]) {
				const char *name = m->name[idx];
				char old[32];
				if (!c->old_known)
					strcpy(old, "????????");
				else
					snprintf(old, sizeof(old), "0x%08x", c->old);
				const char *half =
					!c->old_known ? "unknown baseline"
						      : ((c->old & 0xffff) == (c->new & 0xffff)
								 ? "high16"
								 : ((c->old >> 16) == (c->new >> 16)
									    ? "low16"
									    : "low16+high16"));
				ppu_buf_printf(&b, "\n    %s: %s -> 0x%08x [%s]", name, old, c->new,
					       half);
				int rn = atoi(name + 1);
				if (rn >= 0 && rn < 64)
					observed |= UINT64_C(1) << rn;
			} else if (idx == 128) {
				char old[32];
				if (c->old_known)
					snprintf(old, sizeof(old), "0x%08x", c->old);
				else
					strcpy(old, "????????");
				ppu_buf_printf(&b, "\n    flags: %s -> 0x%08x", old, c->new);
			} else if (idx < 64) {
				char old[32];
				if (c->old_known)
					snprintf(old, sizeof(old), "%02x %02x %02x %02x",
						 c->old >> 24, (c->old >> 16) & 255,
						 (c->old >> 8) & 255, c->old & 255);
				else
					strcpy(old, "????????");
				ppu_buf_printf(
					&b, "\n    pkt[0x%03x..0x%03x]: %s -> %02x %02x %02x %02x",
					idx * 4, idx * 4 + 3, old, c->new >> 24,
					(c->new >> 16) & 255, (c->new >> 8) & 255, c->new & 255);
				if (np < 4096)
					packet[np++] = idx;
			} else {
				char old[32];
				if (c->old_known)
					snprintf(old, sizeof(old), "0x%08x", c->old);
				else
					strcpy(old, "????????");
				ppu_buf_printf(&b, "\n    c%d: %s -> 0x%08x", idx, old, c->new);
			}
		}
		if (s->next_pc != s->pc + 1) {
			bool branch = !strcmp(d.family, "jmp") || !strcmp(d.family, "cbr") ||
				      !strcmp(d.family, "branch_bit") ||
				      !strcmp(d.family, "breg_branch") ||
				      !strcmp(d.family, "call") || !strcmp(d.family, "jr");
			if (branch) {
				if (nb < 4096)
					branches[nb++] = (int)i;
			} else if (no < 4096)
				others[no++] = (int)i;
		}
		if (!strcmp(d.family, "cbr") && nc < 4096) {
			cbrs[nc] = (int)i;
			cbr_target[nc] = (int)d.fields.target_pc;
			cbr_next[nc] = s->next_pc;
			char out[64];
			if (s->next_pc == (int)d.fields.target_pc)
				strcpy(out, "taken");
			else if (s->next_pc == s->pc + 1)
				strcpy(out, "not taken");
			else
				snprintf(out, sizeof(out), "unexpected next %d", s->next_pc);
			cbr_outcome[nc] = dup2s(out);
			nc++;
		}
	}
	qsort(packet, np, sizeof(int), cmp_int_trace);
	size_t nu = 0;
	for (size_t i = 0; i < np; i++)
		if (!nu || packet[i] != packet[nu - 1])
			packet[nu++] = packet[i];
	np = nu;
	if (!t->count)
		ppu_buf_puts(&b, "\n  (no steps)");
	ppu_buf_printf(&b, "\nSummary:\n  steps: %zu\n  registers read: ", t->count);
	reg_names(&b, reads);
	ppu_buf_puts(&b, "\n  registers written: ");
	reg_names(&b, writes);
	ppu_buf_puts(&b, "\n  observed register writes: ");
	reg_names(&b, observed);
	ppu_buf_puts(&b, "\n  packet words changed: ");
	int_list(&b, packet, np);
	ppu_buf_printf(&b, "\n  branches taken: %zu", nb);
	for (size_t i = 0; i < nb; i++) {
		const ViewStep *s = &t->steps[branches[i]];
		char *syntax = step_syntax(s, t);
		ppu_buf_printf(&b, "\n    s=%d pc=%04d --> %04d  %s", s->index, s->pc, s->next_pc,
			       syntax);
		free(syntax);
	}
	for (size_t i = 0; i < no; i++) {
		const ViewStep *s = &t->steps[others[i]];
		PpuDecoded d = ppu_isa_decode(s->word);
		ppu_buf_printf(&b, "\n    other s=%d pc=%04d --> %04d family=%s", s->index, s->pc,
			       s->next_pc, d.family);
	}
	for (size_t i = 0; i < nc; i++) {
		const ViewStep *s = &t->steps[cbrs[i]];
		ppu_buf_printf(&b, "\n    cbr s=%d pc=%04d: %s (target=%d, next=%d)", s->index,
			       s->pc, cbr_outcome[i], cbr_target[i], cbr_next[i]);
		free(cbr_outcome[i]);
	}
	return ppu_buf_take(&b);
}

static char *html_escape(const char *s)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		switch (*p) {
		case '&':
			ppu_buf_puts(&b, "&amp;");
			break;
		case '<':
			ppu_buf_puts(&b, "&lt;");
			break;
		case '>':
			ppu_buf_puts(&b, "&gt;");
			break;
		case '"':
			ppu_buf_puts(&b, "&quot;");
			break;
		case '\'':
			ppu_buf_puts(&b, "&#x27;");
			break;
		default:
			ppu_buf_putc(&b, (char)*p);
		}
	}
	return ppu_buf_take(&b);
}

static char *render_html(Trace *traces, size_t n, const ContextMap *m)
{
	PpuBuffer listings;
	ppu_buf_init(&listings);
	for (size_t i = 0; i < n; i++) {
		if (i)
			ppu_buf_puts(&listings, "\n\n");
		char *s = render_listing(&traces[i], m);
		ppu_buf_puts(&listings, s);
		free(s);
	}
	char *esc = html_escape(listings.data ? listings.data : "");
	PpuBuffer b;
	ppu_buf_init(&b);
	ppu_buf_puts(
		&b,
		"<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><meta "
		"name=\"viewport\" content=\"width=device-width, initial-scale=1\"><title>PPU "
		"trace viewer</title><style>body{background:#11151c;color:#e6edf3;font:14px/1.45 "
		"ui-monospace,SFMono-Regular,Consolas,monospace;margin:0;padding:24px}h1{font-"
		"size:20px;color:#7cc7ff}pre{white-space:pre-wrap;overflow-wrap:anywhere;"
		"background:#0b0f14;border:1px solid "
		"#293444;border-radius:8px;padding:16px}</style></head><body><h1>PPU single-step "
		"traces</h1><pre>");
	ppu_buf_puts(&b, esc);
	ppu_buf_puts(&b, "</pre></body></html>\n");
	free(esc);
	ppu_buf_free(&listings);
	return ppu_buf_take(&b);
}

int ppu_trace_cli(int argc, char **argv)
{
	const char **inputs = ppu_malloc((argc + 1) * sizeof(char *));
	int ni = 0;
	const char *format = "auto";
	const char *cmap = NULL;
	const char *html = NULL;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--format")) {
			if (++i >= argc)
				return 2;
			format = argv[i];
		} else if (!strcmp(argv[i], "--context-map")) {
			if (++i >= argc)
				return 2;
			cmap = argv[i];
		} else if (!strcmp(argv[i], "--html")) {
			if (++i >= argc)
				return 2;
			html = argv[i];
		} else
			inputs[ni++] = argv[i];
	}
	if (!ni)
		return 2;
	ContextMap m;
	char err[PPU_ERROR_SIZE] = {0};
	Trace *all = NULL;
	size_t alln = 0;
	size_t allcap = 0;
	char *text = NULL;
	int rc = 2;

	if (!load_context_map(cmap ? cmap : ppu_data_path("context-map.json"), &m, err,
			      sizeof(err))) {
		fprintf(stderr, "trace_view: error: %s\n", err);
		context_map_free(&m);
		free(inputs);
		return 2;
	}
	for (int i = 0; i < ni; i++) {
		text = read_input(inputs[i], err, sizeof(err));
		if (!text) {
			fprintf(stderr, "trace_view: error: %s\n", err);
			goto out;
		}
		char *first = text;

		while (*first && isspace((unsigned char)*first))
			first++;
		const char *sel = format;

		if (!strcmp(sel, "auto"))
			sel = *first == '{' ? "jsonl" : "raw";
		if (!strcmp(sel, "jsonl")) {
			Trace *t = NULL;
			size_t n = 0;

			if (!parse_jsonl(text, inputs[i], &t, &n, err, sizeof(err))) {
				fprintf(stderr, "trace_view: error: %s\n", err);
				goto out;
			}
			if (alln + n > allcap) {
				allcap = alln + n;
				all = ppu_realloc(all, allcap * sizeof(*all));
			}
			for (size_t k = 0; k < n; k++)
				all[alln++] = t[k];
			free(t);
		} else {
			Trace t;

			if (!parse_raw(text, inputs[i], &t, err, sizeof(err))) {
				fprintf(stderr, "trace_view: error: %s\n", err);
				goto out;
			}
			if (alln == allcap) {
				allcap = allcap ? allcap * 2 : 8;
				all = ppu_realloc(all, allcap * sizeof(*all));
			}
			all[alln++] = t;
		}
		free(text);
		text = NULL;
	}
	if (html) {
		char *page = render_html(all, alln, &m);

		if (!strcmp(html, "-")) {
			fputs(page, stdout);
		} else {
			if (ppu_write_file(html, page, strlen(page))) {
				free(page);
				goto out;
			}
			fprintf(stderr, "wrote %s\n", html);
		}
		free(page);
	} else {
		for (size_t i = 0; i < alln; i++) {
			if (i)
				fputs("\n\n", stdout);
			char *listing = render_listing(&all[i], &m);

			fputs(listing, stdout);
			free(listing);
		}
		fputc('\n', stdout);
	}
	rc = 0;
out:
	free(text);
	for (size_t i = 0; i < alln; i++)
		trace_free(&all[i]);
	free(all);
	context_map_free(&m);
	free(inputs);
	return rc;
}
