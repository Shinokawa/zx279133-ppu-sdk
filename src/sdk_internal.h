// SPDX-License-Identifier: MIT
// Internal JSON, traffic, loading, and CLI helpers for the PPU Lab SDK.

#ifndef PPU_SDK_INTERNAL_H
#define PPU_SDK_INTERNAL_H

#include "sdk.h"
#include <sys/types.h>

/* Build a JSON array of unsigned 32-bit integers. */
PpuJson *ppu_lab_json_u32_array(const uint32_t *values, size_t count);
/* Build the JSON representation of one four-word block. */
PpuJson *ppu_lab_json_block(const PpuLabBlock *block);
/* Build JSON evidence for recorded batches starting at an index. */
PpuJson *ppu_lab_json_recorded_since(const PpuLab *lab, size_t start);
/* Build the JSON representation of firmware info. */
PpuJson *ppu_lab_json_info(const PpuLabInfo *info);
/* Build the JSON representation of a run result. */
PpuJson *ppu_lab_json_run(const PpuLabRun *run);
/* Build the JSON representation of a live context. */
PpuJson *ppu_lab_json_context(const PpuLabContext *context);
/* Build the JSON representation of a trace. */
PpuJson *ppu_lab_json_trace(const PpuLabTrace *trace);
/* Print one compact, key-sorted JSON value. */
void ppu_lab_print_json(PpuJson *value);
/* Print a structured SDK error. */
void ppu_lab_print_error_json(const char *message, int op, int error_number, bool command);
/* Print human-readable firmware info. */
void ppu_lab_human_info(const PpuLabInfo *info);
/* Print a human-readable run result. */
void ppu_lab_human_run(const PpuLabRun *run);
/* Print a human-readable live context. */
void ppu_lab_human_context(const PpuLabContext *context);
/* Start paced UDP marker traffic in a child process. */
pid_t ppu_lab_traffic_start(const char *host);
/* Stop and reap marker traffic. */
void ppu_lab_traffic_stop(pid_t pid);
/* Group, write, and read back a PC-to-word program. */
bool ppu_lab_load_words(PpuLab *lab, const uint64_t *pcs, const uint64_t *words, size_t count,
			PpuLabLoad *load, char *error, size_t error_size);

#endif
