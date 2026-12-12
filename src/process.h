// SPDX-License-Identifier: MIT
// Internal POSIX subprocess transport shared by the SDK.

#ifndef PPU_PROCESS_H
#define PPU_PROCESS_H

#include "ppu.h"

/* Run a process with bounded stdin/stdout/stderr and a monotonic timeout. */
bool ppu_process_run(char *const argv[], const char *input, char **output, char **error_output,
		     int *status, double timeout, char *error, size_t error_size);

#endif
