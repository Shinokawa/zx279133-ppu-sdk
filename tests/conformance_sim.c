// SPDX-License-Identifier: MIT
// Replays every C conformance program through the instruction simulator.

#include "assembler.h"
#include "sim.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t test_field(uint32_t value, uint64_t lsb, uint64_t width)
{
	if (!width)
		return 0;
	uint32_t mask = width >= 32 ? UINT32_MAX : ((UINT32_C(1) << width) - 1);

	return (value >> lsb) & mask;
}

static bool test_program(PpuJson *program, PpuSimState *initial, const char *case_id, char *error,
			 size_t error_size)
{
	const char *source = ppu_json_string(ppu_json_obj_get(program, "source"), "");
	PpuAssembly assembly;

	if (!ppu_asm_assemble(source, 7616, NULL, false, false, false, false, &assembly, error,
			      error_size))
		return false;
	PpuSimProgram words = {0};

	for (size_t index = 0; index < assembly.count; index++) {
		words.pcs = ppu_realloc(words.pcs, (words.count + 1) * sizeof(*words.pcs));
		words.words = ppu_realloc(words.words, (words.count + 1) * sizeof(*words.words));
		words.pcs[words.count] = assembly.items[index].pc;
		words.words[words.count] = assembly.items[index].word;
		words.count++;
	}
	words.origin = 7616;
	ppu_asm_free(&assembly);
	PpuSimState state = *initial;
	PpuSimResult result;

	if (!ppu_sim_run(&words, &state, 8184, 100000, &result, error, error_size)) {
		ppu_sim_program_free(&words);
		return false;
	}
	ppu_sim_program_free(&words);
	bool ok = true;

	PpuJson *data = ppu_json_obj_get(program, "data");
	const char *role = ppu_json_string(ppu_json_obj_get(data, "role"), "");

	if (!strcmp(case_id, "zcam_lookup") && !strcmp(role, "lookup")) {
		if (strcmp(result.action, "unsupported") ||
		    !strstr(result.message, "zcam_lookup")) {
			snprintf(error, error_size, "zcam_lookup action=%s message=%.200s",
				 result.action, result.message);
			ok = false;
		}
		ppu_sim_result_free(&result);
		return ok;
	}
	const char *expected_action = !strcmp(case_id, "commit_eop") ? "commit" : "trap";

	if (strcmp(result.action, expected_action)) {
		snprintf(error, error_size, "action=%s, expected %s (%.200s)", result.action,
			 expected_action, result.message);
		ok = false;
	}
	PpuJson *trap_pc = ppu_json_obj_get(data, "trap_pc");

	if (ok && strcmp(case_id, "commit_eop") && trap_pc && trap_pc->type == PPU_JSON_NUMBER) {
		int actual =
			result.trace.count ? result.trace.steps[result.trace.count - 1].pc : -1;

		if (actual != (int)trap_pc->number) {
			snprintf(error, error_size, "terminal PC %d, expected %.0f", actual,
				 trap_pc->number);
			ok = false;
		}
	}
	PpuJson *fields = ppu_json_obj_get(data, "expected_fields");

	if (ok && fields && fields->type == PPU_JSON_OBJECT) {
		for (size_t index = 0; index < fields->count; index++) {
			const char *name = fields->keys[index];
			PpuJson *spec = fields->items[index];
			uint64_t expected = (uint64_t)ppu_json_number(spec->items[2], -1);
			uint64_t lsb = (uint64_t)ppu_json_number(spec->items[0], -1);
			uint64_t width = (uint64_t)ppu_json_number(spec->items[1], -1);
			unsigned long reg = strtoul(name + 1, NULL, 10);
			uint32_t actual =
				reg < 64 ? test_field(result.state.context[64 + reg], lsb, width)
					 : UINT32_MAX;

			if (actual != expected) {
				snprintf(error, error_size,
					 "%s field=%" PRIu64 ":%" PRIu64
					 " actual=0x%08x expected=0x%" PRIx64,
					 name, width, lsb, actual, expected);
				ok = false;
				break;
			}
		}
	}
	ppu_sim_result_free(&result);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc != 3)
		return 2;
	size_t length = 0;
	char *text = ppu_read_file(argv[1], &length);

	if (!text)
		return 2;
	PpuJson *cases = ppu_json_parse(text, NULL, 0);

	free(text);
	if (!cases || cases->type != PPU_JSON_ARRAY)
		return 2;
	PpuSimState initial;
	char error[PPU_ERROR_SIZE] = {0};

	if (!ppu_sim_load_context(argv[2], &initial, error, sizeof(error))) {
		fprintf(stderr, "context: %s\n", error);
		ppu_json_free(cases);
		return 2;
	}
	initial.context[64 + 6] = 18U << 16;
	size_t passed = 0;
	size_t failed = 0;
	size_t total = 0;

	for (size_t index = 0; index < cases->count; index++) {
		PpuJson *entry = cases->items[index];
		const char *case_id = ppu_json_string(ppu_json_obj_get(entry, "case_id"), "");
		PpuJson *programs = ppu_json_obj_get(entry, "programs");

		for (size_t program_index = 0; program_index < programs->count; program_index++) {
			total++;
			if (test_program(programs->items[program_index], &initial, case_id, error,
					 sizeof(error))) {
				passed++;
			} else {
				failed++;
				fprintf(stderr, "FAIL %s[%zu]: %s\n", case_id, program_index,
					error);
			}
		}
	}
	printf("conformance simulation: %zu passed, %zu failed, %zu total\n", passed, failed,
	       total);
	ppu_json_free(cases);
	return failed ? 1 : 0;
}
