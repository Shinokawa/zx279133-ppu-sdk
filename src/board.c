// SPDX-License-Identifier: MIT
// UART, U-Boot FIT boot, and serial monitor commands.

#define _POSIX_C_SOURCE 200809L
#include "board_internal.h"

#include <errno.h>
#include <glob.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int ppu_board_serve_tftp(int argc, char **argv);

static int board_uart(int argc, char **argv)
{
	const char *port = NULL;
	const char *log_path = NULL;
	const char *expected = NULL;
	const char *command = NULL;
	double timeout = 15.0;
	bool stop_autoboot = false;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--port")) {
			if (++i >= argc)
				return 2;
			port = argv[i];
		} else if (!strcmp(argv[i], "--log")) {
			if (++i >= argc)
				return 2;
			log_path = argv[i];
		} else if (!strcmp(argv[i], "--expect")) {
			if (++i >= argc)
				return 2;
			expected = argv[i];
		} else if (!strcmp(argv[i], "--timeout")) {
			if (++i >= argc)
				return 2;
			timeout = strtod(argv[i], NULL);
		} else if (!strcmp(argv[i], "--command")) {
			if (++i >= argc)
				return 2;
			command = argv[i];
		} else if (!strcmp(argv[i], "--stop-autoboot")) {
			stop_autoboot = true;
		} else {
			return 2;
		}
	}
	if (!port || !log_path || !expected || timeout <= 0)
		return 2;
	PpuSerial serial;
	char error[PPU_ERROR_SIZE] = {0};
	if (!ppu_serial_open(&serial, port, log_path, timeout, error, sizeof(error))) {
		fprintf(stderr, "%s\n", error);
		return 1;
	}
	if (command) {
		tcflush(serial.fd, TCIFLUSH);
		ppu_serial_send(&serial, command, error, sizeof(error));
	}
	PpuBuffer seen;
	ppu_buf_init(&seen);
	bool stop_pending = stop_autoboot;
	bool reached = false;
	while (ppu_monotonic() < serial.deadline) {
		double remaining = serial.deadline - ppu_monotonic();
		struct pollfd descriptor = {serial.fd, POLLIN, 0};
		int ready = poll(&descriptor, 1, (int)(remaining * 1000));
		if (ready <= 0)
			continue;
		unsigned char data[65536];
		ssize_t count = read(serial.fd, data, sizeof(data));
		if (count <= 0)
			break;
		if (serial.log)
			fwrite(data, 1, (size_t)count, serial.log);
		for (ssize_t i = 0; i < count; i++) {
			if (data[i] != '\r')
				putchar(data[i]);
		}
		fflush(stdout);
		ppu_buf_append(&seen, data, (size_t)count);
		if (stop_pending && strstr(ppu_buf_cstr(&seen), "Hit any key to stop autoboot:")) {
			ppu_serial_write(&serial, " ", 1, error, sizeof(error));
			stop_pending = false;
		}
		if (!stop_pending && strstr(ppu_buf_cstr(&seen), expected)) {
			reached = true;
			break;
		}
		if (seen.len > 8192) {
			memmove(seen.data, seen.data + seen.len - 8192, 8192);
			seen.len = 8192;
			seen.data[8192] = 0;
		}
	}
	ppu_buf_free(&seen);
	ppu_serial_close(&serial);
	if (!reached)
		fprintf(stderr, "UART did not reach '%s'\n", expected);
	return reached ? 0 : 1;
}

static int board_catch_uboot(int argc, char **argv)
{
	double timeout = 1200.0;
	const char *port = "/dev/cu.usbserial-2140";
	if (argc > 1)
		timeout = strtod(argv[1], NULL);
	if (argc > 2)
		port = argv[2];
	double deadline = ppu_monotonic() + timeout;
	while (ppu_monotonic() < deadline) {
		char error[PPU_ERROR_SIZE] = {0};
		PpuSerial serial;
		if (!ppu_serial_open(&serial, port, "/dev/null", timeout, error, sizeof(error))) {
			struct timespec delay = {1, 0};
			nanosleep(&delay, NULL);
			continue;
		}
		double window = ppu_monotonic() + 15.0;
		if (window < serial.deadline)
			serial.deadline = window;
		if (ppu_serial_read_until(&serial, "=>", true, true, error, sizeof(error))) {
			ppu_serial_close(&serial);
			puts("caught U-Boot prompt");
			return 0;
		}
		ppu_serial_close(&serial);
	}
	puts("no U-Boot prompt");
	return 1;
}

static int board_uart_monitor(int argc, char **argv)
{
	const char *pattern = "/dev/cu.usbserial-*";
	const char *log_path = NULL;
	const char *expected = "";
	double timeout = 60.0;
	bool spam_space = false;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--pattern")) {
			if (++i >= argc)
				return 2;
			pattern = argv[i];
		} else if (!strcmp(argv[i], "--log")) {
			if (++i >= argc)
				return 2;
			log_path = argv[i];
		} else if (!strcmp(argv[i], "--expect")) {
			if (++i >= argc)
				return 2;
			expected = argv[i];
		} else if (!strcmp(argv[i], "--timeout")) {
			if (++i >= argc)
				return 2;
			timeout = strtod(argv[i], NULL);
		} else if (!strcmp(argv[i], "--spam-space")) {
			spam_space = true;
		} else {
			return 2;
		}
	}
	if (!log_path || timeout <= 0)
		return 2;
	FILE *log = fopen(log_path, "ab");
	if (!log) {
		perror("serial log");
		return 1;
	}
	setvbuf(log, NULL, _IONBF, 0);
	double deadline = ppu_monotonic() + timeout;
	PpuBuffer seen;
	ppu_buf_init(&seen);
	double last_space = 0;
	bool reached = false;
	while (ppu_monotonic() < deadline && !reached) {
		glob_t devices;
		memset(&devices, 0, sizeof(devices));
		if (glob(pattern, 0, NULL, &devices) != 0 || devices.gl_pathc == 0) {
			globfree(&devices);
			struct timespec delay = {0, 100000000};
			nanosleep(&delay, NULL);
			continue;
		}
		const char *port = devices.gl_pathv[devices.gl_pathc - 1];
		PpuSerial serial;
		char error[PPU_ERROR_SIZE] = {0};
		if (!ppu_serial_open(&serial, port, "/dev/null", timeout, error, sizeof(error))) {
			globfree(&devices);
			continue;
		}
		serial.log = log;
		fprintf(stderr, "opened %s\n", port);
		while (ppu_monotonic() < deadline) {
			if (spam_space && ppu_monotonic() - last_space > 0.1) {
				ppu_serial_write(&serial, " ", 1, error, sizeof(error));
				last_space = ppu_monotonic();
			}
			struct pollfd descriptor = {serial.fd, POLLIN, 0};
			int ready = poll(&descriptor, 1, 100);
			if (ready <= 0)
				continue;
			unsigned char data[65536];
			ssize_t count = read(serial.fd, data, sizeof(data));
			if (count <= 0)
				break;
			fwrite(data, 1, (size_t)count, log);
			for (ssize_t i = 0; i < count; i++)
				if (data[i] != '\r')
					putchar(data[i]);
			fflush(stdout);
			ppu_buf_append(&seen, data, (size_t)count);
			if (*expected && strstr(ppu_buf_cstr(&seen), expected)) {
				reached = true;
				break;
			}
			if (seen.len > 8192) {
				memmove(seen.data, seen.data + seen.len - 8192, 8192);
				seen.len = 8192;
				seen.data[8192] = 0;
			}
		}
		serial.log = NULL;
		ppu_serial_close(&serial);
		globfree(&devices);
	}
	ppu_buf_free(&seen);
	fclose(log);
	return reached ? 0 : 1;
}

static int board_uboot_boot_fit(int argc, char **argv)
{
	const char *image = NULL;
	const char *port = "/dev/cu.usbserial-2130";
	const char *log_path = NULL;
	const char *server = "192.168.1.3";
	const char *load_address = "0x93000000";
	const char *bootargs = "earlycon console=ttyAMA0,115200n8 rootfstype=squashfs ro rootwait";
	double timeout = 300.0;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--port")) {
			if (++i >= argc)
				return 2;
			port = argv[i];
		} else if (!strcmp(argv[i], "--log")) {
			if (++i >= argc)
				return 2;
			log_path = argv[i];
		} else if (!strcmp(argv[i], "--server")) {
			if (++i >= argc)
				return 2;
			server = argv[i];
		} else if (!strcmp(argv[i], "--load-address")) {
			if (++i >= argc)
				return 2;
			load_address = argv[i];
		} else if (!strcmp(argv[i], "--bootargs")) {
			if (++i >= argc)
				return 2;
			bootargs = argv[i];
		} else if (!strcmp(argv[i], "--timeout")) {
			if (++i >= argc)
				return 2;
			timeout = strtod(argv[i], NULL);
		} else if (argv[i][0] != '-') {
			image = argv[i];
		} else {
			return 2;
		}
	}
	if (!image || !log_path || timeout <= 0)
		return 2;
	size_t len;
	unsigned char *data = (unsigned char *)ppu_read_file(image, &len);
	if (!data) {
		perror("image");
		return 1;
	}
	uint32_t expected_crc = ppu_crc32(0, data, len);
	free(data);
	const char *name = strrchr(image, '/');
	name = name ? name + 1 : image;
	printf("Image %s, %zu bytes (%#zx), CRC32 %08x\n", name, len, len, expected_crc);
	PpuSerial serial;
	char error[PPU_ERROR_SIZE] = {0};
	if (!ppu_serial_open(&serial, port, log_path, timeout, error, sizeof(error))) {
		fprintf(stderr, "%s\n", error);
		return 1;
	}
	bool ok = ppu_serial_read_until(&serial, "=>", true, true, error, sizeof(error));
	char command[1024];
	if (ok) {
		snprintf(command, sizeof(command), "tftpboot %s %s:%s", load_address, server, name);
		ok = ppu_serial_send(&serial, command, error, sizeof(error));
	}
	char transfer[64];
	snprintf(transfer, sizeof(transfer), "Bytes transferred = %zu", len);
	if (ok)
		ok = ppu_serial_read_until(&serial, transfer, true, false, error, sizeof(error));
	if (ok)
		ok = ppu_serial_read_until(&serial, "=>", true, false, error, sizeof(error));
	if (ok) {
		snprintf(command, sizeof(command), "crc32 %s %#zx", load_address, len);
		ok = ppu_serial_send(&serial, command, error, sizeof(error));
	}
	if (ok)
		ok = ppu_serial_read_until(&serial, "=>", false, false, error, sizeof(error));
	if (ok) {
		char *prompt = strstr(ppu_buf_cstr(&serial.seen), "=>");
		uint32_t actual_crc = 0;
		if (!prompt || sscanf(prompt, "=> %x", &actual_crc) != 1) {
			snprintf(error, sizeof(error), "could not parse U-Boot CRC32 output");
			ok = false;
		} else {
			printf("U-Boot CRC32 %08x\n", actual_crc);
			if (actual_crc != expected_crc) {
				snprintf(error, sizeof(error),
					 "CRC32 mismatch: expected %08x, got %08x", expected_crc,
					 actual_crc);
				ok = false;
			}
		}
	}
	if (ok) {
		snprintf(command, sizeof(command), "setenv bootargs \"%s\"", bootargs);
		ok = ppu_serial_send(&serial, command, error, sizeof(error));
	}
	if (ok)
		ok = ppu_serial_read_until(&serial, "=>", true, false, error, sizeof(error));
	if (ok) {
		snprintf(command, sizeof(command), "bootm %s", load_address);
		ok = ppu_serial_send(&serial, command, error, sizeof(error));
	}
	if (ok)
		ok = ppu_serial_read_until(&serial, "Please press Enter to activate this console",
					   true, false, error, sizeof(error));
	if (ok) {
		ok = ppu_serial_send(&serial, "", error, sizeof(error));
		puts("PPU lab kernel reached the console prompt.");
	}
	ppu_serial_close(&serial);
	if (!ok)
		fprintf(stderr, "%s\n", error);
	return ok ? 0 : 1;
}

static void board_usage(FILE *out)
{
	fputs("usage: ppu board <command> ...\n"
	      "\n"
	      "  serve-tftp FILE --sha256 HEX [--host IP] [--client IP] [--wait SECONDS]\n"
	      "      serve one image to the board over TFTP (needs root for port 69)\n"
	      "  uboot-boot-fit IMAGE --log FILE [--port DEV] [--server IP]\n"
	      "                 [--load-address ADDR] [--bootargs ARGS] [--timeout SECONDS]\n"
	      "      catch U-Boot, tftpboot the image, check CRC32 and bootm it from RAM\n"
	      "  catch-uboot [SECONDS] [PORT]\n"
	      "      press Enter on the serial console until the U-Boot prompt appears\n"
	      "  uart --port DEV --log FILE --expect TEXT [--command LINE] [--timeout SECONDS]\n"
	      "       [--stop-autoboot]\n"
	      "      send an optional line and log the console until TEXT appears\n"
	      "  uart-monitor --log FILE [--pattern GLOB] [--expect TEXT] [--timeout SECONDS]\n"
	      "               [--spam-space]\n"
	      "      log the console, reopening the device after USB re-enumeration\n",
	      out);
}

static bool board_wants_help(int argc, char **argv)
{
	for (int i = 0; i < argc; i++)
		if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))
			return true;
	return false;
}

int ppu_board_cli(int argc, char **argv)
{
	if (argc < 1 || !strcmp(argv[0], "help") || board_wants_help(argc, argv)) {
		board_usage(argc < 1 ? stderr : stdout);
		return argc < 1 ? 2 : 0;
	}
	if (!strcmp(argv[0], "serve-tftp"))
		return ppu_board_serve_tftp(argc - 1, argv + 1);
	if (!strcmp(argv[0], "uart"))
		return board_uart(argc - 1, argv + 1);
	if (!strcmp(argv[0], "catch-uboot"))
		return board_catch_uboot(argc - 1, argv + 1);
	if (!strcmp(argv[0], "uart-monitor"))
		return board_uart_monitor(argc - 1, argv + 1);
	if (!strcmp(argv[0], "uboot-boot-fit"))
		return board_uboot_boot_fit(argc - 1, argv + 1);
	fprintf(stderr, "ppu board: unknown command '%s'\n\n", argv[0]);
	board_usage(stderr);
	return 2;
}
