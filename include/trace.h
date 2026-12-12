// SPDX-License-Identifier: MIT
// Hardware trace reader shared by the simulator, replay checks, and tools.

#ifndef PPU_TRACE_H
#define PPU_TRACE_H

#include "ppu.h"

#define PPU_TRACE_CONTEXT_WORDS 129

typedef struct {
	int index;
	int pc;
	int next_pc;
	uint64_t word;
	uint32_t before[PPU_TRACE_CONTEXT_WORDS];
	uint32_t after[PPU_TRACE_CONTEXT_WORDS];
	bool before_known[PPU_TRACE_CONTEXT_WORDS];
	bool after_known[PPU_TRACE_CONTEXT_WORDS];
} PpuTraceStep;

typedef struct {
	char *source;
	char *trace_id;
	char *stop;
	int hook;
	int entry;
	int me;
	int dbg;
	int rc;
	int resumed;
	int final;
	int us;
	bool has_hook;
	bool has_entry;
	bool has_initial;
	uint32_t initial[PPU_TRACE_CONTEXT_WORDS];
	PpuTraceStep *steps;
	size_t count;
	size_t cap;
} PpuTrace;

/* Append one parsed or simulated step to a trace. */
void ppu_trace_add_step(PpuTrace *trace, const PpuTraceStep *step);

/* Parse raw, JSONL, or JSON-object trace data into one or more traces. */
bool ppu_trace_parse(const char *text, const char *source, const char *format, PpuTrace **output,
		     size_t *output_count, char *error, size_t error_size);
/* Release a trace array. */
void ppu_trace_free(PpuTrace *traces, size_t count);
void ppu_trace_clear(PpuTrace *trace);
/* Read a trace file, including gzip input through the system gzip command. */
char *ppu_trace_read_file(const char *path, char *error, size_t error_size);

#endif
