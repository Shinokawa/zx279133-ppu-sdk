// SPDX-License-Identifier: MIT
// Framed debugfs command batches over one SSH process.

#define _POSIX_C_SOURCE 200809L
#include "sdk.h"
#include "process.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double now_sec(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static char *shell_quote(const char *s)
{
	bool safe = *s != 0;
	for (const char *p = s; *p; p++) {
		if (!isalnum((unsigned char)*p) && !strchr("_@%+=:,./-", *p))
			safe = false;
	}
	if (safe)
		return ppu_strdup(s);
	PpuBuffer b;
	ppu_buf_init(&b);
	ppu_buf_putc(&b, '\'');
	for (const char *p = s; *p; p++) {
		if (*p == '\'')
			ppu_buf_puts(&b, "'\\''");
		else
			ppu_buf_putc(&b, *p);
	}
	ppu_buf_putc(&b, '\'');
	return ppu_buf_take(&b);
}

char *ppu_lab_build_batch_script(const char **commands, size_t count, const char *debugfs,
				 char *err, size_t es)
{
	if (!count) {
		snprintf(err, es, "a batch must contain at least one command");
		return NULL;
	}
	if (!debugfs || !*debugfs || strchr(debugfs, '\n') || strchr(debugfs, '\r')) {
		snprintf(err, es, "debugfs path must be one non-empty line");
		return NULL;
	}
	char *path = shell_quote(debugfs);
	PpuBuffer b;
	ppu_buf_init(&b);
	ppu_buf_puts(&b, "#!/bin/sh\n");
	for (size_t i = 0; i < count; i++) {
		const char *c = commands[i];
		size_t len = strlen(c);
		if (!len || len >= 192 || strchr(c, '\n') || strchr(c, '\r')) {
			snprintf(err, es, "command must be at most 191 bytes");
			ppu_buf_free(&b);
			free(path);
			return NULL;
		}
		char *q = shell_quote(c);
		ppu_buf_printf(
			&b,
			"printf '%%s' %s > %s\nrc=$?\necho \"@@rc=$rc\"\ncat %s\necho \"@@end\"\n",
			q, path, path);
		free(q);
	}
	free(path);
	return ppu_buf_take(&b);
}

/* Close whichever pipe ends were opened before a setup failure. */
static void close_pipes(int in[2], int out[2], int e[2])
{
	int *ends[3] = {in, out, e};
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 2; j++)
			if (ends[i][j] >= 0)
				close(ends[i][j]);
}

bool ppu_process_run(char *const argv[], const char *input, char **output, char **error_output,
		     int *status, double timeout, char *err, size_t es)
{
	int in[2] = {-1, -1};
	int out[2] = {-1, -1};
	int e[2] = {-1, -1};
	if (pipe(in) || pipe(out) || pipe(e)) {
		snprintf(err, es, "pipe failed");
		close_pipes(in, out, e);
		return false;
	}
	pid_t pid = fork();
	if (pid < 0) {
		snprintf(err, es, "fork failed");
		close_pipes(in, out, e);
		return false;
	}
	if (!pid) {
		dup2(in[0], STDIN_FILENO);
		dup2(out[1], STDOUT_FILENO);
		dup2(e[1], STDERR_FILENO);
		close(in[0]);
		close(in[1]);
		close(out[0]);
		close(out[1]);
		close(e[0]);
		close(e[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(in[0]);
	close(out[1]);
	close(e[1]);
	fcntl(in[1], F_SETFL, O_NONBLOCK);
	fcntl(out[0], F_SETFL, O_NONBLOCK);
	fcntl(e[0], F_SETFL, O_NONBLOCK);
	PpuBuffer ob;
	PpuBuffer eb;
	ppu_buf_init(&ob);
	ppu_buf_init(&eb);
	size_t sent = 0;
	size_t ilen = strlen(input);
	double deadline = now_sec() + timeout;
	int child_status = 0;
	bool done = false;
	while (!done) {
		struct pollfd p[3] = {{in[1], POLLOUT, 0}, {out[0], POLLIN, 0}, {e[0], POLLIN, 0}};
		int rc = poll(p, 3, 50);
		if (rc < 0 && errno != EINTR)
			break;
		if (p[0].revents & POLLOUT) {
			ssize_t n = write(in[1], input + sent, ilen - sent);
			if (n > 0)
				sent += (size_t)n;
			else if (n < 0 && errno != EAGAIN && errno != EINTR)
				close(in[1]);
			if (sent == ilen)
				close(in[1]);
		}
		char buf[4096];
		if (p[1].revents & (POLLIN | POLLHUP)) {
			ssize_t n = read(out[0], buf, sizeof(buf));
			if (n > 0)
				ppu_buf_append(&ob, buf, (size_t)n);
			else if (n == 0)
				close(out[0]);
		}
		if (p[2].revents & (POLLIN | POLLHUP)) {
			ssize_t n = read(e[0], buf, sizeof(buf));
			if (n > 0)
				ppu_buf_append(&eb, buf, (size_t)n);
			else if (n == 0)
				close(e[0]);
		}
		pid_t w = waitpid(pid, &child_status, WNOHANG);
		if (w == pid)
			done = true;
		if (now_sec() > deadline) {
			kill(pid, SIGKILL);
			waitpid(pid, &child_status, 0);
			snprintf(err, es, "SSH batch timed out after %gs", timeout);
			done = true;
		}
	}
	close(in[1]);
	close(out[0]);
	close(e[0]);
	*output = ppu_buf_take(&ob);
	*error_output = ppu_buf_take(&eb);
	*status = child_status;
	if (!err[0] && child_status)
		snprintf(err, es, "SSH batch failed with status %d", child_status);
	return true;
}

static const char *expected_first(const char *op)
{
	if (!strcmp(op, "info"))
		return "firmware_crc=";
	if (!strcmp(op, "dump"))
		return "pc=";
	if (!strcmp(op, "regs"))
		return "s=";
	if (!strcmp(op, "clear"))
		return "cleared";
	if (!strcmp(op, "release"))
		return "released";
	if (!strcmp(op, "wblock"))
		return "wblock";
	if (!strcmp(op, "context"))
		return "me=";
	if (!strcmp(op, "run"))
		return "run";
	if (!strcmp(op, "trace"))
		return "trace";
	if (!strcmp(op, "attach"))
		return "attach";
	if (!strcmp(op, "renew"))
		return "renew";
	if (!strcmp(op, "detach"))
		return "detach";
	if (!strcmp(op, "resume"))
		return "resume";
	return NULL;
}

bool ppu_lab_parse_batch(const char *out, const char **commands, size_t count, PpuLabBatch *b,
			 char *err, size_t es)
{
	char *op = NULL;
	char *first = NULL;
	memset(b, 0, sizeof(*b));
	if (!count) {
		snprintf(err, es, "a batch must contain at least one command");
		return false;
	}
	char **lines = NULL;
	size_t nl = 0;
	size_t cap = 0;
	char *copy = ppu_strdup(out);
	char *cursor = copy;
	while (1) {
		char *newline = strchr(cursor, '\n');
		if (newline)
			*newline = 0;
		if (nl == cap) {
			cap = cap ? cap * 2 : 32;
			lines = ppu_realloc(lines, cap * sizeof(*lines));
		}
		lines[nl++] = cursor;
		if (!newline)
			break;
		cursor = newline + 1;
	}
	if (nl && !*lines[nl - 1])
		nl--;
	size_t idx = 0;
	int first_op = 0;
	int first_errno = 0;
	bool have_error = false;
	char first_msg[PPU_ERROR_SIZE] = {0};
	for (size_t ci = 0; ci < count; ci++) {
		const char *cmd = commands[ci];
		if (idx >= nl || strncmp(lines[idx], "@@rc=", 5) ||
		    strspn(lines[idx] + 5, "0123456789") != strlen(lines[idx] + 5)) {
			snprintf(err, es, "missing @@rc frame for command '%s'", cmd);
			goto bad;
		}
		int rc = atoi(lines[idx++] + 5);
		if (rc != 0 && rc != 1) {
			snprintf(err, es, "invalid shell frame rc");
			goto bad;
		}
		size_t start = idx;
		while (idx < nl && strcmp(lines[idx], "@@end")) {
			if (!strncmp(lines[idx], "@@rc=", 5)) {
				snprintf(err, es, "missing @@end frame for command '%s'", cmd);
				goto bad;
			}
			idx++;
		}
		if (idx >= nl) {
			snprintf(err, es, "missing @@end frame for command '%s'", cmd);
			goto bad;
		}
		if (idx == start) {
			snprintf(err, es, "empty result for command '%s'", cmd);
			goto bad;
		}
		idx++;
		op = ppu_strdup(cmd);
		char *sp = strpbrk(op, " \t");
		if (sp)
			*sp = 0;
		first = ppu_strdup(lines[start]);
		sp = strpbrk(first, " \t");
		if (sp)
			*sp = 0;
		if (!strcmp(first, "error")) {
			int erc;
			int eop_ok = 0;
			char eop[64] = {0};
			if (idx - start != 2 ||
			    sscanf(lines[start], "error op=%63s rc=%d%n", eop, &erc, &eop_ok) !=
				    2 ||
			    lines[start][eop_ok] || erc >= 0 || rc != 1) {
				snprintf(err, es, "malformed error result");
				goto bad;
			}
			if (strcmp(eop, op)) {
				snprintf(err, es, "error op '%s' does not match command '%s'", eop,
					 cmd);
				goto bad;
			}
			if (!have_error) {
				have_error = true;
				first_op = erc;
				first_errno = -erc;
				snprintf(first_msg, sizeof(first_msg),
					 "PPU command '%s' failed: op=%s rc=%d errno=%d", cmd, eop,
					 erc, -erc);
			}
		} else {
			const char *expected = expected_first(op);
			if (!strcmp(op, "peek")) {
				if (strlen(first) != 14 || first[5] != '=' ||
				    strspn(first, "0123456789abcdefABCDEF") != 5 ||
				    strspn(first + 6, "0123456789abcdefABCDEF") != 8) {
					snprintf(err, es,
						 "result for '%s' starts with invalid peek data "
						 "'%s'",
						 cmd, first);
					goto bad;
				}
			} else if (!strcmp(op, "trace")) {
				if (!strcmp(first, "rc=0") && idx - start > 2) {
					/* Skip the leading "rc=0" line of a captured trace. */
					free(first);
					first = ppu_strdup(lines[start + 1]);
					sp = strpbrk(first, " \t");
					if (sp)
						*sp = 0;
				}
				if (strcmp(first, "trace") && strcmp(first, "end")) {
					snprintf(err, es,
						 "result for '%s' starts with '%s', expected "
						 "'trace'",
						 cmd, first);
					goto bad;
				}
			} else if (!expected) {
				snprintf(err, es, "unsupported command operation '%s'", op);
				goto bad;
			} else if ((expected[strlen(expected) - 1] == '=')
					   ? strncmp(first, expected, strlen(expected))
					   : strcmp(first, expected)) {
				snprintf(err, es, "result for '%s' starts with '%s', expected '%s'",
					 cmd, first, expected);
				goto bad;
			}
			if (rc != 0 && strcmp(op, "run") && strcmp(op, "attach") &&
			    strcmp(op, "detach") && strcmp(op, "resume") && strcmp(op, "trace")) {
				snprintf(err, es,
					 "non-detailed command failed without an error line");
				goto bad;
			}
		}
		PpuBuffer body;
		ppu_buf_init(&body);
		for (size_t k = start; k < idx - 1; k++) {
			if (k > start)
				ppu_buf_putc(&body, '\n');
			ppu_buf_puts(&body, lines[k]);
		}
		if (!b->items)
			b->items = ppu_malloc((b->count + 1) * sizeof(*b->items));
		else
			b->items = ppu_realloc(b->items, (b->count + 1) * sizeof(*b->items));
		b->items[b->count++] =
			(PpuLabCommandResult){ppu_strdup(cmd), rc, ppu_buf_take(&body)};
		free(op);
		free(first);
		op = NULL;
		first = NULL;
	}
	if (idx != nl) {
		snprintf(err, es, "unexpected trailing output");
		goto bad;
	}
	free(lines);
	free(copy);
	if (have_error) {
		snprintf(err, es, "%s", first_msg);
		b->error_op = first_op;
		b->error_errno = first_errno;
		return false;
	}
	return true;
bad:
	free(op);
	free(first);
	free(lines);
	free(copy);
	ppu_lab_batch_free(b);
	return false;
}
