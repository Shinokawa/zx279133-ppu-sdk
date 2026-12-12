// SPDX-License-Identifier: MIT
// PPU Lab program loading and paced marker traffic.

#define _POSIX_C_SOURCE 200809L
#include "sdk_internal.h"
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

pid_t ppu_lab_traffic_start(const char *host)
{
	pid_t p = fork();
	if (p)
		return p;
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in a = {0};
	a.sin_family = AF_INET;
	a.sin_port = htons(9);
	a.sin_addr.s_addr = inet_addr(host);
	uint64_t counter = 0;
	struct timespec next;
	clock_gettime(CLOCK_MONOTONIC, &next);
	while (1) {
		unsigned char payload[13];
		memcpy(payload, "SGLAB", 5);
		for (int i = 0; i < 8; i++)
			payload[5 + i] = (unsigned char)(counter >> (56 - 8 * i));
		sendto(fd, payload, sizeof(payload), 0, (struct sockaddr *)&a, sizeof(a));
		counter++;
		next.tv_nsec += 5000000;
		if (next.tv_nsec >= 1000000000) {
			next.tv_sec++;
			next.tv_nsec -= 1000000000;
		}
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (next.tv_sec < now.tv_sec ||
		    (next.tv_sec == now.tv_sec && next.tv_nsec < now.tv_nsec))
			next = now;
		struct timespec delay = {next.tv_sec - now.tv_sec, next.tv_nsec - now.tv_nsec};
		if (delay.tv_nsec < 0) {
			delay.tv_sec--;
			delay.tv_nsec += 1000000000;
		}
		nanosleep(&delay, NULL);
	}
	return 0;
}

void ppu_lab_traffic_stop(pid_t p)
{
	if (p > 0) {
		kill(p, SIGTERM);
		waitpid(p, NULL, 0);
	}
}

static int cmp_block(const void *a, const void *b)
{
	const PpuLabBlock *x = a;
	const PpuLabBlock *y = b;
	return x->pc < y->pc ? -1 : x->pc > y->pc;
}

bool ppu_lab_load_words(PpuLab *l, const uint64_t *pcs, const uint64_t *words, size_t count,
			PpuLabLoad *out, char *err, size_t es)
{
	memset(out, 0, sizeof(*out));
	PpuLabInfo *info = &l->info;
	for (size_t i = 0; i < count; i++) {
		if (pcs[i] < (uint64_t)info->program[0] || pcs[i] > (uint64_t)info->program[1]) {
			snprintf(err, es, "PC %" PRIu64 " is outside the program area %d-%d",
				 pcs[i], info->program[0], info->program[1]);
			return false;
		}
		if (words[i] > PPU_WORD_MASK) {
			snprintf(err, es, "word at PC %" PRIu64 " must fit in 59 bits", pcs[i]);
			return false;
		}
	}
	if (!count)
		return true;
	PpuLabBlock *blocks = ppu_calloc(count, sizeof(*blocks));
	size_t nb = 0;
	for (size_t i = 0; i < count; i++) {
		int base = (int)(pcs[i] & ~UINT64_C(3));
		size_t k;
		for (k = 0; k < nb; k++)
			if (blocks[k].pc == base)
				break;
		if (k == nb) {
			blocks[nb].pc = base;
			for (int j = 0; j < 4; j++)
				blocks[nb].words[j] = info->trap;
			nb++;
		}
		blocks[k].words[pcs[i] & 3] = words[i];
	}
	qsort(blocks, nb, sizeof(*blocks), cmp_block);
	char **cmds = ppu_malloc(nb * 2 * sizeof(char *));
	for (size_t i = 0; i < nb; i++) {
		PpuBuffer b;
		ppu_buf_init(&b);
		ppu_buf_printf(&b, "wblock %d ", blocks[i].pc);
		for (int j = 0; j < 4; j++)
			ppu_buf_printf(&b, "%s%016" PRIx64, j ? " " : "", blocks[i].words[j]);
		cmds[i] = ppu_buf_take(&b);
		PpuBuffer d;
		ppu_buf_init(&d);
		ppu_buf_printf(&d, "dump %d 4", blocks[i].pc);
		cmds[nb + i] = ppu_buf_take(&d);
	}
	PpuLabBatch batch;
	if (!ppu_lab_batch(l, (const char **)cmds, nb * 2, &batch, err, es)) {
		for (size_t i = 0; i < nb * 2; i++)
			free(cmds[i]);
		free(cmds);
		free(blocks);
		return false;
	}
	for (size_t i = 0; i < nb; i++) {
		PpuLabBlock *rb = NULL;
		size_t rn = 0;
		if (!ppu_lab_parse_dump(batch.items[i].output, blocks[i].pc, 4, &rb, &rn, err,
					es) ||
		    rn != 1 || rb[0].pc != blocks[i].pc ||
		    memcmp(rb[0].words, blocks[i].words, sizeof(blocks[i].words))) {
			snprintf(err, es, "wblock response mismatch at PC %d", blocks[i].pc);
			free(rb);
			ppu_lab_batch_free(&batch);
			for (size_t k = 0; k < nb * 2; k++)
				free(cmds[k]);
			free(cmds);
			free(blocks);
			return false;
		}
		free(rb);
		PpuLabBlock *db = NULL;
		size_t dn = 0;
		if (!ppu_lab_parse_dump(batch.items[nb + i].output, blocks[i].pc, 4, &db, &dn, err,
					es) ||
		    dn != 1 || memcmp(db[0].words, blocks[i].words, sizeof(blocks[i].words))) {
			snprintf(err, es, "load verification failed at PC %d", blocks[i].pc);
			free(db);
			ppu_lab_batch_free(&batch);
			for (size_t k = 0; k < nb * 2; k++)
				free(cmds[k]);
			free(cmds);
			free(blocks);
			return false;
		}
		free(db);
	}
	ppu_lab_batch_free(&batch);
	for (size_t i = 0; i < nb * 2; i++)
		free(cmds[i]);
	free(cmds);
	out->blocks = blocks;
	out->count = nb;
	return true;
}
