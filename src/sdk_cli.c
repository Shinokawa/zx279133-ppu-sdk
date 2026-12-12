// SPDX-License-Identifier: MIT
// Command-line interface for PPU Lab operations.

#define _POSIX_C_SOURCE 200809L
#include "sdk_internal.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	PpuLab *lab;
	PpuLabInfo *info;
	const char *operation;
	char *error;
	size_t error_size;
	bool json;
} CliContext;

static int cmd_info(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "info")) {
		if (!ppu_lab_info(ctx->lab, ctx->info, ctx->error, ctx->error_size))
			return 1;
		if (ctx->json)
			ppu_lab_print_json(ppu_lab_json_info(ctx->info));
		else
			ppu_lab_human_info(ctx->info);
		return 0;
	}
	return 1;
}

static int cmd_dump(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	(void)pos;
	(void)np;
	if (np != 2)
		return 2;
	int pc = (int)strtol(pos[0], NULL, 0);
	int count = atoi(pos[1]);
	if (count < 1 || count > 256 || pc < 0 || pc >= 16384 || count > 16384 - pc) {
		snprintf(ctx->error, ctx->error_size, "dump range must fit in PC 0-16383");
		return 1;
	}
	char command[64];
	snprintf(command, sizeof(command), "dump %d %d", pc, count);
	char *text = NULL;
	if (!ppu_lab_command(ctx->lab, command, &text, ctx->error, ctx->error_size))
		return 1;
	PpuLabBlock *blocks = NULL;
	size_t block_count = 0;
	if (!ppu_lab_parse_dump(text, pc, count, &blocks, &block_count, ctx->error,
				ctx->error_size)) {
		free(text);
		return 1;
	}
	free(text);
	if (ctx->json) {
		PpuJson *array = ppu_json_new(PPU_JSON_ARRAY);
		for (size_t i = 0; i < block_count; i++)
			ppu_json_add(array, NULL, ppu_lab_json_block(&blocks[i]));
		ppu_lab_print_json(array);
	} else {
		for (size_t i = 0; i < block_count; i++) {
			printf("pc=%d ", blocks[i].pc);
			for (int j = 0; j < 4; j++)
				printf("%s%016" PRIx64, j ? " " : "", blocks[i].words[j]);
			putchar('\n');
		}
	}
	free(blocks);
	return 0;
}

static int cmd_regs(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "regs")) {
		if (np != 1)
			return 2;
		int samples = atoi(pos[0]);
		if (samples < 1 || samples > 32) {
			snprintf(ctx->error, ctx->error_size, "samples must be in 1-32");
			return 1;
		}
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "regs %d", samples);
		char *text;
		if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size))
			return 1;
		PpuLabRegSample *s = NULL;
		size_t n = 0;
		if (!ppu_lab_parse_regs(text, samples, &s, &n, ctx->error, ctx->error_size)) {
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json) {
			PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
			for (size_t i = 0; i < n; i++) {
				PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
				ppu_json_add(o, "sample", ppu_json_int_new(s[i].sample));
				ppu_json_add(o, "stopped", ppu_json_int_new(s[i].stopped));
				ppu_json_add(o, "imask", ppu_json_int_new(s[i].imask));
				ppu_json_add(o, "bank", ppu_json_int_new(s[i].bank));
				ppu_json_add(o, "pcs", ppu_lab_json_u32_array(s[i].pcs, 8));
				ppu_json_add(a, NULL, o);
			}
			ppu_lab_print_json(a);
		} else
			for (size_t i = 0; i < n; i++) {
				printf("s=%d stopped=%08x imask=%08x bank=%08x pc", s[i].sample,
				       s[i].stopped, s[i].imask, s[i].bank);
				for (int j = 0; j < 8; j++)
					printf(" %08x", s[i].pcs[j]);
				putchar('\n');
			}
		free(s);
		return 0;
	}
	return 1;
}

static int cmd_peek(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "peek")) {
		if (np != 2)
			return 2;
		int off = (int)strtol(pos[0], NULL, 0);
		int count = atoi(pos[1]);
		if (count < 1 || count > 72 || off % 4 || off < 0x90000 || off > 0x9011f ||
		    off + count * 4 > 0x90120) {
			snprintf(ctx->error, ctx->error_size,
				 "peek range must be 4-aligned inside 0x90000..0x9011f");
			return 1;
		}
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "peek %x %d", off, count);
		char *text;
		if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size))
			return 1;
		int *offs = NULL;
		uint32_t *vals = NULL;
		size_t n = 0;
		if (!ppu_lab_parse_peek(text, off, count, &offs, &vals, &n, ctx->error,
					ctx->error_size)) {
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json) {
			PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
			for (size_t i = 0; i < n; i++) {
				PpuJson *p = ppu_json_new(PPU_JSON_ARRAY);
				ppu_json_add(p, NULL, ppu_json_int_new(offs[i]));
				ppu_json_add(p, NULL, ppu_json_int_new(vals[i]));
				ppu_json_add(a, NULL, p);
			}
			ppu_lab_print_json(a);
		} else
			for (size_t i = 0; i < n; i += 4) {
				for (size_t j = i; j < n && j < i + 4; j++)
					printf("%s%05x=%08x", j == i ? "" : " ", offs[j], vals[j]);
				putchar('\n');
			}
		free(offs);
		free(vals);
		return 0;
	}
	return 1;
}

static int cmd_clear_release(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "clear") || !strcmp(ctx->operation, "release")) {
		char *text;
		if (!ppu_lab_command(ctx->lab, ctx->operation, &text, ctx->error, ctx->error_size))
			return 1;
		if (!strcmp(ctx->operation, "clear")) {
			int f;
			int l;
			if (sscanf(text, "cleared pc=%d-%d", &f, &l) != 2 ||
			    f != ctx->info->region[0] || l != ctx->info->region[1]) {
				snprintf(ctx->error, ctx->error_size,
					 "unexpected clear output: '%s'", text);
				free(text);
				return 1;
			}
			if (ctx->json) {
				PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
				ppu_json_add(o, "first_pc", ppu_json_int_new(f));
				ppu_json_add(o, "last_pc", ppu_json_int_new(l));
				ppu_lab_print_json(o);
			} else
				printf("cleared pc=%d-%d\n", f, l);
		} else {
			PpuLabRelease r;
			if (!ppu_lab_parse_release(text, ctx->info, &r, ctx->error,
						   ctx->error_size)) {
				free(text);
				return 1;
			}
			if (ctx->json) {
				PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
				ppu_json_add(o, "first_pc", ppu_json_int_new(r.first));
				ppu_json_add(o, "last_pc", ppu_json_int_new(r.last));
				ppu_json_add(o, "idle", ppu_json_int_new((int64_t)r.idle));
				ppu_lab_print_json(o);
			} else
				printf("released pc=%d-%d idle=%016" PRIx64 "\n", r.first, r.last,
				       r.idle);
			ctx->lab->has_info = false;
			ppu_lab_info_free(&ctx->lab->info);
		}
		free(text);
		return 0;
	}
	return 1;
}

static int cmd_load(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "load")) {
		if (np != 1)
			return 2;
		uint64_t *pcs = NULL;
		uint64_t *words = NULL;
		size_t n = 0;
		if (!ppu_lab_program_from_file(pos[0], &pcs, &words, &n, ctx->error,
					       ctx->error_size))
			return 1;
		PpuLabLoad l;
		if (!ppu_lab_load_words(ctx->lab, pcs, words, n, &l, ctx->error, ctx->error_size)) {
			free(pcs);
			free(words);
			return 1;
		}
		free(pcs);
		free(words);
		if (ctx->json) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			PpuJson *a = ppu_json_new(PPU_JSON_ARRAY);
			for (size_t i = 0; i < l.count; i++)
				ppu_json_add(a, NULL, ppu_lab_json_block(&l.blocks[i]));
			ppu_json_add(o, "blocks", a);
			ppu_json_add(o, "verified", ppu_json_bool_new(true));
			ppu_lab_print_json(o);
		} else
			printf("loaded and verified %zu four-word blocks\n", l.count);
		ppu_lab_load_free(&l);
		return 0;
	}
	return 1;
}

static int cmd_resume(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "resume") || !strcmp(ctx->operation, "recover")) {
		if (np != 1)
			return 2;
		int pc = (int)strtol(pos[0], NULL, 0);
		if (pc < 0 || pc >= 16384) {
			snprintf(ctx->error, ctx->error_size, "resume PC must be in 0-16383");
			return 1;
		}
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "resume %d", pc);
		char *text;
		if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size))
			return 1;
		PpuLabResume r;
		if (!ppu_lab_parse_resume(text, pc, &r, ctx->error, ctx->error_size)) {
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			ppu_json_add(o, "pc", ppu_json_int_new(r.pc));
			ppu_json_add(o, "stopped_before", ppu_json_int_new(r.stopped_before));
			ppu_json_add(o, "stopped_after", ppu_json_int_new(r.stopped_after));
			ppu_json_add(o, "resumed", ppu_json_int_new(r.resumed));
			ppu_json_add(o, "imask", ppu_json_int_new(r.imask));
			ppu_lab_print_json(o);
		} else
			printf("resume pc=%d stopped=%02x->%02x resumed=%02x imask=%08x\n", r.pc,
			       r.stopped_before, r.stopped_after, r.resumed, r.imask);
		return 0;
	}
	return 1;
}

static int cmd_run_capture(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "run") || !strcmp(ctx->operation, "capture")) {
		int hook = 561;
		int entry = ctx->info->program[0];
		int attempts = 20;
		const char *source = NULL;
		bool traffic = false;
		if (!strcmp(ctx->operation, "run")) {
			if (np != 2)
				return 2;
			hook = (int)strtol(pos[0], NULL, 0);
			entry = (int)strtol(pos[1], NULL, 0);
		} else {
			if (np < 1)
				return 2;
			source = pos[0];
			for (size_t i = 1; i < np; i++) {
				if (!strcmp(pos[i], "--traffic"))
					traffic = true;
				else if (!strcmp(pos[i], "--hook") && i + 1 < np)
					hook = (int)strtol(pos[++i], NULL, 0);
				else if (!strcmp(pos[i], "--entry") && i + 1 < np)
					entry = (int)strtol(pos[++i], NULL, 0);
				else if (!strcmp(pos[i], "--attempts") && i + 1 < np)
					attempts = atoi(pos[++i]);
			}
		}
		if (!strcmp(ctx->operation, "capture")) {
			uint64_t *pcs = NULL;
			uint64_t *words = NULL;
			size_t n = 0;
			if (!ppu_lab_program_from_file(source, &pcs, &words, &n, ctx->error,
						       ctx->error_size))
				return 1;
			if (!ctx->info->shadow_valid) {
				char *text;
				if (!ppu_lab_command(ctx->lab, "clear", &text, ctx->error,
						     ctx->error_size)) {
					free(pcs);
					free(words);
					return 1;
				}
				free(text);
			}
			PpuLabLoad l;
			if (!ppu_lab_load_words(ctx->lab, pcs, words, n, &l, ctx->error,
						ctx->error_size)) {
				free(pcs);
				free(words);
				return 1;
			}
			free(pcs);
			free(words);
			ppu_lab_load_free(&l);
		}
		if (attempts < 1) {
			snprintf(ctx->error, ctx->error_size, "attempts must be at least 1");
			return 1;
		}
		pid_t tp = traffic ? ppu_lab_traffic_start(ctx->lab->host) : 0;
		PpuLabRun r = {0};
		bool have = false;
		for (int i = 0; i < attempts; i++) {
			char cmd[80];
			snprintf(cmd, sizeof(cmd), "run %d %d", hook, entry);
			char *text;
			if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size)) {
				ppu_lab_traffic_stop(tp);
				return 1;
			}
			if (!ppu_lab_parse_run(text, hook, entry, &r, ctx->error,
					       ctx->error_size)) {
				free(text);
				ppu_lab_traffic_stop(tp);
				return 1;
			}
			free(text);
			have = true;
			if (r.rc == 0)
				break;
		}
		ppu_lab_traffic_stop(tp);
		if (!have)
			return 1;
		if (ctx->json)
			ppu_lab_print_json(ppu_lab_json_run(&r));
		else
			ppu_lab_human_run(&r);
		ppu_lab_run_free(&r);
		return 0;
	}
	return 1;
}

static int cmd_trace(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "trace")) {
		if (np < 2)
			return 2;
		int hook = (int)strtol(pos[0], NULL, 0);
		int steps = atoi(pos[1]);
		int entry = 0;
		for (size_t i = 2; i < np; i++)
			if (!strcmp(pos[i], "--entry") && i + 1 < np)
				entry = (int)strtol(pos[++i], NULL, 0);
		if (steps < 1 || steps > 256 || hook < 0 || hook >= 16384 || entry < 0 ||
		    entry >= 16384) {
			snprintf(ctx->error, ctx->error_size, "invalid trace arguments");
			return 1;
		}
		bool known = false;
		for (size_t i = 0; i < ctx->info->hook_count; i++)
			if (ctx->info->hooks[i].pc == hook)
				known = true;
		if (!known) {
			snprintf(ctx->error, ctx->error_size,
				 "hook %d is not in the firmware hook list", hook);
			return 1;
		}
		char cmd[80];
		snprintf(cmd, sizeof(cmd), "trace %d %d %d 0", hook, steps, entry);
		char *text;
		if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size))
			return 1;
		PpuLabTrace t;
		if (!ppu_lab_parse_trace(text, hook, entry, steps, &t, ctx->error,
					 ctx->error_size)) {
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json)
			ppu_lab_print_json(ppu_lab_json_trace(&t));
		else {
			char *s = ppu_lab_format_trace(&t);
			fputs(s, stdout);
			free(s);
		}
		ppu_lab_trace_free(&t);
		return 0;
	}
	return 1;
}

static int cmd_attach(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "attach")) {
		if (np != 3)
			return 2;
		int hook = (int)strtol(pos[0], NULL, 0);
		int entry = (int)strtol(pos[1], NULL, 0);
		int lease = atoi(pos[2]);
		char cmd[96];
		snprintf(cmd, sizeof(cmd), "attach %d %d %d", hook, entry, lease);
		char *text;
		if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size))
			return 1;
		PpuLabAttach r;
		if (sscanf(text, "attach rc=%d hook=%d entry=%d lease_ms=%d", &r.rc, &r.hook,
			   &r.entry, &r.lease_ms) != 4 ||
		    r.hook != hook || r.entry != entry || r.lease_ms != lease) {
			snprintf(ctx->error, ctx->error_size, "unexpected attach output: '%s'",
				 text);
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			ppu_json_add(o, "rc", ppu_json_int_new(r.rc));
			ppu_json_add(o, "hook", ppu_json_int_new(r.hook));
			ppu_json_add(o, "entry", ppu_json_int_new(r.entry));
			ppu_json_add(o, "lease_ms", ppu_json_int_new(r.lease_ms));
			ppu_lab_print_json(o);
		} else
			printf("attach rc=%d hook=%d entry=%d lease_ms=%d\n", r.rc, r.hook, r.entry,
			       r.lease_ms);
		return 0;
	}
	return 1;
}

static int cmd_renew(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "renew")) {
		if (np != 1)
			return 2;
		int lease = atoi(pos[0]);
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "renew %d", lease);
		char *text;
		if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size))
			return 1;
		int got;
		if (sscanf(text, "renew lease_ms=%d", &got) != 1 || got != lease) {
			snprintf(ctx->error, ctx->error_size, "unexpected renew output: '%s'",
				 text);
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			ppu_json_add(o, "lease_ms", ppu_json_int_new(got));
			ppu_lab_print_json(o);
		} else
			printf("renew lease_ms=%d\n", got);
		return 0;
	}
	return 1;
}

static int cmd_detach(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "detach")) {
		char *text;
		if (!ppu_lab_command(ctx->lab, "detach", &text, ctx->error, ctx->error_size))
			return 1;
		PpuLabDetach r;
		if (sscanf(text, "detach rc=%d resumed=%x recovered=%d", &r.rc, &r.resumed,
			   &r.recovered) != 3) {
			snprintf(ctx->error, ctx->error_size, "unexpected detach output: '%s'",
				 text);
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json) {
			PpuJson *o = ppu_json_new(PPU_JSON_OBJECT);
			ppu_json_add(o, "rc", ppu_json_int_new(r.rc));
			ppu_json_add(o, "resumed", ppu_json_int_new(r.resumed));
			ppu_json_add(o, "recovered", ppu_json_int_new(r.recovered));
			ppu_lab_print_json(o);
		} else
			printf("detach rc=%d resumed=%02x recovered=%d\n", r.rc, r.resumed,
			       r.recovered);
		return 0;
	}
	return 1;
}

static int cmd_context(CliContext *ctx, const char **pos, size_t np)
{
	(void)pos;
	(void)np;
	if (!strcmp(ctx->operation, "context")) {
		if (np != 1)
			return 2;
		int me = atoi(pos[0]);
		if (me < 0 || me >= 8) {
			snprintf(ctx->error, ctx->error_size, "ME index must be in 0-7");
			return 1;
		}
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "context %d", me);
		char *text;
		if (!ppu_lab_command(ctx->lab, cmd, &text, ctx->error, ctx->error_size))
			return 1;
		PpuLabContext c;
		if (!ppu_lab_parse_context(text, me, &c, ctx->error, ctx->error_size)) {
			free(text);
			return 1;
		}
		free(text);
		if (ctx->json)
			ppu_lab_print_json(ppu_lab_json_context(&c));
		else
			ppu_lab_human_context(&c);
		return 0;
	}
	snprintf(ctx->error, ctx->error_size, "unknown operation '%s'", ctx->operation);
	return 1;
}

static int run_operation(CliContext *ctx, const char **pos, size_t count)
{
	const char *operation = ctx->operation;

	if (!strcmp(operation, "info"))
		return cmd_info(ctx, pos, count);
	if (!strcmp(operation, "dump"))
		return cmd_dump(ctx, pos, count);
	if (!strcmp(operation, "regs"))
		return cmd_regs(ctx, pos, count);
	if (!strcmp(operation, "peek"))
		return cmd_peek(ctx, pos, count);
	if (!strcmp(operation, "clear") || !strcmp(operation, "release"))
		return cmd_clear_release(ctx, pos, count);
	if (!strcmp(operation, "load"))
		return cmd_load(ctx, pos, count);
	if (!strcmp(operation, "resume") || !strcmp(operation, "recover"))
		return cmd_resume(ctx, pos, count);
	if (!strcmp(operation, "run") || !strcmp(operation, "capture"))
		return cmd_run_capture(ctx, pos, count);
	if (!strcmp(operation, "trace"))
		return cmd_trace(ctx, pos, count);
	if (!strcmp(operation, "attach"))
		return cmd_attach(ctx, pos, count);
	if (!strcmp(operation, "renew"))
		return cmd_renew(ctx, pos, count);
	if (!strcmp(operation, "detach"))
		return cmd_detach(ctx, pos, count);
	if (!strcmp(operation, "context"))
		return cmd_context(ctx, pos, count);
	snprintf(ctx->error, ctx->error_size, "unknown operation '%s'", operation);
	return 1;
}

static void lab_usage(FILE *out)
{
	fputs("usage: ppu lab [options] <operation> ...\n"
	      "\n"
	      "operations:\n"
	      "  info                          firmware, ABI, region, hooks and attach state\n"
	      "  dump PC COUNT                 read instruction words (read-only)\n"
	      "  regs SAMPLES                  sample the ME control registers\n"
	      "  peek OFFSET COUNT             read PPS registers 0x90000..0x9011f\n"
	      "  clear | release               fill the lab region with traps | restore IDLE\n"
	      "  load SOURCE                   load an .asm/.json program into the region\n"
	      "  run HOOK ENTRY                hook once, capture the first ME that traps\n"
	      "  capture SOURCE [--hook N] [--entry N] [--attempts N] [--traffic]\n"
	      "  trace HOOK STEPS [--entry N]  single-step a real packet\n"
	      "  attach HOOK ENTRY LEASE_MS | renew LEASE_MS | detach\n"
	      "  context ME                    live context of one ME\n"
	      "  resume PC | recover HOOK      resume stopped MEs\n"
	      "\n"
	      "options: --host HOST --user USER --debugfs PATH --timeout SECONDS --ssh PROGRAM\n"
	      "         --ssh-option OPTION --json\n",
	      out);
}

int ppu_lab_cli(int argc, char **argv)
{
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			lab_usage(stdout);
			return 0;
		}
	}

	PpuLab lab;
	ppu_lab_init(&lab);
	bool json = false;
	const char *op = NULL;
	const char **pos = ppu_malloc((argc + 1) * sizeof(char *));
	size_t np = 0;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--json")) {
			json = true;
			continue;
		}
		if (!strcmp(argv[i], "--host")) {
			if (++i >= argc)
				return 2;
			free(lab.host);
			lab.host = ppu_strdup(argv[i]);
			continue;
		}
		if (!strcmp(argv[i], "--user")) {
			if (++i >= argc)
				return 2;
			free(lab.user);
			lab.user = ppu_strdup(argv[i]);
			continue;
		}
		if (!strcmp(argv[i], "--debugfs")) {
			if (++i >= argc)
				return 2;
			free(lab.debugfs);
			lab.debugfs = ppu_strdup(argv[i]);
			continue;
		}
		if (!strcmp(argv[i], "--timeout")) {
			if (++i >= argc)
				return 2;
			lab.timeout = strtod(argv[i], NULL);
			continue;
		}
		if (!strcmp(argv[i], "--ssh")) {
			if (++i >= argc)
				return 2;
			free(lab.ssh);
			lab.ssh = ppu_strdup(argv[i]);
			continue;
		}
		if (!strcmp(argv[i], "--ssh-option")) {
			if (++i >= argc)
				return 2;
			lab.ssh_options = ppu_realloc(lab.ssh_options,
						      (lab.ssh_option_count + 1) * sizeof(char *));
			lab.ssh_options[lab.ssh_option_count++] = ppu_strdup(argv[i]);
			continue;
		}
		if (!op && argv[i][0] != '-')
			op = argv[i];
		else
			pos[np++] = argv[i];
	}
	if (!op) {
		lab_usage(stderr);
		return 2;
	}
	char err[PPU_ERROR_SIZE] = {0};
	PpuLabInfo info;
	bool need_info = strcmp(op, "info") != 0;
	if (need_info) {
		if (!lab.has_info && !ppu_lab_info(&lab, &info, err, sizeof(err)))
			goto error;
	}
	CliContext ctx = {.lab = &lab,
			  .info = &info,
			  .operation = op,
			  .error = err,
			  .error_size = sizeof(err),
			  .json = json};
	int result = run_operation(&ctx, pos, np);
	if (result == 1)
		goto error;
	if (result == 2) {
		ppu_lab_free(&lab);
		free(pos);
		return 2;
	}
	goto done;
error:
	if (json)
		ppu_lab_print_error_json(err, lab.error_op, lab.error_errno, lab.error_op != 0);
	else
		fprintf(stderr, "error: %s\n", err);
	ppu_lab_free(&lab);
	free(pos);
	return 1;
done:
	ppu_lab_free(&lab);
	free(pos);
	return 0;
}
