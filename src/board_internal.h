// SPDX-License-Identifier: MIT
// Internal serial helpers for board utilities.

#ifndef PPU_BOARD_INTERNAL_H
#define PPU_BOARD_INTERNAL_H

#include "ppu.h"
#include <poll.h>
#include <stdio.h>
#include <termios.h>

typedef struct {
	int fd;
	struct termios original;
	bool have_original;
	FILE *log;
	PpuBuffer seen;
	double deadline;
} PpuSerial;

/* Open and configure a serial port for board helpers. */
bool ppu_serial_open(PpuSerial *serial, const char *port, const char *log_path, double timeout,
		     char *error, size_t error_size);
/* Restore and close a serial port. */
void ppu_serial_close(PpuSerial *serial);
/* Write all bytes to a serial port. */
bool ppu_serial_write(PpuSerial *serial, const void *data, size_t len, char *error,
		      size_t error_size);
/* Send one command line to a serial port. */
bool ppu_serial_send(PpuSerial *serial, const char *command, char *error, size_t error_size);
/* Read until a prompt or marker appears. */
bool ppu_serial_read_until(PpuSerial *serial, const char *needle, bool reset, bool spam,
			   char *error, size_t error_size);
/* Return monotonic time in seconds. */
double ppu_monotonic(void);

#endif
