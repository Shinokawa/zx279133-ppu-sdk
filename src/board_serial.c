// SPDX-License-Identifier: MIT
// POSIX serial configuration and prompt-oriented I/O.

#define _POSIX_C_SOURCE 200809L
#include "board_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#ifndef B115200
#define B115200 115200
#endif

double ppu_monotonic(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static void serial_error(char *error, size_t size, const char *message)
{
	if (error && size)
		snprintf(error, size, "%s: %s", message, strerror(errno));
}

bool ppu_serial_open(PpuSerial *serial, const char *port, const char *log_path, double timeout,
		     char *error, size_t error_size)
{
	memset(serial, 0, sizeof(*serial));
	serial->fd = -1;
	serial->deadline = ppu_monotonic() + timeout;
	ppu_buf_init(&serial->seen);
	while (access(port, F_OK) != 0) {
		if (ppu_monotonic() >= serial->deadline) {
			snprintf(error, error_size, "serial device did not appear: %s", port);
			return false;
		}
		struct timespec delay = {0, 200000000};
		nanosleep(&delay, NULL);
	}
	serial->fd = open(port, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (serial->fd < 0) {
		serial_error(error, error_size, "open serial");
		return false;
	}
#ifdef TIOCEXCL
	if (ioctl(serial->fd, TIOCEXCL) != 0) {
		serial_error(error, error_size, "exclusive serial");
		ppu_serial_close(serial);
		return false;
	}
#endif
	if (tcgetattr(serial->fd, &serial->original) != 0) {
		serial_error(error, error_size, "tcgetattr");
		ppu_serial_close(serial);
		return false;
	}
	serial->have_original = true;
	struct termios attrs = serial->original;

	attrs.c_iflag = 0;
	attrs.c_oflag = 0;
	attrs.c_lflag = 0;
	attrs.c_cflag = CLOCAL | CREAD | CS8;
	attrs.c_cc[VMIN] = 1;
	attrs.c_cc[VTIME] = 0;
	cfsetispeed(&attrs, B115200);
	cfsetospeed(&attrs, B115200);
	if (tcsetattr(serial->fd, TCSANOW, &attrs) != 0) {
		serial_error(error, error_size, "tcsetattr");
		ppu_serial_close(serial);
		return false;
	}
	serial->log = fopen(log_path, "ab");
	if (!serial->log) {
		serial_error(error, error_size, "open serial log");
		ppu_serial_close(serial);
		return false;
	}
	setvbuf(serial->log, NULL, _IONBF, 0);
	return true;
}

void ppu_serial_close(PpuSerial *serial)
{
	if (serial->log) {
		fclose(serial->log);
		serial->log = NULL;
	}
	if (serial->have_original) {
		tcsetattr(serial->fd, TCSANOW, &serial->original);
		serial->have_original = false;
	}
	if (serial->fd >= 0) {
		close(serial->fd);
		serial->fd = -1;
	}
	ppu_buf_free(&serial->seen);
}

bool ppu_serial_write(PpuSerial *serial, const void *data, size_t len, char *error,
		      size_t error_size)
{
	const unsigned char *bytes = data;
	size_t sent = 0;
	while (sent < len) {
		double remaining = serial->deadline - ppu_monotonic();
		if (remaining <= 0) {
			snprintf(error, error_size, "UART write timed out");
			return false;
		}
		struct pollfd descriptor = {serial->fd, POLLOUT, 0};
		int ready = poll(&descriptor, 1, (int)(remaining * 1000));
		if (ready <= 0) {
			snprintf(error, error_size, "UART write timed out");
			return false;
		}
		ssize_t written = write(serial->fd, bytes + sent, len - sent);
		if (written > 0)
			sent += (size_t)written;
		else if (written < 0 && errno != EAGAIN && errno != EINTR) {
			serial_error(error, error_size, "write serial");
			return false;
		}
	}
	return true;
}

bool ppu_serial_send(PpuSerial *serial, const char *command, char *error, size_t error_size)
{
	printf(">>> %s\n", command);
	fflush(stdout);
	if (!ppu_serial_write(serial, command, strlen(command), error, error_size) ||
	    !ppu_serial_write(serial, "\r", 1, error, error_size))
		return false;
	serial->seen.len = 0;
	if (serial->seen.data)
		serial->seen.data[0] = 0;
	return true;
}

static void serial_output(PpuSerial *serial, const unsigned char *data, size_t len)
{
	if (serial->log)
		fwrite(data, 1, len, serial->log);
	for (size_t i = 0; i < len; i++) {
		unsigned char byte = data[i];
		if (byte == '\r')
			continue;
		if (byte >= 0x20 && byte <= 0x7e)
			putchar(byte);
		else if (byte == '\n' || byte == '\t')
			putchar(byte);
	}
	fflush(stdout);
}

bool ppu_serial_read_until(PpuSerial *serial, const char *needle, bool reset, bool spam,
			   char *error, size_t error_size)
{
	size_t needle_len = strlen(needle);
	double last_space = 0;
	while (ppu_monotonic() < serial->deadline) {
		double remaining = serial->deadline - ppu_monotonic();
		struct pollfd descriptor = {serial->fd, POLLIN, 0};
		int ready = poll(&descriptor, 1, (int)(remaining * 1000));
		if (ready < 0 && errno != EINTR) {
			serial_error(error, error_size, "poll serial");
			return false;
		}
		if (ready > 0) {
			unsigned char data[65536];
			ssize_t count = read(serial->fd, data, sizeof(data));
			if (count > 0) {
				serial_output(serial, data, (size_t)count);
				ppu_buf_append(&serial->seen, data, (size_t)count);
				if (needle_len &&
				    strlen(ppu_buf_cstr(&serial->seen)) >= needle_len) {
					char *found = strstr(ppu_buf_cstr(&serial->seen), needle);
					if (found) {
						if (reset) {
							serial->seen.len = 0;
							serial->seen.data[0] = 0;
						}
						return true;
					}
				}
				size_t keep = needle_len > 4096 ? needle_len : 4096;
				if (serial->seen.len > keep) {
					memmove(serial->seen.data,
						serial->seen.data + serial->seen.len - keep, keep);
					serial->seen.len = keep;
					serial->seen.data[keep] = 0;
				}
			}
		} else if (spam && ppu_monotonic() - last_space >= 1.0) {
			ppu_serial_write(serial, "\r", 1, error, error_size);
			last_space = ppu_monotonic();
		}
	}
	snprintf(error, error_size, "UART did not reach '%s'", needle);
	return false;
}
