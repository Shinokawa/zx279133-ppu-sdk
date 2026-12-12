// SPDX-License-Identifier: MIT
// PPUC register policy, compilation pipeline, and command-line interface.

#define _POSIX_C_SOURCE 200809L
#include "cc_internal.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool parse_unsafe(const char *text, int *out, size_t *count, PpuCcError *e)
{
	*count = 0;
	if (!*text) {
		ppu_cc_error(
			e,
			"--unsafe-regs requires a nonempty comma-separated list such as r20,r21");
		return false;
	}
	char *s = ppu_cc_strdup(text);
	char *save = NULL;
	for (char *item = strtok_r(s, ",", &save); item; item = strtok_r(NULL, ",", &save)) {
		while (isspace((unsigned char)*item))
			item++;
		char *end = item + strlen(item);
		while (end > item && isspace((unsigned char)end[-1]))
			*--end = 0;
		if ((*item != 'r' && *item != 'R') || !isdigit((unsigned char)item[1])) {
			ppu_cc_error(e, "invalid --unsafe-regs entry '%s'; use r20,r21", item);
			free(s);
			return false;
		}
		int r = atoi(item + 1);
		if (r < 0 || r > 31) {
			ppu_cc_error(
				e,
				"unsafe register r%d out of range; PPUC destinations are r0..r31",
				r);
			free(s);
			return false;
		}
		for (size_t i = 0; i < *count; i++)
			if (out[i] == r) {
				ppu_cc_error(e, "duplicate unsafe register r%d", r);
				free(s);
				return false;
			}
		out[(*count)++] = r;
	}
	for (size_t i = 0; i < *count; i++)
		for (size_t j = i + 1; j < *count; j++)
			if (out[j] < out[i]) {
				int t = out[i];
				out[i] = out[j];
				out[j] = t;
			}
	free(s);
	return true;
}

static bool select_registers(PpuCcProgram *p, const char *report_path, const char *unsafe,
			     int *pool, size_t *np, char ***warnings, size_t *nw, PpuCcError *e)
{
	*warnings = NULL;
	*nw = 0;
	if (unsafe) {
		if (!parse_unsafe(unsafe, pool, np, e))
			return false;
		if (!*np) {
			ppu_cc_error(e, "unsafe register override must not be empty");
			return false;
		}
		*warnings = ppu_malloc(sizeof(char *));
		PpuBuffer b;
		ppu_buf_init(&b);
		ppu_buf_puts(&b,
			     "unsafe register override bypasses hook liveness/confidence checks; ");
		for (size_t i = 0; i < *np; i++)
			ppu_buf_printf(&b, "%sr%d", i ? ", " : "", pool[i]);
		(*warnings)[0] = ppu_buf_take(&b);
		*nw = 1;
		return true;
	}
	const char *path = report_path ? report_path : ppu_data_path("hook-registers.json");
	size_t len;
	char *text = ppu_read_file(path, &len);
	if (!text) {
		ppu_cc_error(e, "cannot read register report %s; run liveness first", path);
		return false;
	}
	PpuJson *j = ppu_json_parse(text, e->msg, sizeof(e->msg));
	free(text);
	if (!j)
		return false;
	PpuJson *hooks = ppu_json_obj_get(j, "hooks");
	if (!j || j->type != PPU_JSON_OBJECT || !hooks || hooks->type != PPU_JSON_OBJECT) {
		ppu_cc_error(e, "%s: invalid register report; expected a 'hooks' object", path);
		ppu_json_free(j);
		return false;
	}
	char key[16];
	snprintf(key, sizeof(key), "%d", ppu_cc_hook_pc(p->hook));
	PpuJson *h = ppu_json_obj_get(hooks, key);
	if (!h || h->type != PPU_JSON_OBJECT) {
		ppu_cc_error(e, "register report has no result for hook %s (PC %d)", p->hook,
			     ppu_cc_hook_pc(p->hook));
		ppu_json_free(j);
		return false;
	}
	PpuJson *freej = ppu_json_obj_get(h, "free");
	PpuJson *conf = ppu_json_obj_get(h, "confidence");
	if (!freej || freej->type != PPU_JSON_ARRAY) {
		ppu_cc_error(e, "register report has an invalid free pool for hook %d",
			     ppu_cc_hook_pc(p->hook));
		ppu_json_free(j);
		return false;
	}
	int free_pool[32];
	size_t nf = 0;
	for (size_t i = 0; i < freej->count; i++) {
		PpuJson *v = freej->items[i];
		if (v->type != PPU_JSON_NUMBER || v->number < 0 || v->number > 31) {
			ppu_cc_error(e, "register report has an invalid free pool for hook %d",
				     ppu_cc_hook_pc(p->hook));
			ppu_json_free(j);
			return false;
		}
		free_pool[nf++] = (int)v->number;
	}
	const char *cs = ppu_json_string(conf, NULL);
	if (nf && cs && (!strcmp(cs, "high") || !strcmp(cs, "static-conservative"))) {
		for (size_t i = 0; i < nf; i++)
			pool[i] = free_pool[i];
		*np = nf;
		ppu_json_free(j);
		return true;
	}
	PpuJson *emp = ppu_json_obj_get(h, "empirical");
	if (emp && emp->type == PPU_JSON_OBJECT && ppu_json_obj_get(emp, "free")) {
		PpuJson *ef = ppu_json_obj_get(emp, "free");
		if (ef->type != PPU_JSON_ARRAY || !ef->count) {
			ppu_cc_error(e, "register report has an invalid empirical pool for hook %d",
				     ppu_cc_hook_pc(p->hook));
			ppu_json_free(j);
			return false;
		}
		size_t ne = 0;
		int ep[32];
		for (size_t i = 0; i < ef->count; i++) {
			PpuJson *v = ef->items[i];
			if (v->type != PPU_JSON_NUMBER || v->number < 0 || v->number > 31) {
				ppu_cc_error(
					e,
					"register report has an invalid empirical pool for hook %d",
					ppu_cc_hook_pc(p->hook));
				ppu_json_free(j);
				return false;
			}
			ep[ne++] = (int)v->number;
		}
		for (size_t i = 0; i < ne; i++)
			pool[i] = ep[i];
		*np = ne;
		PpuBuffer b;
		ppu_buf_init(&b);
		ppu_buf_printf(&b, "EMPIRICAL register pool ");
		for (size_t i = 0; i < ne; i++)
			ppu_buf_printf(&b, "%sr%d", i ? ", " : "", ep[i]);
		ppu_buf_printf(&b, " for PC %d (not statically proven). Basis: %s Risk: %s",
			       ppu_cc_hook_pc(p->hook),
			       ppu_json_string(ppu_json_obj_get(emp, "basis"), "?"),
			       ppu_json_string(ppu_json_obj_get(emp, "risk"), "?"));
		*warnings = ppu_malloc(sizeof(char *));
		(*warnings)[0] = ppu_buf_take(&b);
		*nw = 1;
		ppu_json_free(j);
		return true;
	}
	if (!nf) {
		ppu_cc_error(e,
			     "hook %s (PC %d) has no provably free SPRs and no empirical pool; use "
			     "--unsafe-regs r20,r21 only for deliberate experiments",
			     p->hook, ppu_cc_hook_pc(p->hook));
		ppu_json_free(j);
		return false;
	}
	ppu_cc_error(e, "hook %s (PC %d) register confidence is '%s' (free=[", p->hook,
		     ppu_cc_hook_pc(p->hook), cs ? cs : "None");
	ppu_json_free(j);
	return false;
}

void ppu_cc_result_free(PpuCompileResult *r)
{
	free(r->asm_text);
	ppu_asm_free(&r->assembly);
	free(r->hook);
	free(r->registers);
	for (size_t i = 0; i < r->warning_count; i++)
		free(r->warnings[i]);
	free(r->warnings);
	memset(r, 0, sizeof(*r));
}

/* Free a warning list produced by select_registers(). */
static void free_warning_list(char **warnings, size_t count)
{
	for (size_t i = 0; i < count; i++)
		free(warnings[i]);
	free(warnings);
}

bool ppu_cc_compile(const char *source, const char *source_name, const char *report_path,
		    const char *unsafe_regs, PpuCompileResult *out, char *err, size_t errsz)
{
	PpuCcError e = {0};
	PpuCcGenerator g = {0};
	PpuRegion region;
	PpuAssembly a;
	PpuCcProgram *p = NULL;
	char **warnings = NULL;
	size_t nw = 0;
	char *asm_text = NULL;
	int pool[32];
	size_t np = 0;
	bool ok = false;

	if (err && errsz)
		*err = 0;
	memset(out, 0, sizeof(*out));
	ppu_buf_init(&g.lines);
	p = ppu_cc_parse(source, &e);
	if (!p || !ppu_cc_analyze(p, &e) ||
	    !select_registers(p, report_path, unsafe_regs, pool, &np, &warnings, &nw, &e)) {
		ppu_cc_copy_error(err, errsz, &e);
		goto out;
	}
	if (!ppu_asm_load_abi(NULL, &region, err, errsz))
		goto out;
	g.pool_count = np;
	for (size_t i = 0; i < np; i++) {
		g.pool[i] = pool[i];
		g.avail[i] = true;
	}
	g.region = region;
	g.error = &e;

	char *safe = ppu_cc_strdup(source_name ? source_name : "<ppuc>");

	for (char *q = safe; *q; q++)
		if (*q == '\n')
			*q = ' ';
	asm_text = ppu_cc_generate(&g, p, safe, warnings, nw);
	free(safe);
	if (e.msg[0]) {
		ppu_cc_copy_error(err, errsz, &e);
		goto out;
	}
	if (region.first + g.instruction_count - 1 >= region.last - 7) {
		if (err)
			snprintf(err, errsz,
				 "program needs %zu words, outside the usable program area %" PRIu64
				 "..%" PRIu64,
				 g.instruction_count, region.first, region.last - 8);
		goto out;
	}
	if (!ppu_asm_assemble(asm_text, region.first, NULL, true, false, false, true, &a, err,
			      errsz)) {
		if (err && *err) {
			char old[PPU_ERROR_SIZE];

			snprintf(old, sizeof(old), "%s", err);
			snprintf(err, errsz,
				 "generated assembly failed assembler2 verification: %s", old);
		}
		goto out;
	}
	out->asm_text = asm_text;
	out->assembly = a;
	out->hook = ppu_cc_strdup(p->hook);
	out->register_count = np;
	out->registers = ppu_malloc(np * sizeof(int));
	memcpy(out->registers, pool, np * sizeof(int));
	out->warnings = warnings;
	out->warning_count = nw;
	asm_text = NULL;
	warnings = NULL;
	nw = 0;
	ok = true;
out:
	free(asm_text);
	free_warning_list(warnings, nw);
	ppu_buf_free(&g.lines);
	ppu_cc_program_free(p);
	return ok;
}

int ppu_cc_cli(int argc, char **argv)
{
	const char *source = NULL;
	const char *prefix = NULL;
	const char *unsafe = NULL;
	bool emit_asm = false;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--out-prefix")) {
			if (++i >= argc)
				return 2;
			prefix = argv[i];
		} else if (!strcmp(argv[i], "--emit-asm"))
			emit_asm = true;
		else if (!strcmp(argv[i], "--unsafe-regs")) {
			if (++i >= argc)
				return 2;
			unsafe = argv[i];
		} else if (argv[i][0] != '-')
			source = argv[i];
		else
			return 2;
	}
	if (!source || (!prefix && !emit_asm)) {
		fprintf(stderr, "error: supply --out-prefix X, --emit-asm, or both\n");
		return 2;
	}
	size_t len;
	char *text = ppu_read_file(source, &len);
	if (!text) {
		fprintf(stderr, "ppuc: error: %s\n", strerror(errno));
		return 2;
	}
	PpuCompileResult r;
	char err[PPU_ERROR_SIZE] = {0};
	if (!ppu_cc_compile(text, source, NULL, unsafe, &r, err, sizeof(err))) {
		fprintf(stderr, "ppuc: error: %s\n", err);
		free(text);
		return 2;
	}
	free(text);
	if (prefix) {
		uint64_t *words = ppu_malloc(r.assembly.count * sizeof(uint64_t));
		for (size_t i = 0; i < r.assembly.count; i++)
			words[i] = r.assembly.items[i].word;
		PpuBuffer b = ppu_asm_pack_words(words, r.assembly.count);
		char *p = ppu_replace_extension(prefix, ".bin");
		if (ppu_write_file(p, b.data, b.len))
			return 2;
		free(p);
		ppu_buf_free(&b);
		p = ppu_replace_extension(prefix, ".json");
		char *s = ppu_asm_format_json(&r.assembly);
		if (ppu_write_file(p, s, strlen(s)))
			return 2;
		free(p);
		free(s);
		p = ppu_replace_extension(prefix, ".lst");
		s = ppu_asm_format_listing(&r.assembly);
		if (ppu_write_file(p, s, strlen(s)))
			return 2;
		free(p);
		free(s);
		if (emit_asm) {
			p = ppu_replace_extension(prefix, ".asm");
			if (ppu_write_file(p, r.asm_text, strlen(r.asm_text)))
				return 2;
			free(p);
		}
		free(words);
	}
	if (emit_asm)
		fputs(r.asm_text, stdout);
	for (size_t i = 0; i < r.warning_count; i++)
		fprintf(stderr, "ppuc: warning: %s\n", r.warnings[i]);
	ppu_cc_result_free(&r);
	return 0;
}
