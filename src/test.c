// SPDX-License-Identifier: MIT
// Plain-text program tests for the PPU simulator and compiler diagnostics.

#define _POSIX_C_SOURCE 200809L
#include "test.h"
#include "sim.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	char *name;
	char *value;
} TestPair;

typedef struct {
	char *program;
	char *pool;
	char *context;
	char *packet;
	char *error;
	int hook;
	TestPair *metadata;
	size_t metadata_count;
	TestPair *registers;
	size_t register_count;
	TestPair *expectations;
	size_t expectation_count;
} TestCase;

static char *test_trim(char *text)
{
	while (isspace((unsigned char)*text))
		text++;
	size_t length = strlen(text);

	while (length && isspace((unsigned char)text[length - 1]))
		text[--length] = 0;
	return text;
}

static void test_case_free(TestCase *test)
{
	free(test->program);
	free(test->pool);
	free(test->context);
	free(test->packet);
	free(test->error);
	for (size_t index = 0; index < test->metadata_count; index++) {
		free(test->metadata[index].name);
		free(test->metadata[index].value);
	}
	for (size_t index = 0; index < test->register_count; index++) {
		free(test->registers[index].name);
		free(test->registers[index].value);
	}
	for (size_t index = 0; index < test->expectation_count; index++) {
		free(test->expectations[index].name);
		free(test->expectations[index].value);
	}
	free(test->metadata);
	free(test->registers);
	free(test->expectations);
	memset(test, 0, sizeof(*test));
}

static bool test_add_pair(TestPair **pairs, size_t *count, const char *name, const char *value)
{
	*pairs = ppu_realloc(*pairs, (*count + 1) * sizeof(**pairs));
	(*pairs)[*count].name = ppu_strdup(name);
	(*pairs)[*count].value = ppu_strdup(value);
	(*count)++;
	return true;
}

static bool test_parse_u64(const char *text, uint64_t *value)
{
	char *end = NULL;

	errno = 0;
	unsigned long long parsed = strtoull(text, &end, 0);

	if (errno || end == text || *end)
		return false;
	*value = (uint64_t)parsed;
	return true;
}

static bool test_parse_file(const char *path, TestCase *test, char *error, size_t error_size)
{
	size_t length = 0;
	char *text = ppu_read_file(path, &length);

	if (!text) {
		snprintf(error, error_size, "%s", strerror(errno));
		return false;
	}
	test->hook = -1;
	char *save = NULL;
	size_t line_number = 0;
	bool ok = true;

	for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		line_number++;
		char *comment = strchr(line, '#');

		if (comment)
			*comment = 0;
		line = test_trim(line);
		if (!*line)
			continue;
		char *space = strpbrk(line, " \t");

		if (!space) {
			snprintf(error, error_size, "line %zu: expected directive and value",
				 line_number);
			ok = false;
			break;
		}
		*space++ = 0;
		char *value = test_trim(space);

		if (!strcmp(line, ".program")) {
			free(test->program);
			test->program = ppu_strdup(value);
		} else if (!strcmp(line, ".pool")) {
			free(test->pool);
			test->pool = ppu_strdup(value);
		} else if (!strcmp(line, ".context")) {
			free(test->context);
			test->context = ppu_strdup(value);
		} else if (!strcmp(line, ".packet")) {
			free(test->packet);
			test->packet = ppu_strdup(value);
		} else if (!strcmp(line, ".hook")) {
			uint64_t hook = 0;

			if (!test_parse_u64(value, &hook) || hook >= 16384) {
				snprintf(error, error_size, "line %zu: invalid hook", line_number);
				ok = false;
				break;
			}
			test->hook = (int)hook;
		} else if (!strcmp(line, ".metadata")) {
			char *separator = strpbrk(value, " \t");

			if (!separator) {
				snprintf(error, error_size,
					 "line %zu: .metadata needs offset and value", line_number);
				ok = false;
				break;
			}
			*separator++ = 0;
			test_add_pair(&test->metadata, &test->metadata_count, value,
				      test_trim(separator));
		} else if (!strcmp(line, ".register")) {
			char *separator = strpbrk(value, " \t=");

			if (!separator) {
				snprintf(error, error_size,
					 "line %zu: .register needs name and value", line_number);
				ok = false;
				break;
			}
			*separator++ = 0;
			test_add_pair(&test->registers, &test->register_count, value,
				      test_trim(separator));
		} else if (!strcmp(line, ".expect")) {
			test_add_pair(&test->expectations, &test->expectation_count, "value",
				      value);
		} else {
			snprintf(error, error_size, "line %zu: unknown directive '%s'", line_number,
				 line);
			ok = false;
			break;
		}
	}
	free(text);
	if (ok && !test->program) {
		snprintf(error, error_size, "missing .program directive");
		ok = false;
	}
	if (ok && test->context && test->packet) {
		snprintf(error, error_size, ".context and .packet are mutually exclusive");
		ok = false;
	}
	return ok;
}

static bool test_expectation(const TestCase *test, const char *name, const char **value)
{
	for (size_t index = 0; index < test->expectation_count; index++) {
		char separator[64];

		snprintf(separator, sizeof(separator), "%s=", name);
		if (!strncmp(test->expectations[index].value, separator, strlen(separator))) {
			*value = test->expectations[index].value + strlen(separator);
			return true;
		}
	}
	return false;
}

static bool test_run(const char *path, char *error, size_t error_size)
{
	TestCase test = {0};

	if (!test_parse_file(path, &test, error, error_size)) {
		test_case_free(&test);
		return false;
	}
	PpuRegion region;

	if (!ppu_asm_load_abi(NULL, &region, error, error_size)) {
		test_case_free(&test);
		return false;
	}
	PpuSimProgram program;
	bool loaded = ppu_sim_load_program(test.program, test.pool, false, region.first, &program,
					   error, error_size);
	const char *expected_error = NULL;
	bool expect_error = test_expectation(&test, "error", &expected_error);

	if (!loaded) {
		bool ok = expect_error && strstr(error, expected_error);

		test_case_free(&test);
		return ok;
	}
	if (expect_error) {
		snprintf(error, error_size, "program compiled successfully; expected error '%s'",
			 expected_error);
		ppu_sim_program_free(&program);
		test_case_free(&test);
		return false;
	}
	PpuSimState state;

	ppu_sim_state_init(&state);
	if (test.context && !ppu_sim_load_context(test.context, &state, error, error_size)) {
		ppu_sim_program_free(&program);
		test_case_free(&test);
		return false;
	}
	if (test.packet && !ppu_sim_set_packet_hex(&state, test.packet, error, error_size)) {
		ppu_sim_program_free(&program);
		test_case_free(&test);
		return false;
	}
	state.hook = test.hook;
	for (size_t index = 0; index < test.register_count; index++) {
		uint64_t reg = 0;
		uint64_t value = 0;

		if (strlen(test.registers[index].name) < 2 ||
		    test.registers[index].name[0] != 'r' ||
		    !test_parse_u64(test.registers[index].name + 1, &reg) || reg >= 64 ||
		    !test_parse_u64(test.registers[index].value, &value) || value > UINT32_MAX) {
			snprintf(error, error_size, "invalid register initializer %zu", index);
			ppu_sim_program_free(&program);
			test_case_free(&test);
			return false;
		}
		state.context[64 + reg] = (uint32_t)value;
	}
	for (size_t index = 0; index < test.metadata_count; index++) {
		uint64_t offset = 0;
		uint64_t value = 0;

		if (!test_parse_u64(test.metadata[index].name, &offset) ||
		    !test_parse_u64(test.metadata[index].value, &value) ||
		    offset + 4 > PPU_SIM_METADATA_SIZE || value > UINT32_MAX) {
			snprintf(error, error_size, "invalid metadata initializer %zu", index);
			ppu_sim_program_free(&program);
			test_case_free(&test);
			return false;
		}
		for (size_t byte = 0; byte < 4; byte++) {
			size_t position = (size_t)offset + byte;

			state.metadata[position] = (unsigned char)(value >> (8 * (3 - byte)));
			state.metadata_known[position] = true;
		}
	}
	PpuSimResult result;

	if (!ppu_sim_run(&program, &state, region.last - 7, 100000, &result, error,
			 sizeof(error))) {
		ppu_sim_program_free(&program);
		test_case_free(&test);
		return false;
	}
	ppu_sim_program_free(&program);
	bool ok = true;
	const char *value = NULL;

	if (test_expectation(&test, "action", &value) && strcmp(value, result.action)) {
		snprintf(error, error_size, "action '%s', expected '%s'", result.action, value);
		ok = false;
	}
	if (ok && test_expectation(&test, "steps", &value)) {
		uint64_t expected = 0;

		if (!test_parse_u64(value, &expected) || expected != result.steps) {
			snprintf(error, error_size, "steps %zu, expected %s", result.steps, value);
			ok = false;
		}
	}
	for (size_t index = 0; ok && index < test.expectation_count; index++) {
		const char *expect = test.expectations[index].value;
		uint64_t expected = 0;

		if (!strncmp(expect, "r", 1) && strchr(expect, '=')) {
			char *end = NULL;
			unsigned long reg = strtoul(expect + 1, &end, 10);

			if (*end != '=' || reg >= 64 || !test_parse_u64(end + 1, &expected)) {
				snprintf(error, error_size, "invalid register expectation '%s'",
					 expect);
				ok = false;
				break;
			}
			uint32_t actual = result.state.context[64 + reg];

			if (actual != expected) {
				snprintf(error, error_size, "r%lu 0x%08x, expected 0x%08" PRIx64,
					 reg, actual, expected);
				ok = false;
			}
		} else if (!strncmp(expect, "packet[", 7)) {
			char *end = NULL;
			unsigned long position = strtoul(expect + 7, &end, 10);

			if (*end != ']' || end[1] != '=' || !test_parse_u64(end + 2, &expected) ||
			    position >= result.state.packet_len || expected > 255) {
				snprintf(error, error_size, "invalid packet expectation '%s'",
					 expect);
				ok = false;
				break;
			}
			if (result.state.packet[position] != expected) {
				snprintf(error, error_size,
					 "packet[%lu] 0x%02x, expected 0x%02" PRIx64, position,
					 result.state.packet[position], expected);
				ok = false;
			}
		} else if (!strncmp(expect, "metadata[", 9)) {
			char *end = NULL;
			unsigned long offset = strtoul(expect + 9, &end, 10);

			if (*end != ']' || end[1] != '=' || !test_parse_u64(end + 2, &expected) ||
			    offset + 4 > PPU_SIM_METADATA_SIZE) {
				snprintf(error, error_size, "invalid metadata expectation '%s'",
					 expect);
				ok = false;
				break;
			}
			uint32_t actual = 0;
			bool known = true;

			for (size_t byte = 0; byte < 4; byte++)
				known &= result.state.metadata_known[offset + byte];
			for (size_t byte = 0; byte < 4; byte++)
				actual = (actual << 8) | result.state.metadata[offset + byte];
			if (!known || actual != expected) {
				snprintf(error, error_size,
					 "metadata[%lu] 0x%08x, expected 0x%08" PRIx64, offset,
					 actual, expected);
				ok = false;
			}
		}
	}
	ppu_sim_result_free(&result);
	test_case_free(&test);
	return ok;
}

int ppu_test_cli(int argc, char **argv)
{
	if (!argc) {
		fprintf(stderr, "usage: ppu test FILE...\n");
		return 2;
	}
	size_t passed = 0;
	size_t failed = 0;

	for (int index = 0; index < argc; index++) {
		char error[PPU_ERROR_SIZE] = {0};

		if (test_run(argv[index], error, sizeof(error))) {
			passed++;
			printf("PASS %s\n", argv[index]);
		} else {
			failed++;
			printf("FAIL %s: %s\n", argv[index], error);
		}
	}
	printf("program tests: %zu passed, %zu failed, %zu total\n", passed, failed,
	       passed + failed);
	return failed ? 1 : 0;
}
