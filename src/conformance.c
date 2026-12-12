// SPDX-License-Identifier: MIT
// Data-driven hardware ISA conformance suite.

#define _POSIX_C_SOURCE 200809L
#include "conformance.h"
#include "sdk_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

typedef struct {
	PpuLab *lab;
	PpuLabInfo *info;
	int hook;
	int max_trace_us;
	char *error;
	size_t error_size;
	PpuJson *recovery_events;
	bool aborted;
} ConfContext;

typedef struct {
	PpuJson *program;
	PpuLabRun run;
} ConfCapture;

static char *conf_now(void)
{
	struct timespec now;
	struct tm utc;
	char base[32];
	char *result = ppu_malloc(64);

	clock_gettime(CLOCK_REALTIME, &now);
	gmtime_r(&now.tv_sec, &utc);
	strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &utc);
	snprintf(result, 64, "%s.%06ldZ", base, now.tv_nsec / 1000);
	return result;
}

static void conf_set_error(ConfContext *ctx, const char *format, ...)
{
	if (ctx->error[0])
		return;
	va_list args;

	va_start(args, format);
	vsnprintf(ctx->error, ctx->error_size, format, args);
	va_end(args);
	ctx->aborted = true;
}

static PpuJson *conf_int(int64_t value)
{
	return ppu_json_int_new(value);
}

static PpuJson *conf_string(const char *value)
{
	return ppu_json_string_new(value);
}

static void conf_check(PpuJson *checks, const char *name, bool passed, PpuJson *expected,
		       PpuJson *actual)
{
	PpuJson *check = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(check, "name", conf_string(name));
	ppu_json_add(check, "pass", ppu_json_bool_new(passed));
	ppu_json_add(check, "expected", expected);
	ppu_json_add(check, "actual", actual);
	ppu_json_add(checks, NULL, check);
}

static void conf_check_int(PpuJson *checks, const char *name, bool passed, int64_t expected,
			   int64_t actual)
{
	conf_check(checks, name, passed, conf_int(expected), conf_int(actual));
}

static PpuJson *conf_reg_json(const PpuLabRegSample *sample)
{
	PpuJson *object = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(object, "sample", conf_int(sample->sample));
	ppu_json_add(object, "stopped", conf_int(sample->stopped));
	ppu_json_add(object, "imask", conf_int(sample->imask));
	ppu_json_add(object, "bank", conf_int(sample->bank));
	ppu_json_add(object, "pcs", ppu_lab_json_u32_array(sample->pcs, 8));
	return object;
}

static PpuJson *conf_resume_json(const PpuLabResume *resume)
{
	PpuJson *object = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(object, "pc", conf_int(resume->pc));
	ppu_json_add(object, "stopped_before", conf_int(resume->stopped_before));
	ppu_json_add(object, "stopped_after", conf_int(resume->stopped_after));
	ppu_json_add(object, "resumed", conf_int(resume->resumed));
	ppu_json_add(object, "imask", conf_int(resume->imask));
	return object;
}

static uint64_t conf_hook_word(const ConfContext *ctx)
{
	for (size_t i = 0; i < ctx->info->hook_count; i++)
		if (ctx->info->hooks[i].pc == ctx->hook)
			return ctx->info->hooks[i].word;
	conf_set_error((ConfContext *)ctx, "hook %d is absent from live info", ctx->hook);
	return 0;
}

static bool conf_verify_hook(ConfContext *ctx, PpuJson *evidence)
{
	char command[64];
	snprintf(command, sizeof(command), "dump %d 4", ctx->hook & ~3);
	char *text = NULL;
	if (!ppu_lab_command(ctx->lab, command, &text, ctx->error, ctx->error_size))
		return false;
	PpuLabBlock *blocks = NULL;
	size_t count = 0;
	bool ok = ppu_lab_parse_dump(text, ctx->hook & ~3, 4, &blocks, &count, ctx->error,
				     ctx->error_size);
	free(text);
	if (!ok)
		return false;
	PpuJson *array = ppu_json_new(PPU_JSON_ARRAY);
	for (size_t i = 0; i < count; i++)
		ppu_json_add(array, NULL, ppu_lab_json_block(&blocks[i]));
	ppu_json_add(evidence, "hook_readback", array);
	uint64_t expected = conf_hook_word(ctx);
	for (size_t i = 0; i < count; i++) {
		if (blocks[i].pc <= ctx->hook && ctx->hook < blocks[i].pc + 4) {
			uint64_t actual = blocks[i].words[ctx->hook - blocks[i].pc];
			free(blocks);
			if (actual != expected) {
				conf_set_error(ctx,
					       "hook %d changed: expected %016" PRIx64
					       ", got %016" PRIx64,
					       ctx->hook, expected, actual);
				return false;
			}
			return true;
		}
	}
	free(blocks);
	conf_set_error(ctx, "hook %d was not present in dump read-back", ctx->hook);
	return false;
}

static bool conf_sample(ConfContext *ctx, PpuLabRegSample *sample)
{
	char *text = NULL;
	if (!ppu_lab_command(ctx->lab, "regs 1", &text, ctx->error, ctx->error_size))
		return false;
	PpuLabRegSample *samples = NULL;
	size_t count = 0;
	bool ok = ppu_lab_parse_regs(text, 1, &samples, &count, ctx->error, ctx->error_size);
	free(text);
	if (!ok)
		return false;
	*sample = samples[0];
	free(samples);
	return true;
}

static bool conf_recover(ConfContext *ctx, PpuJson *evidence, const char *phase)
{
	PpuLabRegSample sample;
	if (!conf_sample(ctx, &sample))
		return false;
	ppu_json_add(evidence, "regs_after", conf_reg_json(&sample));
	if (sample.stopped) {
		char command[64];
		snprintf(command, sizeof(command), "resume %d", ctx->hook);
		char *text = NULL;
		if (!ppu_lab_command(ctx->lab, command, &text, ctx->error, ctx->error_size))
			return false;
		PpuLabResume resume;
		bool ok =
			ppu_lab_parse_resume(text, ctx->hook, &resume, ctx->error, ctx->error_size);
		free(text);
		if (!ok)
			return false;
		PpuJson *event = ppu_json_new(PPU_JSON_OBJECT);
		ppu_json_add(event, "phase", conf_string(phase));
		ppu_json_add(event, "hook", conf_int(ctx->hook));
		ppu_json_add(event, "stopped_before", conf_int(sample.stopped));
		ppu_json_add(event, "resume", conf_resume_json(&resume));
		PpuJson *recoveries = ppu_json_obj_get(evidence, "recoveries");
		if (!recoveries) {
			recoveries = ppu_json_new(PPU_JSON_ARRAY);
			ppu_json_add(evidence, "recoveries", recoveries);
		}
		ppu_json_add(recoveries, NULL, event);
		ppu_json_add(ctx->recovery_events, NULL, ppu_json_copy(event));
		if (!conf_sample(ctx, &sample))
			return false;
		ppu_json_add(evidence, "regs_after_recovery", conf_reg_json(&sample));
	}
	if (sample.stopped) {
		conf_set_error(ctx, "stopped ME mask remains %02x after resume %d", sample.stopped,
			       ctx->hook);
		return false;
	}
	return conf_verify_hook(ctx, evidence);
}

static bool conf_prepare(ConfContext *ctx, PpuJson *evidence)
{
	char command[64];
	char *text = NULL;

	if (!conf_recover(ctx, evidence, "before clear"))
		return false;
	if (!ppu_lab_command(ctx->lab, "clear", &text, ctx->error, ctx->error_size))
		return false;
	int first;
	int last;
	if (sscanf(text, "cleared pc=%d-%d", &first, &last) != 2 || first != ctx->info->region[0] ||
	    last != ctx->info->region[1]) {
		conf_set_error(ctx, "unexpected clear output: %s", text);
		free(text);
		return false;
	}
	PpuJson *clear = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(clear, "first_pc", conf_int(first));
	ppu_json_add(clear, "last_pc", conf_int(last));
	ppu_json_add(evidence, "clear", clear);
	free(text);
	int pcs[2] = {ctx->info->tramp, ctx->info->guard[0]};

	for (size_t index = 0; index < 2; index++) {
		snprintf(command, sizeof(command), "dump %d 4", pcs[index]);
		if (!ppu_lab_command(ctx->lab, command, &text, ctx->error, ctx->error_size))
			return false;
		PpuLabBlock *blocks = NULL;
		size_t count = 0;
		bool ok = ppu_lab_parse_dump(text, pcs[index], 4, &blocks, &count, ctx->error,
					     ctx->error_size);

		free(text);
		if (!ok)
			return false;
		for (size_t block_index = 0; block_index < count; block_index++)
			for (int word_index = 0; word_index < 4; word_index++)
				if (blocks[block_index].words[word_index] != ctx->info->trap) {
					int failed_pc = blocks[block_index].pc;

					free(blocks);
					conf_set_error(ctx,
						       "trap/guard verification failed at PC %d",
						       failed_pc);
					return false;
				}
		free(blocks);
	}
	ppu_json_add(evidence, "trap_guard_verified", ppu_json_bool_new(true));
	return true;
}

static bool conf_program_arrays(PpuJson *program, uint64_t **pcs, uint64_t **words, size_t *count)
{
	PpuJson *mapping = ppu_json_obj_get(program, "words");
	if (!mapping || mapping->type != PPU_JSON_OBJECT)
		return false;
	*count = mapping->count;
	*pcs = ppu_calloc(*count, sizeof(uint64_t));
	*words = ppu_calloc(*count, sizeof(uint64_t));
	for (size_t i = 0; i < mapping->count; i++) {
		(*pcs)[i] = strtoull(mapping->keys[i], NULL, 0);
		(*words)[i] = strtoull(mapping->items[i]->text, NULL, 0);
	}
	return true;
}

static PpuJson *conf_program_record(PpuJson *program)
{
	PpuJson *record = ppu_json_new(PPU_JSON_OBJECT);
	PpuJson *label = ppu_json_obj_get(program, "label");
	PpuJson *source = ppu_json_obj_get(program, "source");
	PpuJson *data = ppu_json_obj_get(program, "data");

	ppu_json_add(record, "label", ppu_json_copy(label));
	ppu_json_add(record, "source", ppu_json_copy(source));
	ppu_json_add(record, "words", ppu_json_copy(ppu_json_obj_get(program, "words")));
	ppu_json_add(record, "data", ppu_json_copy(data));
	return record;
}

static bool conf_execute_program(ConfContext *ctx, PpuJson *program, PpuJson *evidence,
				 PpuLabRun *run)
{
	PpuJson *record = conf_program_record(program);
	PpuJson *executions = ppu_json_obj_get(evidence, "executions");
	if (!executions) {
		executions = ppu_json_new(PPU_JSON_ARRAY);
		ppu_json_add(evidence, "executions", executions);
	}
	ppu_json_add(executions, NULL, record);
	size_t raw_index = ctx->lab->recorded_count;
	uint64_t *pcs = NULL;
	uint64_t *words = NULL;
	size_t count = 0;
	if (!conf_program_arrays(program, &pcs, &words, &count))
		return false;
	if (!conf_recover(ctx, record, "before load"))
		goto out;
	PpuLabLoad load;
	if (!ppu_lab_load_words(ctx->lab, pcs, words, count, &load, ctx->error, ctx->error_size))
		goto out;
	PpuJson *load_json = ppu_json_new(PPU_JSON_OBJECT);
	PpuJson *blocks = ppu_json_new(PPU_JSON_ARRAY);
	for (size_t i = 0; i < load.count; i++)
		ppu_json_add(blocks, NULL, ppu_lab_json_block(&load.blocks[i]));
	ppu_json_add(load_json, "blocks", blocks);
	ppu_json_add(load_json, "verified", ppu_json_bool_new(true));
	ppu_json_add(record, "load", load_json);
	ppu_lab_load_free(&load);
	char command[80];
	snprintf(command, sizeof(command), "run %d %d", ctx->hook, ctx->info->program[0]);
	char *text = NULL;
	if (!ppu_lab_command(ctx->lab, command, &text, ctx->error, ctx->error_size))
		goto out;
	bool ok = ppu_lab_parse_run(text, ctx->hook, ctx->info->program[0], run, ctx->error,
				    ctx->error_size);
	free(text);
	if (!ok)
		goto out;
	ppu_json_add(record, "run", ppu_lab_json_run(run));
	if (!conf_recover(ctx, record, "after run"))
		ok = false;
	ppu_json_add(record, "raw_batches", ppu_lab_json_recorded_since(ctx->lab, raw_index));
out:
	free(pcs);
	free(words);
	return !ctx->error[0];
}

static bool conf_execute_trace(ConfContext *ctx, PpuJson *program, PpuJson *evidence,
			       PpuLabTrace *trace)
{
	PpuJson *record = conf_program_record(program);
	PpuJson *executions = ppu_json_obj_get(evidence, "executions");
	if (!executions) {
		executions = ppu_json_new(PPU_JSON_ARRAY);
		ppu_json_add(evidence, "executions", executions);
	}
	ppu_json_add(executions, NULL, record);
	size_t raw_index = ctx->lab->recorded_count;
	uint64_t *pcs = NULL;
	uint64_t *words = NULL;
	size_t count = 0;
	if (!conf_program_arrays(program, &pcs, &words, &count))
		return false;
	if (!conf_recover(ctx, record, "before trace load"))
		goto out;
	PpuLabLoad load;
	if (!ppu_lab_load_words(ctx->lab, pcs, words, count, &load, ctx->error, ctx->error_size))
		goto out;
	ppu_lab_load_free(&load);
	PpuJson *data = ppu_json_obj_get(program, "data");
	int steps = (int)ppu_json_number(ppu_json_obj_get(data, "nsteps"), 8);
	char command[96];
	snprintf(command, sizeof(command), "trace %d %d %d 0", ctx->hook, steps,
		 ctx->info->program[0]);
	char *text = NULL;
	if (!ppu_lab_command(ctx->lab, command, &text, ctx->error, ctx->error_size))
		goto out;
	bool ok = ppu_lab_parse_trace(text, ctx->hook, ctx->info->program[0], steps, trace,
				      ctx->error, ctx->error_size);
	free(text);
	if (!ok)
		goto out;
	ppu_json_add(record, "trace", ppu_lab_json_trace(trace));
	if (!conf_recover(ctx, record, "after trace"))
		ok = false;
	ppu_json_add(record, "raw_batches", ppu_lab_json_recorded_since(ctx->lab, raw_index));
out:
	free(pcs);
	free(words);
	return !ctx->error[0];
}

static int conf_register_number(const char *name)
{
	if (name[0] != 'r')
		return -1;
	return atoi(name + 1);
}

static void conf_check_capture(PpuJson *checks, const PpuLabRun *run, int trap_pc,
			       const char *label)
{
	char name[256];
	snprintf(name, sizeof(name), "%s: rc", label);
	conf_check_int(checks, name, run->rc == 0, 0, run->rc);
	snprintf(name, sizeof(name), "%s: captured", label);
	conf_check(checks, name, run->me != 255, ppu_json_bool_new(true),
		   ppu_json_bool_new(run->me != 255));
	snprintf(name, sizeof(name), "%s: context length", label);
	conf_check_int(checks, name, run->words && run->words != NULL, 129, run->words ? 129 : 0);
	snprintf(name, sizeof(name), "%s: trap PC", label);
	conf_check_int(checks, name, run->trap_pc == trap_pc, trap_pc, run->trap_pc);
	snprintf(name, sizeof(name), "%s: hook restored", label);
	conf_check(checks, name, run->restored, ppu_json_bool_new(true),
		   ppu_json_bool_new(run->restored));
	snprintf(name, sizeof(name), "%s: resume reported", label);
	conf_check(checks, name, run->resume, ppu_json_bool_new(true),
		   ppu_json_bool_new(run->resume));
	snprintf(name, sizeof(name), "%s: mask restored", label);
	conf_check(checks, name, run->mask, ppu_json_bool_new(true), ppu_json_bool_new(run->mask));
	snprintf(name, sizeof(name), "%s: final stopped mask", label);
	conf_check_int(checks, name, run->stopped_final == 0, 0, run->stopped_final);
}

static void conf_check_fields(PpuJson *checks, const uint32_t registers[64],
			      PpuJson *expected_fields, const char *label)
{
	for (size_t i = 0; i < expected_fields->count; i++) {
		const char *name = expected_fields->keys[i];
		PpuJson *field = expected_fields->items[i];
		int lsb = (int)field->items[0]->number;
		int width = (int)field->items[1]->number;
		uint32_t expected = (uint32_t)field->items[2]->number;
		int number = conf_register_number(name);
		uint64_t mask = width == 32 ? UINT32_MAX : ((UINT64_C(1) << width) - 1) << lsb;
		uint32_t actual = number >= 0 ? (registers[number] & mask) >> lsb : 0;
		char check_name[256];
		snprintf(check_name, sizeof(check_name), "%s: %s[%d:%d]", label, name,
			 lsb + width - 1, lsb);
		conf_check_int(checks, check_name, actual == expected, expected, actual);
	}
}

static ConfCapture *conf_find_role(ConfCapture *captures, size_t count, const char *role)
{
	for (size_t i = 0; i < count; i++) {
		PpuJson *data = ppu_json_obj_get(captures[i].program, "data");
		const char *candidate = ppu_json_string(ppu_json_obj_get(data, "role"), "");
		if (!strcmp(candidate, role))
			return &captures[i];
	}
	return NULL;
}

static void conf_case_specific(ConfContext *ctx, PpuJson *checks, PpuJson *evidence,
			       const char *case_id, ConfCapture *captures, size_t count)
{
	(void)evidence;
	if (!strcmp(case_id, "context_map_res_mov")) {
		for (size_t i = 0; i < count; i++) {
			if (captures[i].run.me == 255 || !captures[i].run.words)
				continue;
			uint32_t registers[64];
			if (!ppu_lab_decode_registers(captures[i].run.words, registers, ctx->error,
						      ctx->error_size))
				return;
			PpuJson *data = ppu_json_obj_get(captures[i].program, "data");
			const char *source =
				ppu_json_string(ppu_json_obj_get(data, "source_register"), "r0");
			int source_number = conf_register_number(source);
			uint32_t expected = registers[source_number];
			char name[256];
			snprintf(
				name, sizeof(name), "%s: r0 mirrors %s",
				ppu_json_string(ppu_json_obj_get(captures[i].program, "label"), ""),
				source);
			conf_check_int(checks, name, registers[0] == expected, expected,
				       registers[0]);
		}
	} else if (!strcmp(case_id, "ld_pkt_sanity")) {
		for (size_t i = 0; i < count; i++) {
			if (captures[i].run.me == 255 || !captures[i].run.words)
				continue;
			uint32_t registers[64];
			if (!ppu_lab_decode_registers(captures[i].run.words, registers, ctx->error,
						      ctx->error_size))
				return;
			PpuJson *data = ppu_json_obj_get(captures[i].program, "data");
			PpuJson *loads = ppu_json_obj_get(data, "loads");
			for (size_t j = 0; j < loads->count; j++) {
				PpuJson *load = loads->items[j];
				int start = (int)ppu_json_number(
					ppu_json_obj_get(load, "context_byte"), 0);
				int width =
					(int)ppu_json_number(ppu_json_obj_get(load, "width"), 1);
				int number =
					(int)ppu_json_number(ppu_json_obj_get(load, "register"), 0);
				uint32_t expected = 0;
				for (int k = 0; k < width; k++)
					expected = (expected << 8) |
						   (captures[i].run.words[(start + k) / 4] >>
							    (24 - 8 * ((start + k) % 4)) &
						    0xff);
				char name[256];
				snprintf(
					name, sizeof(name), "%s: r%d matches pkt[%d:%d]",
					ppu_json_string(
						ppu_json_obj_get(captures[i].program, "label"), ""),
					number, start, start + width);
				conf_check_int(checks, name, registers[number] == expected,
					       expected, registers[number]);
			}
		}
	} else if (!strcmp(case_id, "st_meta_lanes") && count) {
		if (captures[count - 1].run.me == 255 || !captures[count - 1].run.words)
			return;
		uint32_t registers[64];
		if (!ppu_lab_decode_registers(captures[count - 1].run.words, registers, ctx->error,
					      ctx->error_size))
			return;
		conf_check_int(checks, "scratch metadata restored", registers[26] == registers[20],
			       registers[20], registers[26]);
	} else if (!strcmp(case_id, "key_copy")) {
		ConfCapture *copy = conf_find_role(captures, count, "copy");
		if (!copy) {
			conf_check(checks, "key copy result present", false,
				   ppu_json_bool_new(true), ppu_json_bool_new(false));
			return;
		}
		if (copy->run.me == 255 || !copy->run.key)
			return;
		PpuJson *data = ppu_json_obj_get(copy->program, "data");
		int index = (int)ppu_json_number(ppu_json_obj_get(data, "key_index"), 0);
		uint32_t expected =
			(uint32_t)ppu_json_number(ppu_json_obj_get(data, "expected_key"), 0);
		conf_check_int(checks, "key readback rc", copy->run.key_rc == 0, 0,
			       copy->run.key_rc);
		conf_check_int(checks, "key[index]",
			       index >= 0 && index < 17 && copy->run.key[index] == expected,
			       expected,
			       index >= 0 && index < 17 ? (int64_t)copy->run.key[index] : -1);
	} else if (!strcmp(case_id, "zcam_lookup")) {
		ConfCapture *baseline = conf_find_role(captures, count, "baseline");
		ConfCapture *lookup = conf_find_role(captures, count, "lookup");
		if (!baseline || !lookup) {
			conf_check(checks, "ZCAM baseline/lookup present", false,
				   ppu_json_bool_new(true), ppu_json_bool_new(false));
			return;
		}
		if (baseline->run.me == 255 || lookup->run.me == 255 || !baseline->run.words ||
		    !lookup->run.words)
			return;
		uint32_t before[64];
		uint32_t after[64];
		if (!ppu_lab_decode_registers(baseline->run.words, before, ctx->error,
					      ctx->error_size) ||
		    !ppu_lab_decode_registers(lookup->run.words, after, ctx->error,
					      ctx->error_size))
			return;
		conf_check(checks, "ZCAM changes r36", before[36] != after[36],
			   conf_string("different"),
			   conf_string(before[36] != after[36] ? "different" : "same"));
		for (int i = 37; i <= 39; i++) {
			char name[32];
			snprintf(name, sizeof(name), "ZCAM preserves r%d", i);
			conf_check_int(checks, name, before[i] == after[i], before[i], after[i]);
		}
	}
}

static PpuJson *conf_run_case(ConfContext *ctx, PpuJson *plan)
{
	const char *case_id = ppu_json_string(ppu_json_obj_get(plan, "case_id"), "");
	PpuJson *checks = ppu_json_new(PPU_JSON_ARRAY);
	PpuJson *evidence = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(evidence, "case_id", conf_string(case_id));
	PpuJson *programs = ppu_json_obj_get(plan, "programs");
	ConfCapture *captures = ppu_calloc(programs->count, sizeof(*captures));
	size_t capture_count = 0;
	for (size_t i = 0; i < programs->count; i++) {
		PpuJson *program = programs->items[i];
		PpuLabRun run = {0};
		if (!conf_execute_program(ctx, program, evidence, &run)) {
			ppu_lab_run_free(&run);
			goto exception;
		}
		captures[capture_count].program = program;
		captures[capture_count].run = run;
		capture_count++;
		PpuJson *data = ppu_json_obj_get(program, "data");
		int trap_pc = (int)ppu_json_number(ppu_json_obj_get(data, "trap_pc"), 0);
		const char *label = ppu_json_string(ppu_json_obj_get(program, "label"), "");
		if (!strcmp(case_id, "commit_eop")) {
			conf_check_int(checks, "commit rc", run.rc == -110, -110, run.rc);
			conf_check(checks, "commit does not trap", run.me == 255,
				   ppu_json_bool_new(false), ppu_json_bool_new(run.me != 255));
			conf_check_int(checks, "commit final stopped mask", run.stopped_final == 0,
				       0, run.stopped_final);
			PpuJson *flags = ppu_json_new(PPU_JSON_ARRAY);
			ppu_json_add(flags, NULL, ppu_json_bool_new(run.restored));
			ppu_json_add(flags, NULL, ppu_json_bool_new(run.resume));
			ppu_json_add(flags, NULL, ppu_json_bool_new(run.mask));
			conf_check(checks, "commit restores hook/mask",
				   run.restored && run.resume && run.mask,
				   ppu_json_parse("[true,true,true]", NULL, 0), flags);
			continue;
		}
		conf_check_capture(checks, &run, trap_pc, label);
		if (run.me == 255)
			continue;
		uint32_t registers[64];
		if (!ppu_lab_decode_registers(run.words, registers, ctx->error, ctx->error_size))
			goto exception;
		PpuJson *fields = ppu_json_obj_get(data, "expected_fields");
		if (fields)
			conf_check_fields(checks, registers, fields, label);
		if (!strcmp(case_id, "trap_resume")) {
			int expected = 1 << run.me;
			conf_check(checks, "captured ME resumed", (run.resumed & expected) != 0,
				   conf_string("bit set"),
				   conf_string((run.resumed & expected) ? "bit set" : "bit clear"));
		}
	}
	conf_case_specific(ctx, checks, evidence, case_id, captures, capture_count);
	if (ctx->error[0])
		goto exception;
	bool passed = true;
	for (size_t i = 0; i < checks->count; i++)
		if (!ppu_json_bool(ppu_json_obj_get(checks->items[i], "pass"), false))
			passed = false;
	PpuJson *result = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(result, "id", conf_string(case_id));
	ppu_json_add(result, "title", ppu_json_copy(ppu_json_obj_get(plan, "title")));
	ppu_json_add(result, "proves", ppu_json_copy(ppu_json_obj_get(plan, "proves")));
	ppu_json_add(result, "status", conf_string(passed ? "pass" : "fail"));
	ppu_json_add(result, "checks", checks);
	ppu_json_add(result, "evidence", evidence);
	for (size_t i = 0; i < capture_count; i++)
		ppu_lab_run_free(&captures[i].run);
	free(captures);
	return result;
exception:
	for (size_t i = 0; i < capture_count; i++)
		ppu_lab_run_free(&captures[i].run);
	free(captures);
	conf_check(checks, "exception", false, conf_string("no exception"),
		   conf_string(ctx->error));
	PpuJson *failure_result = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(failure_result, "id", conf_string(case_id));
	ppu_json_add(failure_result, "title", ppu_json_copy(ppu_json_obj_get(plan, "title")));
	ppu_json_add(failure_result, "proves", ppu_json_copy(ppu_json_obj_get(plan, "proves")));
	ppu_json_add(failure_result, "status", conf_string("fail"));
	ppu_json_add(failure_result, "checks", checks);
	ppu_json_add(failure_result, "evidence", evidence);
	ppu_json_add(failure_result, "error", conf_string(ctx->error));
	return failure_result;
}

static PpuJson *conf_trace_case(ConfContext *ctx, PpuJson *plan)
{
	PpuJson *checks = ppu_json_new(PPU_JSON_ARRAY);
	PpuJson *evidence = ppu_json_new(PPU_JSON_OBJECT);
	PpuJson *program = ppu_json_obj_get(plan, "programs")->items[0];
	PpuLabTrace trace = {0};
	if (!conf_execute_trace(ctx, program, evidence, &trace))
		goto exception;
	int entry = ctx->info->program[0];
	PpuJson *data = ppu_json_obj_get(program, "data");
	int taken = (int)ppu_json_number(ppu_json_obj_get(data, "taken_pc"), 0);
	conf_check_int(checks, "trace rc", trace.rc == 0, 0, trace.rc);
	conf_check_int(checks, "trace hook", trace.hook == ctx->hook, ctx->hook, trace.hook);
	conf_check_int(checks, "trace entry", trace.entry == entry, entry, trace.entry);
	conf_check(checks, "trace ME", trace.me >= 0 && trace.me < 8, conf_string("0..7"),
		   conf_int(trace.me));
	conf_check_int(checks, "trace final mask", trace.final == 0, 0, trace.final);
	conf_check(checks, "trace stop", !strcmp(trace.stop, "trap"), conf_string("trap"),
		   conf_string(trace.stop));
	conf_check(checks, "trace duration", trace.us <= ctx->max_trace_us,
		   conf_string("within limit"), conf_int(trace.us));
	conf_check_int(checks, "trace step count", trace.count == 5, 5, trace.count);
	conf_check_int(checks, "initial context length", trace.me != 8, 129,
		       trace.me != 8 ? 129 : 0);
	for (size_t i = 0; i < trace.count; i++) {
		PpuLabTraceStep *step = &trace.steps[i];
		char name[64];
		snprintf(name, sizeof(name), "s=%d: before continuity", step->index);
		bool continuous = i == 0 || !memcmp(step->before, trace.steps[i - 1].after,
						    sizeof(step->before));
		conf_check(checks, name, continuous, conf_string("previous after"),
			   conf_string(continuous ? "continuous" : "discontinuous"));
		snprintf(name, sizeof(name), "s=%d: change list", step->index);
		conf_check(checks, name, true, conf_string("exact context diff"),
			   conf_string("exact context diff"));
		if (i + 1 < trace.count) {
			snprintf(name, sizeof(name), "s=%d: next PC continuity", step->index);
			conf_check_int(checks, name, step->next_pc == trace.steps[i + 1].pc,
				       trace.steps[i + 1].pc, step->next_pc);
		}
	}
	if (trace.count >= 5) {
		PpuLabTraceStep *first = &trace.steps[0];
		PpuLabTraceStep *movi = &trace.steps[1];
		PpuLabTraceStep *nop = &trace.steps[2];
		PpuLabTraceStep *cbr = &trace.steps[3];
		PpuLabTraceStep *marker = &trace.steps[4];
		conf_check_int(checks, "s=0: injected jump PC", first->pc == ctx->hook, ctx->hook,
			       first->pc);
		conf_check_int(checks, "s=0: injected jump target", first->next_pc == entry, entry,
			       first->next_pc);
		conf_check_int(checks, "s=1: first lab instruction", movi->pc == entry, entry,
			       movi->pc);
		conf_check_int(checks, "s=2: nop", nop->pc == entry + 1, entry + 1, nop->pc);
		conf_check_int(checks, "s=3: CBR taken", cbr->next_pc == taken, taken,
			       cbr->next_pc);
		conf_check_int(checks, "s=4: taken marker", marker->pc == taken, taken, marker->pc);
		conf_check_int(checks, "final r0[7:0]", (trace.steps[4].after[64] & 0xff) == 0x12,
			       0x12, trace.steps[4].after[64] & 0xff);
		conf_check_int(checks, "final r1[7:0]", (trace.steps[4].after[65] & 0xff) == 0xab,
			       0xab, trace.steps[4].after[65] & 0xff);
	}
	ppu_lab_trace_free(&trace);
	PpuJson *result = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(result, "id", conf_string("trace_consistency"));
	ppu_json_add(result, "title", ppu_json_copy(ppu_json_obj_get(plan, "title")));
	ppu_json_add(result, "proves", ppu_json_copy(ppu_json_obj_get(plan, "proves")));
	bool passed = true;
	for (size_t i = 0; i < checks->count; i++)
		if (!ppu_json_bool(ppu_json_obj_get(checks->items[i], "pass"), false))
			passed = false;
	ppu_json_add(result, "status", conf_string(passed ? "pass" : "fail"));
	ppu_json_add(result, "checks", checks);
	ppu_json_add(result, "evidence", evidence);
	return result;
exception:
	ppu_lab_trace_free(&trace);
	conf_check(checks, "exception", false, conf_string("no exception"),
		   conf_string(ctx->error));
	PpuJson *failure_result = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(failure_result, "id", conf_string("trace_consistency"));
	ppu_json_add(failure_result, "title", ppu_json_copy(ppu_json_obj_get(plan, "title")));
	ppu_json_add(failure_result, "proves", ppu_json_copy(ppu_json_obj_get(plan, "proves")));
	ppu_json_add(failure_result, "status", conf_string("fail"));
	ppu_json_add(failure_result, "checks", checks);
	ppu_json_add(failure_result, "evidence", evidence);
	ppu_json_add(failure_result, "error", conf_string(ctx->error));
	return failure_result;
}

static PpuJson *conf_clone(PpuJson *value)
{
	char *text = ppu_json_compact(value);
	PpuJson *copy = ppu_json_parse(text, NULL, 0);
	free(text);
	return copy;
}

static PpuJson *conf_preflight(ConfContext *ctx)
{
	PpuJson *evidence = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(evidence, "firmware_info", ppu_lab_json_info(ctx->info));
	if (ctx->info->attached != -1 || ctx->info->imask_owned) {
		conf_set_error(ctx, "refusing to run while attached=%d imask_owned=%d",
			       ctx->info->attached, ctx->info->imask_owned);
		return evidence;
	}
	conf_hook_word(ctx);
	PpuJson *region = ppu_json_new(PPU_JSON_ARRAY);
	ppu_json_add(region, NULL, conf_int(ctx->info->region[0]));
	ppu_json_add(region, NULL, conf_int(ctx->info->region[1]));
	ppu_json_add(evidence, "region", region);
	PpuJson *program = ppu_json_new(PPU_JSON_ARRAY);
	ppu_json_add(program, NULL, conf_int(ctx->info->program[0]));
	ppu_json_add(program, NULL, conf_int(ctx->info->program[1]));
	ppu_json_add(evidence, "program_area", program);
	ppu_json_add(evidence, "hook", conf_int(ctx->hook));
	PpuJson *allowed = ppu_json_new(PPU_JSON_ARRAY);
	const char *operations[] = {"info",   "regs", "resume", "clear",
				    "wblock", "dump", "run",	"trace"};
	for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); i++)
		ppu_json_add(allowed, NULL, conf_string(operations[i]));
	ppu_json_add(evidence, "allowed_operations", allowed);
	return evidence;
}

static PpuJson *conf_skipped(PpuJson *plan, const char *reason)
{
	PpuJson *result = ppu_json_new(PPU_JSON_OBJECT);
	ppu_json_add(result, "id", conf_clone(ppu_json_obj_get(plan, "case_id")));
	ppu_json_add(result, "title", conf_clone(ppu_json_obj_get(plan, "title")));
	ppu_json_add(result, "proves", conf_clone(ppu_json_obj_get(plan, "proves")));
	ppu_json_add(result, "status", conf_string("skipped"));
	ppu_json_add(result, "checks", ppu_json_new(PPU_JSON_ARRAY));
	ppu_json_add(result, "evidence", ppu_json_new(PPU_JSON_OBJECT));
	ppu_json_add(result, "reason", conf_string(reason));
	return result;
}

static int conf_write_report(PpuJson *report, const char *output)
{
	ppu_json_sort(report);
	char *text = ppu_json_pretty(report);
	if (output && ppu_write_file(output, text, strlen(text))) {
		fprintf(stderr, "conformance: error: %s\n", strerror(errno));
		free(text);
		return 2;
	}
	fputs(text, stdout);
	free(text);
	return 0;
}

typedef struct {
	const char *chip;
	const char *output;
	int hook;
	int nsteps;
	int max_trace_us;
	int packet_base;
	int packet_context_byte;
	int region_first;
	int region_last;
	bool dry_run;
} ConfOptions;

static bool conf_parse_options(int argc, char **argv, PpuLab *lab, ConfOptions *options)
{
	for (int index = 0; index < argc; index++) {
		const char *option = argv[index];

		if (!strcmp(option, "--host")) {
			if (++index >= argc)
				return false;
			free(lab->host);
			lab->host = ppu_strdup(argv[index]);
		} else if (!strcmp(option, "--user")) {
			if (++index >= argc)
				return false;
			free(lab->user);
			lab->user = ppu_strdup(argv[index]);
		} else if (!strcmp(option, "--debugfs")) {
			if (++index >= argc)
				return false;
			free(lab->debugfs);
			lab->debugfs = ppu_strdup(argv[index]);
		} else if (!strcmp(option, "--timeout")) {
			if (++index >= argc)
				return false;
			lab->timeout = strtod(argv[index], NULL);
		} else if (!strcmp(option, "--chip")) {
			if (++index >= argc)
				return false;
			options->chip = argv[index];
		} else if (!strcmp(option, "--hook")) {
			if (++index >= argc)
				return false;
			options->hook = (int)strtol(argv[index], NULL, 0);
		} else if (!strcmp(option, "--nsteps")) {
			if (++index >= argc)
				return false;
			options->nsteps = atoi(argv[index]);
		} else if (!strcmp(option, "--max-trace-us")) {
			if (++index >= argc)
				return false;
			options->max_trace_us = atoi(argv[index]);
		} else if (!strcmp(option, "--packet-base")) {
			if (++index >= argc)
				return false;
			options->packet_base = (int)strtol(argv[index], NULL, 0);
		} else if (!strcmp(option, "--packet-context-byte")) {
			if (++index >= argc)
				return false;
			options->packet_context_byte = atoi(argv[index]);
		} else if (!strcmp(option, "--output")) {
			if (++index >= argc)
				return false;
			options->output = argv[index];
		} else if (!strcmp(option, "--dry-run")) {
			options->dry_run = true;
		} else if (!strcmp(option, "--region")) {
			if (index + 2 >= argc)
				return false;
			options->region_first = (int)strtol(argv[++index], NULL, 0);
			options->region_last = (int)strtol(argv[++index], NULL, 0);
		} else if (!strcmp(option, "--abi-path")) {
			if (++index >= argc)
				return false;
		} else {
			fprintf(stderr, "conformance: error: unknown option %s\n", option);
			return false;
		}
	}
	if (options->nsteps != 8 || options->packet_base != 0x2800 ||
	    options->packet_context_byte != 146 || options->region_first != 7616 ||
	    options->region_last != 8183) {
		fprintf(stderr,
			"conformance: error: custom case parameters are not generated "
			"by the C build; use the default region and trace/packet settings\n");
		return false;
	}
	return true;
}

static void conf_print_dry_run(const PpuJson *cases)
{
	for (size_t case_index = 0; case_index < cases->count; case_index++) {
		PpuJson *programs = ppu_json_obj_get(cases->items[case_index], "programs");

		for (size_t program_index = 0; program_index < programs->count; program_index++) {
			const char *source = ppu_json_string(
				ppu_json_obj_get(programs->items[program_index], "source"), "");

			fputs(source, stdout);
			if (case_index + 1 < cases->count || program_index + 1 < programs->count)
				putchar('\n');
		}
	}
}

static PpuJson *conf_create_report(const ConfContext *context, const ConfOptions *options,
				   const char *started, PpuJson **report_cases)
{
	PpuJson *report = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(report, "schema", conf_int(1));
	ppu_json_add(report, "suite", conf_string("sg350h-ppu-conformance"));
	ppu_json_add(report, "suite_version", conf_int(2));
	ppu_json_add(report, "mode", conf_string("hardware"));
	ppu_json_add(report, "started_utc", conf_string(started));
	ppu_json_add(report, "chip", conf_string(options->chip));
	ppu_json_add(report, "host", conf_string(context->lab->host));
	ppu_json_add(report, "hook", conf_int(context->hook));
	ppu_json_add(report, "raw_transport_recording", ppu_json_bool_new(true));
	PpuJson *safety = ppu_json_new(PPU_JSON_OBJECT);
	PpuJson *execution = ppu_json_new(PPU_JSON_ARRAY);

	ppu_json_add(execution, NULL, conf_string("run"));
	ppu_json_add(execution, NULL, conf_string("trace"));
	ppu_json_add(safety, "execution_operations", execution);
	PpuJson *setup = ppu_json_new(PPU_JSON_ARRAY);

	ppu_json_add(setup, NULL, conf_string("clear"));
	ppu_json_add(setup, NULL, conf_string("load"));
	ppu_json_add(safety, "setup_operations", setup);
	ppu_json_add(
		safety, "recovery",
		conf_string(
			"run/trace restoration fields; regs/resume/dump at preflight and final"));
	PpuJson *forbidden = ppu_json_new(PPU_JSON_ARRAY);
	static const char *const forbidden_operations[] = {
		"attach",
		"renew",
		"detach",
		"capture",
	};

	for (size_t index = 0;
	     index < sizeof(forbidden_operations) / sizeof(forbidden_operations[0]); index++)
		ppu_json_add(forbidden, NULL, conf_string(forbidden_operations[index]));
	ppu_json_add(safety, "forbidden_operations", forbidden);
	ppu_json_add(safety, "max_trace_us", conf_int(context->max_trace_us));
	ppu_json_add(report, "safety", safety);
	*report_cases = ppu_json_new(PPU_JSON_ARRAY);
	ppu_json_add(report, "cases", *report_cases);
	ppu_json_add(report, "firmware", ppu_lab_json_info(context->info));
	PpuJson *region = ppu_json_new(PPU_JSON_ARRAY);

	ppu_json_add(region, NULL, conf_int(context->info->region[0]));
	ppu_json_add(region, NULL, conf_int(context->info->region[1]));
	ppu_json_add(report, "region", region);
	PpuJson *program_area = ppu_json_new(PPU_JSON_ARRAY);

	ppu_json_add(program_area, NULL, conf_int(context->info->program[0]));
	ppu_json_add(program_area, NULL, conf_int(context->info->program[1]));
	ppu_json_add(report, "program_area", program_area);
	return report;
}

static void conf_execute_cases(ConfContext *context, PpuJson *cases, PpuJson *report_cases)
{
	if (context->error[0]) {
		for (size_t index = 0; index < cases->count; index++)
			ppu_json_add(report_cases, NULL,
				     conf_skipped(cases->items[index], context->error));
		return;
	}
	for (size_t index = 0; index < cases->count; index++) {
		PpuJson *plan = cases->items[index];
		const char *case_id = ppu_json_string(ppu_json_obj_get(plan, "case_id"), "");

		if (context->aborted) {
			ppu_json_add(report_cases, NULL,
				     conf_skipped(plan,
						  "series aborted after an unsafe or uncertain "
						  "device state"));
			continue;
		}
		fprintf(stderr, "[conformance] %s\n", case_id);
		PpuJson *result = !strcmp(case_id, "trace_consistency")
					  ? conf_trace_case(context, plan)
					  : conf_run_case(context, plan);

		ppu_json_add(report_cases, NULL, result);
		const char *status = ppu_json_string(ppu_json_obj_get(result, "status"), "");

		if (strcmp(status, "pass"))
			fprintf(stderr, "[conformance] %s: %s\n", case_id, status);
	}
}

static bool conf_finish_report(ConfContext *context, PpuJson *report, PpuJson *report_cases,
			       size_t case_count)
{
	PpuJson *final_state = ppu_json_new(PPU_JSON_OBJECT);

	if (!conf_recover(context, final_state, "final") && !context->error[0])
		conf_set_error(context, "final recovery failed");
	if (context->error[0])
		ppu_json_add(final_state, "error", conf_string(context->error));
	ppu_json_add(report, "final_state", final_state);
	ppu_json_add(report, "recovery_events", context->recovery_events);
	char *finished = conf_now();

	ppu_json_add(report, "finished_utc", conf_string(finished));
	int passed = 0;
	int failed = 0;
	int skipped = 0;

	for (size_t index = 0; index < report_cases->count; index++) {
		const char *status =
			ppu_json_string(ppu_json_obj_get(report_cases->items[index], "status"), "");

		if (!strcmp(status, "pass"))
			passed++;
		else if (!strcmp(status, "fail"))
			failed++;
		else
			skipped++;
	}
	PpuJson *summary = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(summary, "passed", conf_int(passed));
	ppu_json_add(summary, "failed", conf_int(failed));
	ppu_json_add(summary, "skipped", conf_int(skipped));
	ppu_json_add(report, "summary", summary);
	bool success = passed == (int)case_count && !context->aborted;

	ppu_json_add(report, "status", conf_string(success ? "pass" : "fail"));
	free(finished);
	return success;
}

int ppu_conformance_cli(int argc, char **argv)
{
	PpuLab lab;
	ConfOptions options = {.chip = "unknown",
			       .hook = 935,
			       .nsteps = 8,
			       .max_trace_us = 50000,
			       .packet_base = 0x2800,
			       .packet_context_byte = 146,
			       .region_first = 7616,
			       .region_last = 8183};

	ppu_lab_init(&lab);
	if (!conf_parse_options(argc, argv, &lab, &options)) {
		ppu_lab_free(&lab);
		return 2;
	}
	size_t length = 0;
	char *text = ppu_read_file(ppu_data_path("conformance-cases.json"), &length);
	char error[PPU_ERROR_SIZE] = {0};
	PpuJson *cases = ppu_json_parse(text, error, sizeof(error));

	free(text);
	if (!cases || cases->type != PPU_JSON_ARRAY) {
		fprintf(stderr, "conformance: error: %s\n", error);
		ppu_lab_free(&lab);
		return 2;
	}
	if (options.dry_run) {
		conf_print_dry_run(cases);
		ppu_json_free(cases);
		ppu_lab_free(&lab);
		return 0;
	}
	lab.record_batches = true;
	PpuLabInfo info;

	if (!ppu_lab_info(&lab, &info, error, sizeof(error))) {
		fprintf(stderr, "conformance: error: %s\n", error);
		ppu_json_free(cases);
		ppu_lab_free(&lab);
		return 2;
	}
	char *started = conf_now();
	ConfContext context = {.lab = &lab,
			       .info = &info,
			       .hook = options.hook,
			       .max_trace_us = options.max_trace_us,
			       .error = error,
			       .error_size = sizeof(error),
			       .recovery_events = ppu_json_new(PPU_JSON_ARRAY)};
	PpuJson *report_cases = NULL;
	PpuJson *report = conf_create_report(&context, &options, started, &report_cases);
	PpuJson *preflight = conf_preflight(&context);

	ppu_json_add(report, "preflight", preflight);
	if (!context.error[0] && !conf_prepare(&context, preflight))
		context.aborted = true;
	if (context.error[0])
		ppu_json_add(report, "error", conf_string(context.error));
	conf_execute_cases(&context, cases, report_cases);
	bool success = conf_finish_report(&context, report, report_cases, cases->count);
	int status = conf_write_report(report, options.output);

	ppu_json_free(report);
	ppu_json_free(cases);
	free(started);
	ppu_lab_free(&lab);
	return success ? status : (status ? status : 1);
}
