// SPDX-License-Identifier: MIT
// Minimal single-file TFTP server for RAM booting.

#define _POSIX_C_SOURCE 200809L
#include "ppu.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static double monotonic_seconds(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static bool tftp_send_wait(int peer, const void *data, size_t len, unsigned int block, char *error,
			   size_t error_size)
{
	unsigned char ack[4] = {0, 4, (unsigned char)(block >> 8), (unsigned char)block};
	for (int attempt = 0; attempt < 6; attempt++) {
		if (send(peer, data, len, 0) < 0) {
			snprintf(error, error_size, "TFTP send: %s", strerror(errno));
			return false;
		}
		double deadline = monotonic_seconds() + 1.0;
		while (monotonic_seconds() < deadline) {
			struct pollfd descriptor = {peer, POLLIN, 0};
			int ready = poll(&descriptor, 1, 100);
			if (ready <= 0)
				continue;
			unsigned char response[4096];
			ssize_t count = recv(peer, response, sizeof(response), 0);
			if (count < 0)
				continue;
			if (count >= 2 && response[0] == 0 && response[1] == 5) {
				snprintf(error, error_size, "TFTP client reported an error");
				return false;
			}
			if ((size_t)count == sizeof(ack) && !memcmp(response, ack, sizeof(ack)))
				return true;
		}
	}
	snprintf(error, error_size, "no TFTP ACK for block %u", block);
	return false;
}

int ppu_board_serve_tftp(int argc, char **argv)
{
	const char *file = NULL;
	const char *expected = NULL;
	const char *host = "192.168.1.3";
	const char *client = "192.168.1.1";
	double wait = 90.0;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--sha256")) {
			if (++i >= argc)
				return 2;
			expected = argv[i];
		} else if (!strcmp(argv[i], "--host")) {
			if (++i >= argc)
				return 2;
			host = argv[i];
		} else if (!strcmp(argv[i], "--client")) {
			if (++i >= argc)
				return 2;
			client = argv[i];
		} else if (!strcmp(argv[i], "--wait")) {
			if (++i >= argc)
				return 2;
			wait = strtod(argv[i], NULL);
		} else if (argv[i][0] != '-') {
			file = argv[i];
		} else {
			return 2;
		}
	}
	if (!file || !expected || wait <= 0)
		return 2;
	size_t len;
	unsigned char *data = (unsigned char *)ppu_read_file(file, &len);
	if (!data) {
		fprintf(stderr, "cannot read %s\n", file);
		return 1;
	}
	char digest[65];
	ppu_sha256_hex(data, len, digest);
	if (strcmp(digest, expected)) {
		fprintf(stderr, "TFTP file SHA-256 does not match\n");
		free(data);
		return 1;
	}
	int listener = socket(AF_INET, SOCK_DGRAM, 0);
	if (listener < 0) {
		perror("socket");
		free(data);
		return 1;
	}
	struct sockaddr_in address = {0};
	address.sin_family = AF_INET;
	address.sin_port = htons(69);
	inet_pton(AF_INET, host, &address.sin_addr);
	if (bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0) {
		perror("bind TFTP");
		close(listener);
		free(data);
		return 1;
	}
	const char *name = strrchr(file, '/');
	name = name ? name + 1 : file;
	printf("TFTP ready for %s: %s, %zu bytes, SHA-256 %s\n", client, name, len, digest);
	fflush(stdout);
	double deadline = monotonic_seconds() + wait;
	while (monotonic_seconds() < deadline) {
		struct pollfd descriptor = {listener, POLLIN, 0};
		int ready = poll(&descriptor, 1, (int)((deadline - monotonic_seconds()) * 1000));
		if (ready <= 0)
			continue;
		unsigned char request[4096];
		struct sockaddr_in peer_address;
		socklen_t peer_len = sizeof(peer_address);
		ssize_t count = recvfrom(listener, request, sizeof(request), 0,
					 (struct sockaddr *)&peer_address, &peer_len);
		if (count < 4 || request[0] != 0 || request[1] != 1)
			continue;
		char peer_text[INET_ADDRSTRLEN];
		inet_ntop(AF_INET, &peer_address.sin_addr, peer_text, sizeof(peer_text));
		if (strcmp(peer_text, client))
			continue;
		char *fields[64];
		size_t field_count = 0;
		char *cursor = (char *)request + 2;
		while (cursor < (char *)request + count && field_count < 64) {
			fields[field_count++] = cursor;
			while (*cursor && cursor < (char *)request + count)
				cursor++;
			if (cursor >= (char *)request + count)
				break;
			*cursor++ = 0;
		}
		if (field_count < 2 || strcmp(fields[0], name) || strcasecmp(fields[1], "octet"))
			continue;
		size_t block_size = 512;
		bool want_blksize = false;
		bool want_tsize = false;
		for (size_t i = 2; i + 1 < field_count; i += 2) {
			if (!strcasecmp(fields[i], "blksize")) {
				long value = strtol(fields[i + 1], NULL, 10);
				block_size = value < 1468 ? (size_t)value : 1468;
				want_blksize = true;
			} else if (!strcasecmp(fields[i], "tsize") && !strcmp(fields[i + 1], "0")) {
				want_tsize = true;
			}
		}
		if (block_size < 8)
			continue;
		int peer = socket(AF_INET, SOCK_DGRAM, 0);
		struct sockaddr_in local = {0};
		local.sin_family = AF_INET;
		local.sin_addr.s_addr = address.sin_addr.s_addr;
		if (peer < 0 || bind(peer, (struct sockaddr *)&local, sizeof(local)) != 0 ||
		    connect(peer, (struct sockaddr *)&peer_address, sizeof(peer_address)) != 0) {
			perror("TFTP peer");
			if (peer >= 0)
				close(peer);
			close(listener);
			free(data);
			return 1;
		}
		char error[256] = {0};
		PpuBuffer option_packet;
		ppu_buf_init(&option_packet);
		unsigned char header[2] = {0, 6};
		ppu_buf_append(&option_packet, header, 2);
		if (want_blksize)
			ppu_buf_printf(&option_packet, "blksize%c%zu%c", 0, block_size, 0);
		if (want_tsize)
			ppu_buf_printf(&option_packet, "tsize%c%zu%c", 0, len, 0);
		if (option_packet.len > 2 &&
		    !tftp_send_wait(peer, option_packet.data, option_packet.len, 0, error,
				    sizeof(error))) {
			fprintf(stderr, "%s\n", error);
			ppu_buf_free(&option_packet);
			close(peer);
			close(listener);
			free(data);
			return 1;
		}
		ppu_buf_free(&option_packet);
		size_t offset = 0;
		unsigned int block = 1;
		while (1) {
			size_t chunk = len - offset;
			if (chunk > block_size)
				chunk = block_size;
			PpuBuffer packet;
			ppu_buf_init(&packet);
			unsigned char data_header[4] = {0, 3, (unsigned char)(block >> 8),
							(unsigned char)block};
			ppu_buf_append(&packet, data_header, 4);
			ppu_buf_append(&packet, data + offset, chunk);
			bool ok = tftp_send_wait(peer, packet.data, packet.len, block, error,
						 sizeof(error));
			ppu_buf_free(&packet);
			if (!ok) {
				fprintf(stderr, "%s\n", error);
				close(peer);
				close(listener);
				free(data);
				return 1;
			}
			offset += chunk;
			if (chunk < block_size)
				break;
			block = (block + 1) & 0xffff;
		}
		printf("Transferred %zu bytes.\n", len);
		close(peer);
		close(listener);
		free(data);
		return 0;
	}
	fprintf(stderr, "no matching TFTP request\n");
	close(listener);
	free(data);
	return 1;
}
