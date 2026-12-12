// SPDX-License-Identifier: MIT
// Persistent user-slot source loading, packing, and validation.

#define _POSIX_C_SOURCE 200809L
#include "pack.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void be32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void be16(unsigned char *p, uint16_t v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static uint32_t rd32(const unsigned char *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t rd16(const unsigned char *p)
{
	return (uint16_t)(((unsigned)p[0] << 8) | p[1]);
}

static bool fail(char *e, size_t n, const char *s)
{
	if (e && n)
		snprintf(e, n, "%s", s);
	return false;
}

void ppu_pack_program_free(PpuUserProgram *p)
{
	free(p->words);
	memset(p, 0, sizeof(*p));
}

bool ppu_pack_mapping(const uint64_t *pcs, const uint64_t *words, size_t count, uint32_t hook,
		      int64_t entry, uint32_t crc, bool allow_trap, PpuBuffer *out, char *err,
		      size_t es)
{
	if (hook != 10 && hook != 561 && hook != 935)
		return fail(err, es, "hook is not allowed; choose 10, 561, or 935");
	if (!count)
		return fail(err, es, "source program is empty");
	uint64_t *ordered = ppu_malloc(count * sizeof(uint64_t));
	memcpy(ordered, pcs, count * sizeof(uint64_t));
	for (size_t i = 0; i < count; i++)
		for (size_t j = i + 1; j < count; j++)
			if (ordered[j] < ordered[i]) {
				uint64_t t = ordered[i];
				ordered[i] = ordered[j];
				ordered[j] = t;
			}
	uint64_t first = ordered[0];
	for (size_t i = 0; i < count; i++)
		if (ordered[i] != first + i) {
			free(ordered);
			return fail(err, es, "program PCs must be contiguous");
		}
	PpuRegion r;
	if (!ppu_asm_load_abi(NULL, &r, err, es)) {
		free(ordered);
		return false;
	}
	uint64_t tramp = r.last - 7;
	if (first < r.first || first + count > tramp) {
		free(ordered);
		char b[128];
		snprintf(b, sizeof(b), "program must fit in %" PRIu64 "..%" PRIu64, r.first,
			 tramp - 1);
		return fail(err, es, b);
	}
	if (entry < 0)
		entry = (int64_t)first;
	if ((uint64_t)entry < first || (uint64_t)entry >= first + count) {
		free(ordered);
		return fail(err, es, "entry PC must be inside the program");
	}
	uint64_t *vals = ppu_malloc(count * sizeof(uint64_t));
	for (size_t i = 0; i < count; i++)
		for (size_t j = 0; j < count; j++)
			if (pcs[j] == ordered[i]) {
				vals[i] = words[j];
				break;
			}
	for (size_t i = 0; i < count; i++) {
		if (vals[i] >= PPU_WORD_LIMIT) {
			uint64_t pc = ordered[i];
			free(vals);
			free(ordered);
			char b[128];
			snprintf(b, sizeof(b), "word at PC %" PRIu64 " exceeds 59 bits", pc);
			return fail(err, es, b);
		}
		if (vals[i] == PPU_TRAP_WORD && !allow_trap) {
			free(vals);
			free(ordered);
			return fail(err, es, "trap is not allowed in a deployed user program");
		}
	}
	free(ordered);
	unsigned char h[24] = {0};
	memcpy(h, "ZXPPUUS1", 8);
	be32(h + 8, 1);
	be32(h + 12, crc);
	be16(h + 16, (uint16_t)hook);
	be16(h + 18, (uint16_t)entry);
	be16(h + 20, (uint16_t)first);
	be16(h + 22, (uint16_t)count);
	ppu_buf_init(out);
	ppu_buf_append(out, h, 24);
	for (size_t i = 0; i < count; i++) {
		unsigned char w[8];
		for (int j = 0; j < 8; j++)
			w[j] = (unsigned char)(vals[i] >> (56 - 8 * j));
		ppu_buf_append(out, w, 8);
	}
	free(vals);
	uint32_t sum = ppu_crc32(0, (unsigned char *)out->data, out->len);
	unsigned char b[4];
	be32(b, sum);
	ppu_buf_append(out, b, 4);
	return true;
}

bool ppu_pack_parse(const unsigned char *d, size_t len, uint32_t expected_crc, bool allow_trap,
		    PpuUserProgram *out, char *err, size_t es)
{
	memset(out, 0, sizeof(*out));
	if (len < 28)
		return fail(err, es, "file too short");
	if (memcmp(d, "ZXPPUUS1", 8))
		return fail(err, es, "bad magic");
	if (rd32(d + 8) != 1)
		return fail(err, es, "bad version");
	uint32_t crc = rd32(d + 12);
	uint32_t hook = rd16(d + 16);
	uint32_t entry = rd16(d + 18);
	uint32_t first = rd16(d + 20);
	uint32_t count = rd16(d + 22);
	if (hook != 10 && hook != 561 && hook != 935)
		return fail(err, es, "hook not allowed");
	if (crc != expected_crc)
		return fail(err, es, "microcode CRC mismatch");
	PpuRegion r;
	if (!ppu_asm_load_abi(NULL, &r, err, es))
		return false;
	uint64_t tramp = r.last - 7;
	if (!count || first < r.first || first >= tramp || count > tramp - first || entry < first ||
	    entry >= first + count)
		return fail(err, es, "PC range invalid");
	if (len != 24 + (size_t)count * 8 + 4)
		return fail(err, es, "size mismatch");
	uint32_t stored = rd32(d + len - 4);
	uint32_t actual = ppu_crc32(0, d, len - 4);
	if (stored != actual)
		return fail(err, es, "checksum mismatch");
	uint64_t *words = ppu_malloc(count * sizeof(uint64_t));
	for (size_t i = 0; i < count; i++) {
		const unsigned char *p = d + 24 + i * 8;
		uint64_t w = 0;
		for (int j = 0; j < 8; j++)
			w = (w << 8) | p[j];
		if (w >= PPU_WORD_LIMIT) {
			free(words);
			char b[128];
			snprintf(b, sizeof(b), "word %zu exceeds 59 bits", i);
			return fail(err, es, b);
		}
		if (w == PPU_TRAP_WORD && !allow_trap) {
			free(words);
			return fail(err, es, "trap word not allowed");
		}
		words[i] = w;
	}
	out->crc = crc;
	out->hook = hook;
	out->entry = entry;
	out->first = first;
	out->checksum = stored;
	out->words = words;
	out->count = count;
	return true;
}

static bool ends_ci(const char *s, const char *suf)
{
	size_t a = strlen(s);
	size_t b = strlen(suf);
	return a >= b && !strcasecmp(s + a - b, suf);
}

static bool source_words(const char *source, uint32_t hook, bool allow_trap, uint64_t **pcs,
			 uint64_t **words, size_t *count, char *err, size_t es)
{
	if (ends_ci(source, ".json"))
		return fail(
			err, es,
			"pack needs .asm or .c source so the assembler can verify control flow");
	if (ends_ci(source, ".c")) {
		size_t len;
		char *text = ppu_read_file(source, &len);
		if (!text)
			return fail(err, es, "cannot read source");
		PpuCompileResult r;
		if (!ppu_cc_compile(text, source, NULL, NULL, &r, err, es)) {
			free(text);
			return false;
		}
		free(text);
		int pc = !strcmp(r.hook, "lan_ingress")	 ? 10
			 : !strcmp(r.hook, "lan_egress") ? 561
							 : 935;
		if ((uint32_t)pc != hook) {
			char b[256];
			snprintf(b, sizeof(b), "PPUC source hook %s does not match --hook %u",
				 r.hook, hook);
			ppu_cc_result_free(&r);
			return fail(err, es, b);
		}
		*count = r.assembly.count;
		*pcs = ppu_malloc(*count * sizeof(uint64_t));
		*words = ppu_malloc(*count * sizeof(uint64_t));
		for (size_t i = 0; i < *count; i++) {
			(*pcs)[i] = r.assembly.items[i].pc;
			(*words)[i] = r.assembly.items[i].word;
		}
		ppu_cc_result_free(&r);
		return true;
	}
	size_t len;
	char *text = ppu_read_file(source, &len);
	if (!text)
		return fail(err, es, "cannot read source");
	PpuRegion r;
	if (!ppu_asm_load_abi(NULL, &r, err, es)) {
		free(text);
		return false;
	}
	PpuAssembly a;
	if (!ppu_asm_assemble(text, r.first, NULL, true, false, false, true, &a, err, es)) {
		free(text);
		return false;
	}
	free(text);
	if (!a.count) {
		ppu_asm_free(&a);
		return fail(err, es, "source program is empty");
	}
	*count = a.count;
	*pcs = ppu_malloc(*count * sizeof(uint64_t));
	*words = ppu_malloc(*count * sizeof(uint64_t));
	for (size_t i = 0; i < *count; i++) {
		(*pcs)[i] = a.items[i].pc;
		(*words)[i] = a.items[i].word;
	}
	ppu_asm_free(&a);
	(void)allow_trap;
	return true;
}

int ppu_pack_cli(int argc, char **argv)
{
	const char *source = NULL;
	const char *output = NULL;
	uint32_t hook = 0;
	uint32_t crc = UINT32_C(0xef1d7647);
	int64_t entry = -1;
	bool allow = false;
	bool json = false;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--hook")) {
			if (++i >= argc)
				return 2;
			hook = (uint32_t)strtoul(argv[i], NULL, 0);
		} else if (!strcmp(argv[i], "--entry")) {
			if (++i >= argc)
				return 2;
			entry = (int64_t)strtoll(argv[i], NULL, 0);
		} else if (!strcmp(argv[i], "--crc")) {
			if (++i >= argc)
				return 2;
			crc = (uint32_t)strtoul(argv[i], NULL, 0);
		} else if (!strcmp(argv[i], "-o") || !strcmp(argv[i], "--output")) {
			if (++i >= argc)
				return 2;
			output = argv[i];
		} else if (!strcmp(argv[i], "--allow-trap"))
			allow = true;
		else if (!strcmp(argv[i], "--json"))
			json = true;
		else if (argv[i][0] != '-')
			source = argv[i];
		else
			return 2;
	}
	if (!source || !output || !hook)
		return 2;
	char err[PPU_ERROR_SIZE] = {0};
	uint64_t *pcs = NULL;
	uint64_t *words = NULL;
	size_t count = 0;
	if (!source_words(source, hook, allow, &pcs, &words, &count, err, sizeof(err))) {
		if (json)
			fprintf(stderr, "{\"error\":{\"message\":\"%s\"}}\n", err);
		else
			fprintf(stderr, "error: %s\n", err);
		return 1;
	}
	PpuBuffer data;
	if (!ppu_pack_mapping(pcs, words, count, hook, entry, crc, allow, &data, err,
			      sizeof(err))) {
		free(pcs);
		free(words);
		fprintf(stderr, "error: %s\n", err);
		return 1;
	}
	free(pcs);
	free(words);
	if (ppu_write_file(output, data.data, data.len)) {
		fprintf(stderr, "error: %s\n", strerror(errno));
		return 1;
	}
	PpuUserProgram p;
	if (!ppu_pack_parse((unsigned char *)data.data, data.len, crc, allow, &p, err,
			    sizeof(err))) {
		fprintf(stderr, "error: %s\n", err);
		return 1;
	}
	if (json)
		printf("{\"checksum\":\"0x%08x\",\"entry\":%u,\"firmware_crc\":\"0x%08x\","
		       "\"first\":%u,\"hook\":%u,\"output\":\"%s\",\"words\":%zu}\n",
		       p.checksum, p.entry, p.crc, p.first, p.hook, output, p.count);
	else
		printf("packed %zu words for hook %u entry %u: %s\n", p.count, p.hook, p.entry,
		       output);
	ppu_pack_program_free(&p);
	ppu_buf_free(&data);
	return 0;
}
