// SPDX-License-Identifier: MIT
// PPU Lab SDK configuration, transport, info, and program loading.

#define _POSIX_C_SOURCE 200809L
#include "sdk.h"
#include "process.h"
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// SPDX-License-Identifier: MIT
// PPU Lab SDK operations and command-line interface.

#define _POSIX_C_SOURCE 200809L
#include "sdk.h"
#include "pack.h"
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void ppu_lab_init(PpuLab *l)
{
	memset(l, 0, sizeof(*l));
	const char *h = getenv("PPU_HOST");
	const char *u = getenv("PPU_USER");
	l->host = ppu_strdup(h && *h ? h : "192.168.1.1");
	l->user = ppu_strdup(u && *u ? u : "root");
	l->debugfs = ppu_strdup("/sys/kernel/debug/zx279133-ppu-lab");
	l->ssh = ppu_strdup("ssh");
	l->timeout = 10.0;
	const char *defs[] = {"BatchMode=yes", "ConnectTimeout=8",
			      "UserKnownHostsFile=~/.ssh/known_hosts_zx279133_lab",
			      "StrictHostKeyChecking=accept-new"};
	for (int i = 0; i < 4; i++) {
		l->ssh_options =
			ppu_realloc(l->ssh_options, (l->ssh_option_count + 2) * sizeof(char *));
		l->ssh_options[l->ssh_option_count++] = ppu_strdup("-o");
		l->ssh_options[l->ssh_option_count++] = ppu_strdup(defs[i]);
	}
	PpuRegion r;
	char e[PPU_ERROR_SIZE] = {0};
	if (ppu_asm_load_abi(NULL, &r, e, sizeof(e))) {
		l->expected_region[0] = (int)r.first;
		l->expected_region[1] = (int)r.last;
	}
}

void ppu_lab_free(PpuLab *l)
{
	free(l->host);
	free(l->user);
	free(l->debugfs);
	free(l->ssh);
	for (size_t i = 0; i < l->ssh_option_count; i++)
		free(l->ssh_options[i]);
	free(l->ssh_options);
	for (size_t i = 0; i < l->recorded_count; i++) {
		for (size_t j = 0; j < l->recorded_batches[i].command_count; j++)
			free(l->recorded_batches[i].commands[j]);
		free(l->recorded_batches[i].commands);
		free(l->recorded_batches[i].output);
	}
	free(l->recorded_batches);
	ppu_lab_info_free(&l->info);
	memset(l, 0, sizeof(*l));
}

bool ppu_lab_batch(PpuLab *l, const char **commands, size_t count, PpuLabBatch *out, char *err,
		   size_t es)
{
	memset(out, 0, sizeof(*out));
	char *script = ppu_lab_build_batch_script(commands, count, l->debugfs, err, es);
	if (!script)
		return false;
	size_t argc = l->ssh_option_count + 3;
	char **argv = ppu_malloc(argc * sizeof(char *));
	argv[0] = l->ssh;
	for (size_t i = 0; i < l->ssh_option_count; i++)
		argv[i + 1] = l->ssh_options[i];
	char *dest = ppu_malloc(strlen(l->user) + strlen(l->host) + 2);
	sprintf(dest, "%s@%s", l->user, l->host);
	argv[argc - 2] = dest;
	argv[argc - 1] = (char *)"sh -s";
	char *output = NULL;
	char *error_output = NULL;
	int status = 0;
	char runerr[PPU_ERROR_SIZE] = {0};
	bool ran = ppu_process_run(argv, script, &output, &error_output, &status, l->timeout,
				   runerr, sizeof(runerr));
	free(script);
	free(dest);
	free(argv);
	if (!ran || status) {
		snprintf(err, es, "%s%s%s", runerr, error_output && *error_output ? ": " : "",
			 error_output && *error_output ? error_output : "");
		free(output);
		free(error_output);
		return false;
	}
	bool ok = ppu_lab_parse_batch(output, commands, count, out, err, es);
	if (!ok) {
		l->error_op = out->error_op;
		l->error_errno = out->error_errno;
	}
	if (ok && l->record_batches) {
		if (l->recorded_count == l->recorded_cap) {
			l->recorded_cap = l->recorded_cap ? l->recorded_cap * 2 : 32;
			l->recorded_batches =
				ppu_realloc(l->recorded_batches,
					    l->recorded_cap * sizeof(*l->recorded_batches));
		}
		PpuLabRecordedBatch *recorded = &l->recorded_batches[l->recorded_count++];
		recorded->command_count = count;
		recorded->commands = ppu_calloc(count, sizeof(char *));
		for (size_t i = 0; i < count; i++)
			recorded->commands[i] = ppu_strdup(commands[i]);
		recorded->output = ppu_strdup(output);
	}
	free(output);
	free(error_output);
	return ok;
}

bool ppu_lab_command(PpuLab *l, const char *cmd, char **out, char *err, size_t es)
{
	const char *cmds[] = {cmd};
	PpuLabBatch b;
	if (!ppu_lab_batch(l, cmds, 1, &b, err, es)) {
		ppu_lab_batch_free(&b);
		return false;
	}
	*out = ppu_strdup(b.items[0].output);
	ppu_lab_batch_free(&b);
	return true;
}

bool ppu_lab_info(PpuLab *l, PpuLabInfo *out, char *err, size_t es)
{
	char *text;
	if (!ppu_lab_command(l, "info", &text, err, es))
		return false;
	PpuLabInfo i;
	if (!ppu_lab_parse_info(text, &i, err, es)) {
		free(text);
		return false;
	}
	free(text);
	if (i.region[0] != l->expected_region[0] || i.region[1] != l->expected_region[1])
		fprintf(stderr,
			"warning: configured region %d-%d does not match live info region %d-%d; "
			"using live info values\n",
			l->expected_region[0], l->expected_region[1], i.region[0], i.region[1]);
	ppu_lab_info_free(&l->info);
	l->info = i;
	l->has_info = true;
	*out = i;
	return true;
}

bool ppu_lab_decode_registers(const uint32_t w[129], uint32_t out[64], char *err, size_t es)
{
	size_t len;
	char *text = ppu_read_file(ppu_data_path("context-map.json"), &len);
	if (!text) {
		snprintf(err, es, "cannot read context map");
		return false;
	}
	PpuJson *j = ppu_json_parse(text, err, es);
	free(text);
	if (!j)
		return false;
	PpuJson *regs = ppu_json_obj_get(j, "registers");
	if (!regs || regs->type != PPU_JSON_OBJECT) {
		snprintf(err, es, "invalid context map");
		ppu_json_free(j);
		return false;
	}
	for (int n = 0; n < 64; n++) {
		char name[16];
		snprintf(name, sizeof(name), "r%d", n);
		PpuJson *e = ppu_json_obj_get(regs, name);
		PpuJson *wi = ppu_json_obj_get(e, "word");
		PpuJson *bits = ppu_json_obj_get(e, "bits");
		if (!e || !wi || !bits) {
			snprintf(err, es, "invalid context-map entry for %s", name);
			ppu_json_free(j);
			return false;
		}
		int word = (int)wi->number;
		uint32_t value = 0;
		PpuJson *halves[2] = {ppu_json_obj_get(bits, "low16"),
				      ppu_json_obj_get(bits, "high16")};
		for (int h = 0; h < 2; h++) {
			PpuJson *a = halves[h];
			if (!a || a->type != PPU_JSON_ARRAY || a->count != 2) {
				snprintf(err, es, "invalid bit map for %s", name);
				ppu_json_free(j);
				return false;
			}
			int lsb = (int)a->items[0]->number;
			int msb = (int)a->items[1]->number;
			int width = msb - lsb + 1;
			uint32_t mask = width == 32 ? UINT32_MAX : ((UINT32_C(1) << width) - 1);
			value |= ((w[word] >> lsb) & mask) << (h ? 16 : 0);
		}
		out[n] = value;
	}
	ppu_json_free(j);
	return true;
}

static bool json_word(PpuJson *j, uint64_t *out)
{
	if (j->type == PPU_JSON_NUMBER) {
		*out = (uint64_t)j->number;
		return true;
	}
	if (j->type == PPU_JSON_STRING) {
		char *end;
		*out = strtoull(j->text, &end, 0);
		return end && !*end;
	}
	return false;
}

bool ppu_lab_program_from_file(const char *path, uint64_t **pcs, uint64_t **words, size_t *count,
			       char *err, size_t es)
{
	size_t len = strlen(path);
	if (len >= 5 && !strcasecmp(path + len - 5, ".json")) {
		size_t n;
		char *text = ppu_read_file(path, &n);
		if (!text) {
			snprintf(err, es, "cannot read %s", path);
			return false;
		}
		PpuJson *j = ppu_json_parse(text, err, es);
		free(text);
		if (!j)
			return false;
		if (j->type != PPU_JSON_OBJECT) {
			snprintf(err, es, "program JSON must be an object");
			ppu_json_free(j);
			return false;
		}
		PpuJson *ins = ppu_json_obj_get(j, "instructions");
		*pcs = NULL;
		*words = NULL;
		*count = 0;
		if (ins) {
			if (ins->type != PPU_JSON_ARRAY) {
				snprintf(err, es, "program JSON 'instructions' must be a list");
				ppu_json_free(j);
				return false;
			}
			for (size_t i = 0; i < ins->count; i++) {
				PpuJson *x = ins->items[i];
				PpuJson *p = ppu_json_obj_get(x, "pc");
				PpuJson *w = ppu_json_obj_get(x, "word");
				if (!x || x->type != PPU_JSON_OBJECT || !p ||
				    p->type != PPU_JSON_NUMBER || !w) {
					snprintf(err, es, "invalid instruction at JSON index %zu",
						 i);
					ppu_json_free(j);
					return false;
				}
				uint64_t pv = (uint64_t)p->number;
				uint64_t wv;
				if (!json_word(w, &wv)) {
					snprintf(err, es, "invalid word at JSON index %zu", i);
					ppu_json_free(j);
					return false;
				}
				for (size_t k = 0; k < *count; k++)
					if ((*pcs)[k] == pv) {
						snprintf(err, es, "duplicate PC in program JSON");
						ppu_json_free(j);
						return false;
					}
				*pcs = ppu_realloc(*pcs, (*count + 1) * sizeof(uint64_t));
				*words = ppu_realloc(*words, (*count + 1) * sizeof(uint64_t));
				(*pcs)[*count] = pv;
				(*words)[*count] = wv;
				(*count)++;
			}
		} else {
			PpuJson *prog = ppu_json_obj_get(j, "program");
			if (prog) {
				char *tmp =
					ppu_json_compact(prog); /* recurse through an in-memory
							       object is awkward; flatten here */
				PpuJson *q = prog;
				ins = ppu_json_obj_get(q, "instructions");
				if (ins) {
					for (size_t i = 0; i < ins->count; i++) {
						PpuJson *x = ins->items[i];
						uint64_t pv =
							(uint64_t)ppu_json_obj_get(x, "pc")->number;
						uint64_t wv;
						if (!json_word(ppu_json_obj_get(x, "word"), &wv)) {
							free(tmp);
							ppu_json_free(j);
							return false;
						}
						*pcs = ppu_realloc(*pcs,
								   (*count + 1) * sizeof(uint64_t));
						*words = ppu_realloc(
							*words, (*count + 1) * sizeof(uint64_t));
						(*pcs)[*count] = pv;
						(*words)[*count] = wv;
						(*count)++;
					}
				} else {
					for (size_t i = 0; i < q->count; i++) {
						char *end;
						uint64_t pv = strtoull(q->keys[i], &end, 0);
						uint64_t wv;
						if (*end || !json_word(q->items[i], &wv)) {
							free(tmp);
							ppu_json_free(j);
							return false;
						}
						*pcs = ppu_realloc(*pcs,
								   (*count + 1) * sizeof(uint64_t));
						*words = ppu_realloc(
							*words, (*count + 1) * sizeof(uint64_t));
						(*pcs)[*count] = pv;
						(*words)[*count] = wv;
						(*count)++;
					}
				}
				free(tmp);
			} else
				for (size_t i = 0; i < j->count; i++) {
					char *end;
					uint64_t pv = strtoull(j->keys[i], &end, 0);
					uint64_t wv;
					if (*end || !json_word(j->items[i], &wv)) {
						snprintf(err, es, "invalid program JSON entry");
						ppu_json_free(j);
						return false;
					}
					*pcs = ppu_realloc(*pcs, (*count + 1) * sizeof(uint64_t));
					*words = ppu_realloc(*words,
							     (*count + 1) * sizeof(uint64_t));
					(*pcs)[*count] = pv;
					(*words)[*count] = wv;
					(*count)++;
				}
		}
		ppu_json_free(j);
		return true;
	}
	size_t n;
	char *text = ppu_read_file(path, &n);
	if (!text) {
		snprintf(err, es, "cannot read %s", path);
		return false;
	}
	PpuAssembly a;
	if (!ppu_asm_assemble(text, 0, NULL, true, false, false, true, &a, err, es)) {
		free(text);
		return false;
	}
	free(text);
	*count = a.count;
	*pcs = ppu_malloc(*count * sizeof(uint64_t));
	*words = ppu_malloc(*count * sizeof(uint64_t));
	for (size_t i = 0; i < *count; i++) {
		(*pcs)[i] = a.items[i].pc;
		(*words)[i] = a.items[i].word;
	}
	ppu_asm_free(&a);
	return true;
}
