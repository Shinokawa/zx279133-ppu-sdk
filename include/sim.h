// SPDX-License-Identifier: MIT
// Instruction-level PPU simulator and hardware-trace replay API.

#ifndef PPU_SIM_H
#define PPU_SIM_H

#include "assembler.h"
#include "trace.h"

#define PPU_SIM_PACKET_MAX    4096
#define PPU_SIM_METADATA_SIZE 0x2000
#define PPU_SIM_KEY_MAX	      64

typedef struct {
	uint64_t *pcs;
	uint64_t *words;
	size_t count;
	uint64_t origin;
} PpuSimProgram;

typedef struct {
	uint32_t context[PPU_TRACE_CONTEXT_WORDS];
	unsigned char packet[PPU_SIM_PACKET_MAX];
	size_t packet_len;
	unsigned char metadata[PPU_SIM_METADATA_SIZE];
	bool metadata_known[PPU_SIM_METADATA_SIZE];
	unsigned char key[PPU_SIM_KEY_MAX];
	bool key_known[PPU_SIM_KEY_MAX];
	int hook;
} PpuSimState;

typedef struct {
	char action[32];
	char message[PPU_ERROR_SIZE];
	size_t steps;
	int pc;
	PpuSimState state;
	PpuTrace trace;
} PpuSimResult;

/* Load an assembly, PPUC, JSON mapping, or raw word file for simulation. */
bool ppu_sim_load_program(const char *path, const char *unsafe_regs, bool have_origin,
			  uint64_t origin, PpuSimProgram *program, char *error, size_t error_size);
/* Release a simulator program. */
void ppu_sim_program_free(PpuSimProgram *program);
/* Initialize a zeroed simulator state with no known metadata or key bytes. */
void ppu_sim_state_init(PpuSimState *state);
/* Load a capture/context JSON file into a simulator state. */
bool ppu_sim_load_context(const char *path, PpuSimState *state, char *error, size_t error_size);
/* Parse a hexadecimal packet string into a simulator state. */
bool ppu_sim_set_packet_hex(PpuSimState *state, const char *hex, char *error, size_t error_size);
/* Execute a program and record a trace compatible with trace-view. */
bool ppu_sim_run(const PpuSimProgram *program, PpuSimState *state, uint64_t trampoline,
		 size_t max_steps, PpuSimResult *result, char *error, size_t error_size);
/* Release a simulation result. */
void ppu_sim_result_free(PpuSimResult *result);
/* Write a simulation trace in raw trace-view format. */
bool ppu_sim_write_trace(const PpuSimResult *result, const char *path, char *error,
			 size_t error_size);
/* Replay recorded traces and compare every hardware-verified step. */
int ppu_sim_replay_files(char *const *paths, size_t count, bool json);

/* Run the ppu sim command-line interface. */
int ppu_sim_cli(int argc, char **argv);

#endif
