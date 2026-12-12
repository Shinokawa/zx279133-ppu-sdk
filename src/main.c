// SPDX-License-Identifier: MIT
// Top-level ppu subcommand dispatch and assembler CLI.

#define _POSIX_C_SOURCE 200809L
#include "assembler.h"
#include "compiler.h"
#include "liveness.h"
#include "pack.h"
#include "sim.h"
#include "test.h"
#include "trace_view.h"
#include "sdk.h"
#include "conformance.h"
#include "board.h"
#include "ppu.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void ppu_usage(void)
{
	fprintf(stderr,
		"usage: ppu <as|dis|cc|sim|test|liveness|pack|lab|trace-view|conformance|board> "
		"...\n");
}

static int ppu_cli_error(const char *message)
{
	fprintf(stderr, "error: %s\n", message);
	return 2;
}

static bool ppu_parse_origin(const char *text, uint64_t *origin)
{
	char *end = NULL;

	errno = 0;
	long long value = strtoll(text, &end, 0);

	if (errno || end == text || *end)
		return false;
	*origin = (uint64_t)value;
	return true;
}

static int ppu_write_assembly_files(const char *prefix, const PpuAssembly *assembly,
				    const uint64_t *words, const char *source)
{
	static const struct {
		const char *extension;
		bool text;
	} outputs[] = {
		{.extension = ".lst", .text = true},
		{.extension = ".json", .text = true},
		{.extension = ".bin", .text = false},
	};

	for (size_t index = 0; index < sizeof(outputs) / sizeof(outputs[0]); index++) {
		char *path = ppu_replace_extension(prefix, outputs[index].extension);
		int status = 0;

		if (outputs[index].text) {
			char *text = !strcmp(outputs[index].extension, ".lst")
					     ? ppu_asm_format_listing(assembly)
					     : ppu_asm_format_json(assembly);

			status = ppu_write_file(path, text, strlen(text));
			free(text);
		} else {
			PpuBuffer binary = ppu_asm_pack_words(words, assembly->count);

			status = ppu_write_file(path, binary.data, binary.len);
			ppu_buf_free(&binary);
		}
		if (status) {
			fprintf(stderr, "error: %s\n", strerror(errno));
			free(path);
			return 2;
		}
		free(path);
	}
	if (source) {
		char *path = ppu_replace_extension(prefix, ".asm");

		if (ppu_write_file(path, source, strlen(source))) {
			fprintf(stderr, "error: %s\n", strerror(errno));
			free(path);
			return 2;
		}
		free(path);
	}
	return 0;
}

static int ppu_print_assembly(const char *format, const PpuAssembly *assembly,
			      const uint64_t *words, const char *source)
{
	if (!strcmp(format, "listing")) {
		char *listing = ppu_asm_format_listing(assembly);

		fputs(listing, stdout);
		free(listing);
		return 0;
	}
	if (!strcmp(format, "json")) {
		char *json = ppu_asm_format_json(assembly);

		fputs(json, stdout);
		free(json);
		return 0;
	}
	if (!strcmp(format, "bin")) {
		PpuBuffer binary = ppu_asm_pack_words(words, assembly->count);

		fwrite(binary.data, 1, binary.len, stdout);
		ppu_buf_free(&binary);
		return ferror(stdout) ? 2 : 0;
	}
	if (!strcmp(format, "asm") && source) {
		fputs(source, stdout);
		return ferror(stdout) ? 2 : 0;
	}
	return 2;
}

static int ppu_cli_assemble(int argc, char **argv)
{
	const char *source_path = NULL;
	const char *prefix = NULL;
	const char *format = "listing";
	const char *abi_path = NULL;
	uint64_t origin = 0;
	bool have_origin = false;
	bool check_hazards = true;
	bool strict_store_guard = false;
	bool forward_only = false;
	bool check_control_flow = true;

	for (int index = 0; index < argc; index++) {
		const char *option = argv[index];

		if (!strcmp(option, "--origin")) {
			if (++index >= argc)
				return ppu_cli_error("--origin requires a value");
			if (!ppu_parse_origin(argv[index], &origin))
				return ppu_cli_error("invalid origin");
			have_origin = true;
		} else if (!strcmp(option, "--abi")) {
			if (++index >= argc)
				return ppu_cli_error("--abi requires a path");
			abi_path = argv[index];
		} else if (!strcmp(option, "--no-hazard-check")) {
			check_hazards = false;
		} else if (!strcmp(option, "--strict-store-guard")) {
			strict_store_guard = true;
		} else if (!strcmp(option, "--forward-only")) {
			forward_only = true;
		} else if (!strcmp(option, "--allow-backward")) {
			forward_only = false;
		} else if (!strcmp(option, "--no-control-flow-check")) {
			check_control_flow = false;
		} else if (!strcmp(option, "--out-prefix")) {
			if (++index >= argc)
				return ppu_cli_error("--out-prefix requires a path");
			prefix = argv[index];
		} else if (!strcmp(option, "--format")) {
			if (++index >= argc)
				return ppu_cli_error("--format requires a value");
			format = argv[index];
		} else if (option[0] != '-') {
			source_path = option;
		} else {
			fprintf(stderr, "error: unknown option %s\n", option);
			return 2;
		}
	}
	if (!source_path)
		return ppu_cli_error("source required");
	char error[PPU_ERROR_SIZE] = {0};
	PpuRegion region;

	if (!have_origin) {
		if (!ppu_asm_load_abi(abi_path, &region, error, sizeof(error)))
			return ppu_cli_error(error);
		origin = region.first;
	}
	size_t source_length = 0;
	char *source = ppu_read_file(source_path, &source_length);

	if (!source)
		return ppu_cli_error(strerror(errno));
	PpuAssembly assembly;

	if (!ppu_asm_assemble(source, origin, abi_path, check_hazards, strict_store_guard,
			      forward_only, check_control_flow, &assembly, error, sizeof(error))) {
		free(source);
		return ppu_cli_error(error);
	}
	free(source);
	uint64_t *words = ppu_malloc(assembly.count * sizeof(*words));

	for (size_t index = 0; index < assembly.count; index++)
		words[index] = assembly.items[index].word;
	if (prefix) {
		int status = ppu_write_assembly_files(prefix, &assembly, words, NULL);

		if (status)
			return status;
	}
	int status = ppu_print_assembly(format, &assembly, words, NULL);

	free(words);
	ppu_asm_free(&assembly);
	return status;
}

static int ppu_load_raw_words(const char *path, PpuWords *words)
{
	size_t length = 0;
	unsigned char *data = (unsigned char *)ppu_read_file(path, &length);

	if (!data)
		return -1;
	if (length % 8) {
		free(data);
		errno = EINVAL;
		return -1;
	}
	words->count = length / 8;
	words->items = ppu_malloc(words->count * sizeof(*words->items));
	for (size_t index = 0; index < words->count; index++) {
		const unsigned char *bytes = data + index * 8;

		words->items[index] = ((uint64_t)bytes[0] << 56) | ((uint64_t)bytes[1] << 48) |
				      ((uint64_t)bytes[2] << 40) | ((uint64_t)bytes[3] << 32) |
				      ((uint64_t)bytes[4] << 24) | ((uint64_t)bytes[5] << 16) |
				      ((uint64_t)bytes[6] << 8) | bytes[7];
	}
	free(data);
	return 0;
}

/* True for disassembly lines that hold an instruction (not a label or directive). */
static bool is_instruction_line(const char *line, size_t length)
{
	while (length && (*line == ' ' || *line == '\t')) {
		line++;
		length--;
	}
	while (length && (line[length - 1] == ' ' || line[length - 1] == '\t'))
		length--;
	if (!length || *line == ';' || *line == '#' || line[length - 1] == ':')
		return false;
	return !(length >= 4 && !strncmp(line, ".org", 4)) &&
	       !(length >= 7 && !strncmp(line, ".region", 7)) &&
	       !(length >= 14 && !strncmp(line, ".extern_target", 14));
}

/* Lines worth a reference explanation: raw words, partial families and calls. */
static bool wants_explanation(const char *line, size_t length)
{
	char copy[512];

	snprintf(copy, sizeof(copy), "%.*s", (int)(length < 511 ? length : 511), line);
	return !strncmp(copy, ".word", 5) || !strncmp(copy, "call ", 5) ||
	       strstr(copy, "(partial)") != NULL;
}

/*
 * Append "| ref: ..." explanations (cnjn/zx279133_npu layouts, unverified here) to the
 * disassembly text.  Returns NULL when the text and the assembly do not line up.
 */
static char *explain_source(const char *source, const PpuAssembly *assembly)
{
	PpuBuffer out;
	size_t item = 0;
	const char *line = source;

	ppu_buf_init(&out);
	while (*line) {
		const char *end = strchr(line, '\n');
		size_t length = end ? (size_t)(end - line) : strlen(line);

		ppu_buf_append(&out, line, length);
		if (is_instruction_line(line, length)) {
			if (item >= assembly->count) {
				ppu_buf_free(&out);
				return NULL;
			}
			const PpuInsn *insn = &assembly->items[item++];
			char text[256];

			if (wants_explanation(line, length) &&
			    ppu_isa_explain(insn->word, insn->pc, text, sizeof(text)))
				ppu_buf_printf(&out, "%s ref: %s",
					       memchr(line, ';', length) ? " |" : " ;", text);
		}
		ppu_buf_putc(&out, '\n');
		if (!end)
			break;
		line = end + 1;
	}
	if (item != assembly->count) {
		ppu_buf_free(&out);
		return NULL;
	}
	return ppu_buf_take(&out);
}

static int ppu_cli_disassemble(int argc, char **argv)
{
	const char *file_path = NULL;
	const char *prefix = NULL;
	const char *format = "asm";
	const char *abi_path = NULL;
	bool container = false;
	bool explain = false;
	uint64_t origin = 0;
	uint64_t start = 0;
	bool have_count = false;
	int64_t count = 0;

	for (int index = 0; index < argc; index++) {
		const char *option = argv[index];

		if (!strcmp(option, "--container")) {
			container = true;
		} else if (!strcmp(option, "--explain")) {
			explain = true;
		} else if (!strcmp(option, "--origin")) {
			if (++index >= argc)
				return ppu_cli_error("--origin requires a value");
			if (!ppu_parse_origin(argv[index], &origin))
				return ppu_cli_error("invalid origin");
		} else if (!strcmp(option, "--start")) {
			if (++index >= argc)
				return ppu_cli_error("--start requires a value");
			start = (uint64_t)strtoull(argv[index], NULL, 0);
		} else if (!strcmp(option, "--count")) {
			if (++index >= argc)
				return ppu_cli_error("--count requires a value");
			count = (int64_t)strtoll(argv[index], NULL, 0);
			have_count = true;
		} else if (!strcmp(option, "--abi")) {
			if (++index >= argc)
				return ppu_cli_error("--abi requires a path");
			abi_path = argv[index];
		} else if (!strcmp(option, "--out-prefix")) {
			if (++index >= argc)
				return ppu_cli_error("--out-prefix requires a path");
			prefix = argv[index];
		} else if (!strcmp(option, "--format")) {
			if (++index >= argc)
				return ppu_cli_error("--format requires a value");
			format = argv[index];
		} else if (option[0] != '-') {
			file_path = option;
		} else {
			return ppu_cli_error("unknown option");
		}
	}
	if (!file_path)
		return ppu_cli_error("input file required");
	PpuWords words = {0};
	char error[PPU_ERROR_SIZE] = {0};

	if (container) {
		size_t length = 0;
		unsigned char *data = (unsigned char *)ppu_read_file(file_path, &length);

		if (!data)
			return ppu_cli_error(strerror(errno));
		bool parsed = ppu_asm_parse_container(data, length, &words, error, sizeof(error));

		free(data);
		if (!parsed)
			return ppu_cli_error(error);
	} else if (ppu_load_raw_words(file_path, &words)) {
		return ppu_cli_error(errno == EINVAL
					     ? "raw binary size must be a multiple of eight bytes"
					     : strerror(errno));
	}
	if (start >= words.count) {
		fprintf(stderr, "error: start %" PRIu64 " outside 0..%zu\n", start,
			words.count - 1);
		ppu_words_free(&words);
		return 2;
	}
	size_t end = have_count ? (size_t)(start + (uint64_t)count) : words.count;

	if (count < 0 || end < start || end > words.count) {
		fprintf(stderr, "error: count selects outside 0..%zu\n", words.count - 1);
		ppu_words_free(&words);
		return 2;
	}
	char *source = ppu_asm_disassemble_words(words.items + start, end - start, origin + start,
						 abi_path, error, sizeof(error));

	if (!source) {
		ppu_words_free(&words);
		return ppu_cli_error(error);
	}
	PpuAssembly assembly;

	if (!ppu_asm_assemble(source, origin + start, abi_path, false, false, false, false,
			      &assembly, error, sizeof(error))) {
		free(source);
		ppu_words_free(&words);
		return ppu_cli_error(error);
	}
	uint64_t *encoded = ppu_malloc(assembly.count * sizeof(*encoded));

	for (size_t index = 0; index < assembly.count; index++)
		encoded[index] = assembly.items[index].word;
	if (prefix) {
		int status = ppu_write_assembly_files(prefix, &assembly, encoded, source);

		if (status)
			return status;
	}
	if (explain) {
		char *annotated = strcmp(format, "asm") ? NULL : explain_source(source, &assembly);

		if (!annotated) {
			free(encoded);
			free(source);
			ppu_asm_free(&assembly);
			ppu_words_free(&words);
			return ppu_cli_error("--explain needs --format asm");
		}
		free(source);
		source = annotated;
	}
	int status = ppu_print_assembly(format, &assembly, encoded, source);

	free(encoded);
	free(source);
	ppu_asm_free(&assembly);
	ppu_words_free(&words);
	return status;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		ppu_usage();
		return 2;
	}
	if (!strcmp(argv[1], "board"))
		return ppu_board_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "conformance"))
		return ppu_conformance_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "lab"))
		return ppu_lab_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "trace-view"))
		return ppu_trace_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "pack"))
		return ppu_pack_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "sim"))
		return ppu_sim_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "test"))
		return ppu_test_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "liveness"))
		return ppu_liveness_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "cc"))
		return ppu_cc_cli(argc - 2, argv + 2);
	if (!strcmp(argv[1], "as") || !strcmp(argv[1], "assemble"))
		return ppu_cli_assemble(argc - 2, argv + 2);
	if (!strcmp(argv[1], "dis") || !strcmp(argv[1], "disassemble"))
		return ppu_cli_disassemble(argc - 2, argv + 2);
	ppu_usage();
	return 2;
}
