// SPDX-License-Identifier: MIT
// Differential driver for recorded PPU Lab parser responses.

#include "sdk_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool json_subset_equal_key(const PpuJson *expected, const PpuJson *actual, const char *key)
{
	if (!expected || !actual || expected->type != actual->type)
		return false;
	switch (expected->type) {
	case PPU_JSON_NULL:
		return true;
	case PPU_JSON_BOOL:
		return expected->boolean == actual->boolean;
	case PPU_JSON_NUMBER:
		if (key && !strcmp(key, "key_rc") && expected->number == -96 &&
		    actual->number == -ENODATA)
			return true;
		return expected->number == actual->number;
	case PPU_JSON_STRING:
		return !strcmp(expected->text, actual->text);
	case PPU_JSON_ARRAY:
		if (expected->count != actual->count)
			return false;
		for (size_t i = 0; i < expected->count; i++)
			if (!json_subset_equal_key(expected->items[i], actual->items[i], NULL))
				return false;
		return true;
	case PPU_JSON_OBJECT:
		for (size_t i = 0; i < expected->count; i++) {
			PpuJson *value = ppu_json_obj_get(actual, expected->keys[i]);

			if (!json_subset_equal_key(expected->items[i], value, expected->keys[i]))
				return false;
		}
		return true;
	}
	return false;
}

static PpuJson *json_dump(const PpuLabBlock *blocks, size_t count)
{
	PpuJson *array = ppu_json_new(PPU_JSON_ARRAY);

	for (size_t i = 0; i < count; i++)
		ppu_json_add(array, NULL, ppu_lab_json_block(&blocks[i]));
	return array;
}

static PpuJson *json_regs(const PpuLabRegSample *samples, size_t count)
{
	PpuJson *array = ppu_json_new(PPU_JSON_ARRAY);

	for (size_t i = 0; i < count; i++) {
		PpuJson *object = ppu_json_new(PPU_JSON_OBJECT);

		ppu_json_add(object, "sample", ppu_json_int_new(samples[i].sample));
		ppu_json_add(object, "stopped", ppu_json_int_new(samples[i].stopped));
		ppu_json_add(object, "imask", ppu_json_int_new(samples[i].imask));
		ppu_json_add(object, "bank", ppu_json_int_new(samples[i].bank));
		ppu_json_add(object, "pcs", ppu_lab_json_u32_array(samples[i].pcs, 8));
		ppu_json_add(array, NULL, object);
	}
	return array;
}

static PpuJson *json_peek(const int *offsets, const uint32_t *values, size_t count)
{
	PpuJson *array = ppu_json_new(PPU_JSON_ARRAY);

	for (size_t i = 0; i < count; i++) {
		PpuJson *pair = ppu_json_new(PPU_JSON_ARRAY);

		ppu_json_add(pair, NULL, ppu_json_int_new(offsets[i]));
		ppu_json_add(pair, NULL, ppu_json_int_new(values[i]));
		ppu_json_add(array, NULL, pair);
	}
	return array;
}

static PpuJson *json_release(const PpuLabRelease *release)
{
	PpuJson *object = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(object, "first_pc", ppu_json_int_new(release->first));
	ppu_json_add(object, "last_pc", ppu_json_int_new(release->last));
	ppu_json_add(object, "idle", ppu_json_int_new((int64_t)release->idle));
	return object;
}

static PpuJson *json_resume(const PpuLabResume *resume)
{
	PpuJson *object = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(object, "pc", ppu_json_int_new(resume->pc));
	ppu_json_add(object, "stopped_before", ppu_json_int_new(resume->stopped_before));
	ppu_json_add(object, "stopped_after", ppu_json_int_new(resume->stopped_after));
	ppu_json_add(object, "resumed", ppu_json_int_new(resume->resumed));
	ppu_json_add(object, "imask", ppu_json_int_new(resume->imask));
	return object;
}

static PpuJson *json_batch(const PpuLabBatch *batch)
{
	PpuJson *array = ppu_json_new(PPU_JSON_ARRAY);

	for (size_t i = 0; i < batch->count; i++) {
		PpuJson *object = ppu_json_new(PPU_JSON_OBJECT);

		ppu_json_add(object, "command", ppu_json_string_new(batch->items[i].command));
		ppu_json_add(object, "rc", ppu_json_int_new(batch->items[i].rc));
		ppu_json_add(object, "output", ppu_json_string_new(batch->items[i].output));
		ppu_json_add(array, NULL, object);
	}
	return array;
}

static bool run_case(const PpuJson *test, char *error, size_t error_size)
{
	const char *kind = ppu_json_string(ppu_json_obj_get(test, "kind"), "");
	PpuJson *args = ppu_json_obj_get(test, "args");
	bool expected_ok = ppu_json_bool(ppu_json_obj_get(test, "ok"), false);
	bool ok = false;
	PpuJson *actual = NULL;
	char *formatted = NULL;

	if (!strcmp(kind, "build_batch_script")) {
		PpuJson *commands = args->items[0];
		const char **command_list = ppu_calloc(commands->count, sizeof(char *));
		for (size_t i = 0; i < commands->count; i++)
			command_list[i] = commands->items[i]->text;
		const char *debugfs = args->count > 1 ? args->items[1]->text
						      : "/sys/kernel/debug/zx279133-ppu-lab";
		char *script = ppu_lab_build_batch_script(command_list, commands->count, debugfs,
							  error, error_size);
		ok = script != NULL;
		if (ok) {
			const char *expected =
				ppu_json_string(ppu_json_obj_get(test, "result"), "");

			ok = !strcmp(script, expected);
			free(script);
		}
		free(command_list);
		return ok == expected_ok;
	}

	if (!strcmp(kind, "parse_batch_output")) {
		PpuJson *commands = args->items[1];
		const char **command_list = ppu_calloc(commands->count, sizeof(char *));
		for (size_t i = 0; i < commands->count; i++)
			command_list[i] = commands->items[i]->text;
		PpuLabBatch batch;
		ok = ppu_lab_parse_batch(args->items[0]->text, command_list, commands->count,
					 &batch, error, error_size);
		if (ok)
			actual = json_batch(&batch);
		ppu_lab_batch_free(&batch);
		free(command_list);
	} else if (!strcmp(kind, "_parse_info_output")) {
		PpuLabInfo info;
		ok = ppu_lab_parse_info(args->items[0]->text, &info, error, error_size);
		if (ok) {
			actual = ppu_lab_json_info(&info);
			ppu_lab_info_free(&info);
		}
	} else if (!strcmp(kind, "_parse_release_output")) {
		PpuLabInfo info = {0};
		PpuJson *expected_info = args->items[1];
		PpuJson *region = ppu_json_obj_get(expected_info, "region");
		info.region[0] = (int)region->items[0]->number;
		info.region[1] = (int)region->items[1]->number;
		PpuLabRelease release;
		ok = ppu_lab_parse_release(args->items[0]->text, &info, &release, error,
					   error_size);
		if (ok)
			actual = json_release(&release);
	} else if (!strcmp(kind, "_parse_dump_output")) {
		PpuLabBlock *blocks = NULL;
		size_t count = 0;
		int pc = (int)args->items[1]->number;
		int wanted = (int)args->items[2]->number;
		ok = ppu_lab_parse_dump(args->items[0]->text, pc, wanted, &blocks, &count, error,
					error_size);
		if (ok)
			actual = json_dump(blocks, count);
		free(blocks);
	} else if (!strcmp(kind, "_parse_regs_output")) {
		PpuLabRegSample *samples = NULL;
		size_t count = 0;
		int wanted = (int)args->items[1]->number;
		ok = ppu_lab_parse_regs(args->items[0]->text, wanted, &samples, &count, error,
					error_size);
		if (ok)
			actual = json_regs(samples, count);
		free(samples);
	} else if (!strcmp(kind, "_parse_resume_output")) {
		PpuLabResume resume;
		int pc = (int)args->items[1]->number;
		ok = ppu_lab_parse_resume(args->items[0]->text, pc, &resume, error, error_size);
		if (ok)
			actual = json_resume(&resume);
	} else if (!strcmp(kind, "_parse_peek_output")) {
		int *offsets = NULL;
		uint32_t *values = NULL;
		size_t count = 0;
		int offset = (int)args->items[1]->number;
		int wanted = (int)args->items[2]->number;
		ok = ppu_lab_parse_peek(args->items[0]->text, offset, wanted, &offsets, &values,
					&count, error, error_size);
		if (ok)
			actual = json_peek(offsets, values, count);
		free(offsets);
		free(values);
	} else if (!strcmp(kind, "_parse_context_output")) {
		PpuLabContext context;
		int me = (int)args->items[1]->number;
		ok = ppu_lab_parse_context(args->items[0]->text, me, &context, error, error_size);
		if (ok)
			actual = ppu_lab_json_context(&context);
	} else if (!strcmp(kind, "_parse_run_output")) {
		PpuLabRun run;
		int hook = (int)args->items[1]->number;
		int entry = (int)args->items[2]->number;
		ok = ppu_lab_parse_run(args->items[0]->text, hook, entry, &run, error, error_size);
		if (ok) {
			actual = ppu_lab_json_run(&run);
			ppu_lab_run_free(&run);
		}
	} else if (!strcmp(kind, "_parse_trace_output")) {
		PpuLabTrace trace;
		int hook = (int)args->items[1]->number;
		int entry = (int)args->items[2]->number;
		int steps = (int)args->items[3]->number;
		ok = ppu_lab_parse_trace(args->items[0]->text, hook, entry, steps, &trace, error,
					 error_size);
		if (ok) {
			actual = ppu_lab_json_trace(&trace);
			formatted = ppu_lab_format_trace(&trace);
			ppu_lab_trace_free(&trace);
		}
	} else {
		fprintf(stderr, "unknown case kind %s\n", kind);
		return false;
	}

	if (ok != expected_ok)
		goto mismatch;
	if (!ok)
		return true;
	PpuJson *expected = ppu_json_obj_get(test, "result");
	if (!json_subset_equal_key(expected, actual, NULL))
		goto mismatch;
	if (formatted) {
		const char *expected_text =
			ppu_json_string(ppu_json_obj_get(test, "formatted"), "");

		if (strcmp(formatted, expected_text))
			goto mismatch;
	}
	ppu_json_free(actual);
	free(formatted);
	return true;
mismatch:
	fprintf(stderr, "SDK case mismatch: %s\n%s\n", kind, ok ? "result differs" : error);
	ppu_json_free(actual);
	free(formatted);
	return false;
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;
	size_t len;
	char *text = ppu_read_file(argv[1], &len);
	char error[PPU_ERROR_SIZE] = {0};
	PpuJson *cases = ppu_json_parse(text, error, sizeof(error));
	free(text);
	if (!cases || cases->type != PPU_JSON_ARRAY)
		return 2;
	size_t passed = 0;
	size_t failed = 0;
	for (size_t i = 0; i < cases->count; i++) {
		if (run_case(cases->items[i], error, sizeof(error)))
			passed++;
		else {
			fprintf(stderr, "case index %zu\n", i);
			failed++;
		}
	}
	printf("SDK differential: %zu passed, %zu failed, %zu total\n", passed, failed,
	       passed + failed);
	ppu_json_free(cases);
	return failed ? 1 : 0;
}
