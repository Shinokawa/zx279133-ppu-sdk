// SPDX-License-Identifier: MIT
// Differential driver for captured PPUC reference cases.

#define _POSIX_C_SOURCE 200809L
#include "compiler.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *unsafe_string(PpuJson *j)
{
	if (!j || j->type == PPU_JSON_NULL)
		return NULL;
	PpuBuffer b;
	ppu_buf_init(&b);
	for (size_t i = 0; i < j->count; i++)
		ppu_buf_printf(&b, "%sr%" PRIu64, i ? ", " : "", (uint64_t)j->items[i]->number);
	return ppu_buf_take(&b);
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;
	size_t len;
	char *text = ppu_read_file(argv[1], &len);
	if (!text)
		return 2;
	char err[PPU_ERROR_SIZE] = {0};
	PpuJson *cases = ppu_json_parse(text, err, sizeof(err));
	free(text);
	if (!cases || cases->type != PPU_JSON_ARRAY) {
		fprintf(stderr, "bad cases: %s\n", err);
		return 2;
	}
	size_t pass = 0;
	size_t fail = 0;
	for (size_t i = 0; i < cases->count; i++) {
		PpuJson *c = cases->items[i];
		const char *source = ppu_json_string(ppu_json_obj_get(c, "source"), "");
		const char *name = ppu_json_string(ppu_json_obj_get(c, "name"), "<ppuc>");
		bool expected = ppu_json_bool(ppu_json_obj_get(c, "ok"), false);
		char *unsafe = unsafe_string(ppu_json_obj_get(c, "unsafe"));
		PpuJson *report = ppu_json_obj_get(c, "report");
		char report_path[128] = {0};
		if (report) {
			snprintf(report_path, sizeof(report_path), "/tmp/ppuc-report-%ld.json",
				 (long)getpid());
			char *s = ppu_json_pretty(report);
			if (ppu_write_file(report_path, s, strlen(s)))
				return 2;
			free(s);
		}
		PpuCompileResult r;
		char goterr[PPU_ERROR_SIZE] = {0};
		bool got = ppu_cc_compile(source, name, report_path[0] ? report_path : NULL, unsafe,
					  &r, goterr, sizeof(goterr));
		bool ok = got == expected;
		if (got && expected)
			ok = !strcmp(r.asm_text, ppu_json_string(ppu_json_obj_get(c, "asm"), ""));
		if (!got && expected)
			ok = !strcmp(goterr, ppu_json_string(ppu_json_obj_get(c, "error"), ""));
		if (ok)
			pass++;
		else {
			fail++;
			fprintf(stderr, "case %zu mismatch expected=%d got=%d\n source:\n%s\n", i,
				expected, got, source);
			if (!got)
				fprintf(stderr, "C error: %s\nPython error: %s\n", goterr,
					ppu_json_string(ppu_json_obj_get(c, "error"), ""));
			else
				fprintf(stderr, "C asm:\n%s\nPython asm:\n%s\n", r.asm_text,
					ppu_json_string(ppu_json_obj_get(c, "asm"), ""));
		}
		if (got)
			ppu_cc_result_free(&r);
		free(unsafe);
		if (report_path[0])
			unlink(report_path);
	}
	printf("ppuc differential: %zu passed, %zu failed, %zu total\n", pass, fail, pass + fail);
	ppu_json_free(cases);
	return fail ? 1 : 0;
}
