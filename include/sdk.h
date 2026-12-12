// SPDX-License-Identifier: MIT
// PPU Lab ABI transport, response parsers, and command API.

#ifndef PPU_SDK_H
#define PPU_SDK_H

#include "assembler.h"

#define PPU_LAB_CONTEXT_WORDS 129
#define PPU_LAB_KEY_WORDS     17

typedef struct {
	int pc;
	uint64_t word;
	bool attach;
} PpuLabHook;

typedef struct {
	int attaches;
	int detaches;
	int recovered;
	int last_detach_rc;
	char *last_detach_reason;
} PpuLabCounters;

typedef struct {
	uint32_t firmware_crc;
	uint32_t version_major;
	uint32_t version_minor;
	int abi;
	int region[2];
	int program[2];
	int tramp;
	int guard[2];
	uint64_t trap;
	bool shadow_valid;
	int attached;
	int entry;
	int lease_left_ms;
	bool imask_owned;
	PpuLabHook *hooks;
	size_t hook_count;
	PpuLabCounters counters;
} PpuLabInfo;

typedef struct {
	int pc;
	uint64_t words[4];
} PpuLabBlock;

typedef struct {
	int sample;
	uint32_t stopped;
	uint32_t imask;
	uint32_t bank;
	uint32_t pcs[8];
} PpuLabRegSample;

typedef struct {
	int first;
	int last;
	uint64_t idle;
} PpuLabRelease;

typedef struct {
	PpuLabBlock *blocks;
	size_t count;
} PpuLabLoad;

typedef struct {
	int me;
	int pc_before;
	int pc_after;
	int stopped_before;
	int stopped_after;
	uint32_t interrupt_mask;
	uint32_t words[129];
	uint32_t key[17];
	int key_rc;
	int bank;
} PpuLabContext;

typedef struct {
	int rc;
	int hook;
	int entry;
	int me;
	int trap_pc;
	int stage;
	int stopped_before;
	int stopped_after;
	int stopped_final;
	bool restored;
	bool resume;
	bool mask;
	int resumed;
	bool swept;
	int sweep_rc;
	uint32_t *words;
	uint32_t *key;
	int key_rc;
	int bank;
} PpuLabRun;

typedef struct {
	int index;
	int pc;
	int next_pc;
	uint64_t word;
	uint32_t before[129];
	uint32_t after[129];
	int *change_idx;
	uint32_t *change_new;
	size_t change_count;
} PpuLabTraceStep;

typedef struct {
	int rc;
	int hook;
	int entry;
	int me;
	int dbg;
	uint32_t initial[129];
	PpuLabTraceStep *steps;
	size_t count;
	char stop[32];
	int resumed;
	int final;
	int us;
} PpuLabTrace;

typedef struct {
	int rc;
	int hook;
	int entry;
	int lease_ms;
} PpuLabAttach;

typedef struct {
	int rc;
	int resumed;
	int recovered;
} PpuLabDetach;

typedef struct {
	int pc;
	int stopped_before;
	int stopped_after;
	int resumed;
	uint32_t imask;
} PpuLabResume;

typedef struct {
	char *command;
	int rc;
	char *output;
} PpuLabCommandResult;

typedef struct {
	PpuLabCommandResult *items;
	size_t count;
	int error_op;
	int error_errno;
} PpuLabBatch;

typedef struct {
	char **commands;
	size_t command_count;
	char *output;
} PpuLabRecordedBatch;

typedef struct {
	char *host;
	char *user;
	char *debugfs;
	char *ssh;
	double timeout;
	char **ssh_options;
	size_t ssh_option_count;
	int expected_region[2];
	PpuLabInfo info;
	bool has_info;
	char error[PPU_ERROR_SIZE];
	int error_op;
	int error_errno;
	bool record_batches;
	PpuLabRecordedBatch *recorded_batches;
	size_t recorded_count;
	size_t recorded_cap;
} PpuLab;

/* Release hooks and counter strings in an info structure. */
void ppu_lab_info_free(PpuLabInfo *info);
/* Release loaded four-word blocks. */
void ppu_lab_load_free(PpuLabLoad *load);
/* Release captured run context arrays. */
void ppu_lab_run_free(PpuLabRun *run);
/* Release trace steps and change arrays. */
void ppu_lab_trace_free(PpuLabTrace *trace);
/* Release framed command results. */
void ppu_lab_batch_free(PpuLabBatch *batch);
/* Parse the five-line firmware info response. */
bool ppu_lab_parse_info(const char *output, PpuLabInfo *info, char *error, size_t error_size);
/* Parse and validate a release response. */
bool ppu_lab_parse_release(const char *output, const PpuLabInfo *info, PpuLabRelease *release,
			   char *error, size_t error_size);
/* Parse overlapping four-word dump blocks. */
bool ppu_lab_parse_dump(const char *output, int pc, int count, PpuLabBlock **blocks,
			size_t *block_count, char *error, size_t error_size);
/* Parse register samples. */
bool ppu_lab_parse_regs(const char *output, int samples, PpuLabRegSample **sample_list,
			size_t *sample_count, char *error, size_t error_size);
/* Parse a resume response. */
bool ppu_lab_parse_resume(const char *output, int pc, PpuLabResume *resume, char *error,
			  size_t error_size);
/* Parse aligned PPS register reads. */
bool ppu_lab_parse_peek(const char *output, int offset, int count, int **offsets, uint32_t **values,
			size_t *value_count, char *error, size_t error_size);
/* Parse one live ME context. */
bool ppu_lab_parse_context(const char *output, int me, PpuLabContext *context, char *error,
			   size_t error_size);
/* Parse a detailed run response. */
bool ppu_lab_parse_run(const char *output, int hook, int entry, PpuLabRun *run, char *error,
		       size_t error_size);
/* Parse and reconstruct a single-step trace. */
bool ppu_lab_parse_trace(const char *output, int hook, int entry, int max_steps, PpuLabTrace *trace,
			 char *error, size_t error_size);
/* Render canonical raw trace text. */
char *ppu_lab_format_trace(const PpuLabTrace *trace);
/* Parse @@rc/@@end framed command results. */
bool ppu_lab_parse_batch(const char *output, const char **commands, size_t command_count,
			 PpuLabBatch *batch, char *error, size_t error_size);
/* Build the shell script sent through one SSH process. */
char *ppu_lab_build_batch_script(const char **commands, size_t command_count, const char *debugfs,
				 char *error, size_t error_size);
/* Initialize an SDK lab handle with environment defaults. */
void ppu_lab_init(PpuLab *lab);
/* Release an SDK lab handle. */
void ppu_lab_free(PpuLab *lab);
/* Execute a framed batch through the configured SSH transport. */
bool ppu_lab_batch(PpuLab *lab, const char **commands, size_t command_count, PpuLabBatch *batch,
		   char *error, size_t error_size);
/* Execute one debugfs command. */
bool ppu_lab_command(PpuLab *lab, const char *command, char **output, char *error,
		     size_t error_size);
/* Fetch, parse, and cache firmware info. */
bool ppu_lab_info(PpuLab *lab, PpuLabInfo *info, char *error, size_t error_size);
/* Decode a 129-word context into r0..r63. */
bool ppu_lab_decode_registers(const uint32_t words[129], uint32_t registers[64], char *error,
			      size_t error_size);
/* Load an assembly or assembler-JSON PC-to-word program. */
bool ppu_lab_program_from_file(const char *path, uint64_t **pcs, uint64_t **words, size_t *count,
			       char *error, size_t error_size);
/* Run the ppu lab command-line interface. */
int ppu_lab_cli(int argc, char **argv);

#endif
