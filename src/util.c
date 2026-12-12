// SPDX-License-Identifier: MIT
// Common buffer, file, path, CRC, and SHA-256 implementation.

#define _POSIX_C_SOURCE 200809L
#include "ppu.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

void ppu_buf_init(PpuBuffer *buffer)
{
	buffer->data = NULL;
	buffer->len = 0;
	buffer->cap = 0;
}

void ppu_buf_free(PpuBuffer *buffer)
{
	free(buffer->data);
	ppu_buf_init(buffer);
}

void ppu_buf_reserve(PpuBuffer *buffer, size_t extra)
{
	if (extra > SIZE_MAX - buffer->len - 1)
		abort();
	size_t needed = buffer->len + extra + 1;

	if (needed <= buffer->cap)
		return;
	size_t capacity = buffer->cap ? buffer->cap : 64;

	while (capacity < needed) {
		if (capacity > SIZE_MAX / 2) {
			capacity = needed;
			break;
		}
		capacity *= 2;
	}
	buffer->data = ppu_realloc(buffer->data, capacity);
	buffer->cap = capacity;
}

void ppu_buf_append(PpuBuffer *buffer, const void *data, size_t length)
{
	ppu_buf_reserve(buffer, length);
	if (length)
		memcpy(buffer->data + buffer->len, data, length);
	buffer->len += length;
	buffer->data[buffer->len] = 0;
}

void ppu_buf_puts(PpuBuffer *buffer, const char *text)
{
	if (text)
		ppu_buf_append(buffer, text, strlen(text));
}

void ppu_buf_putc(PpuBuffer *buffer, char character)
{
	ppu_buf_append(buffer, &character, 1);
}

void ppu_buf_printf(PpuBuffer *buffer, const char *format, ...)
{
	va_list arguments;
	va_list copy;

	va_start(arguments, format);
	va_copy(copy, arguments);
	int length = vsnprintf(NULL, 0, format, copy);

	va_end(copy);
	if (length < 0) {
		va_end(arguments);
		return;
	}
	ppu_buf_reserve(buffer, (size_t)length);
	vsnprintf(buffer->data + buffer->len, buffer->cap - buffer->len, format, arguments);
	va_end(arguments);
	buffer->len += (size_t)length;
}

char *ppu_buf_take(PpuBuffer *buffer)
{
	if (!buffer->data)
		return ppu_strdup("");
	char *data = buffer->data;

	ppu_buf_init(buffer);
	return data;
}

void *ppu_malloc(size_t size)
{
	void *pointer = malloc(size ? size : 1);

	if (!pointer)
		abort();
	return pointer;
}

void *ppu_calloc(size_t count, size_t size)
{
	void *pointer = calloc(count ? count : 1, size ? size : 1);

	if (!pointer)
		abort();
	return pointer;
}

void *ppu_realloc(void *pointer, size_t size)
{
	void *resized = realloc(pointer, size ? size : 1);

	if (!resized)
		abort();
	return resized;
}

char *ppu_strdup(const char *text)
{
	size_t length = strlen(text);
	char *copy = ppu_malloc(length + 1);

	memcpy(copy, text, length + 1);
	return copy;
}

char *ppu_read_file(const char *path, size_t *length)
{
	FILE *file = fopen(path, "rb");

	if (!file)
		return NULL;
	if (fseek(file, 0, SEEK_END) != 0) {
		fclose(file);
		return NULL;
	}
	long file_length = ftell(file);

	if (file_length < 0 || fseek(file, 0, SEEK_SET) != 0) {
		fclose(file);
		return NULL;
	}
	char *data = ppu_malloc((size_t)file_length + 1);
	size_t bytes_read = fread(data, 1, (size_t)file_length, file);
	bool read_failed = ferror(file);

	fclose(file);
	if (read_failed || bytes_read != (size_t)file_length) {
		free(data);
		return NULL;
	}
	data[bytes_read] = 0;
	if (length)
		*length = bytes_read;
	return data;
}

int ppu_write_file(const char *path, const void *data, size_t length)
{
	FILE *file = fopen(path, "wb");

	if (!file)
		return -1;
	int written = length ? fwrite(data, 1, length, file) == length : 1;

	if (fclose(file) != 0)
		written = 0;
	return written ? 0 : -1;
}

char *ppu_path_dirname(const char *path)
{
	char *copy = ppu_strdup(path);
	char *slash = strrchr(copy, '/');

	if (!slash) {
		free(copy);
		return ppu_strdup(".");
	}
	if (slash == copy)
		slash[1] = 0;
	else
		*slash = 0;
	return copy;
}

char *ppu_path_join(const char *directory, const char *name)
{
	size_t directory_length = strlen(directory);
	size_t name_length = strlen(name);
	bool has_slash = directory_length && directory[directory_length - 1] == '/';
	char *path = ppu_malloc(directory_length + name_length + (has_slash ? 1 : 2));

	memcpy(path, directory, directory_length);
	size_t position = directory_length;

	if (!has_slash)
		path[position++] = '/';
	memcpy(path + position, name, name_length + 1);
	return path;
}

char *ppu_replace_extension(const char *path, const char *extension)
{
	const char *slash = strrchr(path, '/');
	const char *dot = strrchr(path, '.');

	if (!dot || (slash && dot < slash))
		dot = path + strlen(path);
	size_t base_length = (size_t)(dot - path);
	char *result = ppu_malloc(base_length + strlen(extension) + 1);

	memcpy(result, path, base_length);
	strcpy(result + base_length, extension);
	return result;
}

static bool ppu_path_is_readable(const char *candidate)
{
	return access(candidate, R_OK) == 0;
}

static bool ppu_try_data_file(const char *directory, const char *subdirectory, const char *name,
			      char *resolved, size_t resolved_size)
{
	char *base = subdirectory ? ppu_path_join(directory, subdirectory) : ppu_strdup(directory);
	char *full_path = ppu_path_join(base, name);
	bool found = ppu_path_is_readable(full_path);

	if (found)
		snprintf(resolved, resolved_size, "%s", full_path);
	free(full_path);
	free(base);
	return found;
}

/* The resolved path is process-local and remains valid until the next lookup. */
const char *ppu_data_path(const char *name)
{
	static char resolved_path[4096];
	const char *override = getenv("PPU_DATA");

	if (override && *override) {
		snprintf(resolved_path, sizeof(resolved_path), "%s/%s", override, name);
		return resolved_path;
	}
	char executable[4096];
	bool have_executable = false;
#ifdef __APPLE__
	uint32_t path_size = sizeof(executable);

	have_executable = _NSGetExecutablePath(executable, &path_size) == 0;
#else
	ssize_t path_length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);

	if (path_length > 0) {
		executable[path_length] = 0;
		have_executable = true;
	}
#endif
	if (have_executable) {
		char *directory = ppu_path_dirname(executable);
		char *parent = ppu_path_dirname(directory);
		char *grandparent = ppu_path_dirname(parent);
		bool found = false;

		found = found || ppu_try_data_file(directory, "data", name, resolved_path,
						   sizeof(resolved_path));
		found = found || ppu_try_data_file(directory, NULL, name, resolved_path,
						   sizeof(resolved_path));
		found = found || ppu_try_data_file(parent, "data", name, resolved_path,
						   sizeof(resolved_path));
		found = found || ppu_try_data_file(parent, "share/ppu", name, resolved_path,
						   sizeof(resolved_path));
		found = found || ppu_try_data_file(grandparent, "data", name, resolved_path,
						   sizeof(resolved_path));
		free(grandparent);
		free(parent);
		free(directory);
		if (found)
			return resolved_path;
	}
	if (ppu_try_data_file(".", "data", name, resolved_path, sizeof(resolved_path)))
		return resolved_path;
	snprintf(resolved_path, sizeof(resolved_path), "data/%s", name);
	return resolved_path;
}

uint32_t ppu_crc32(const uint32_t crc, const unsigned char *data, size_t length)
{
	uint32_t value = crc ^ UINT32_C(0xffffffff);

	for (size_t index = 0; index < length; index++) {
		value ^= data[index];
		for (int bit = 0; bit < 8; bit++)
			value = (value >> 1) ^
				(UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(value & 1));
	}
	return value ^ UINT32_C(0xffffffff);
}

/* Compact SHA-256 implementation (FIPS 180-4). */
typedef struct {
	uint32_t state[8];
	uint64_t bits;
	unsigned char block[64];
	size_t used;
} Sha256;

static uint32_t ppu_rotate_right(uint32_t value, unsigned count)
{
	return (value >> count) | (value << (32 - count));
}

static void ppu_sha256_block(Sha256 *context, const unsigned char *block)
{
	static const uint32_t constants[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
		0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
		0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
		0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
		0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
		0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
		0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
		0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
		0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
		0xc67178f2,
	};
	uint32_t schedule[64];

	for (int index = 0; index < 16; index++)
		schedule[index] = ((uint32_t)block[index * 4] << 24) |
				  ((uint32_t)block[index * 4 + 1] << 16) |
				  ((uint32_t)block[index * 4 + 2] << 8) | block[index * 4 + 3];
	for (int index = 16; index < 64; index++) {
		uint32_t sigma0 = ppu_rotate_right(schedule[index - 15], 7) ^
				  ppu_rotate_right(schedule[index - 15], 18) ^
				  (schedule[index - 15] >> 3);
		uint32_t sigma1 = ppu_rotate_right(schedule[index - 2], 17) ^
				  ppu_rotate_right(schedule[index - 2], 19) ^
				  (schedule[index - 2] >> 10);

		schedule[index] = schedule[index - 16] + sigma0 + schedule[index - 7] + sigma1;
	}
	uint32_t state_a = context->state[0];
	uint32_t state_b = context->state[1];
	uint32_t state_c = context->state[2];
	uint32_t state_d = context->state[3];
	uint32_t state_e = context->state[4];
	uint32_t state_f = context->state[5];
	uint32_t state_g = context->state[6];
	uint32_t state_h = context->state[7];

	for (int index = 0; index < 64; index++) {
		uint32_t sum1 = ppu_rotate_right(state_e, 6) ^ ppu_rotate_right(state_e, 11) ^
				ppu_rotate_right(state_e, 25);
		uint32_t choose = (state_e & state_f) ^ ((~state_e) & state_g);
		uint32_t temp1 = state_h + sum1 + choose + constants[index] + schedule[index];
		uint32_t sum0 = ppu_rotate_right(state_a, 2) ^ ppu_rotate_right(state_a, 13) ^
				ppu_rotate_right(state_a, 22);
		uint32_t majority = (state_a & state_b) ^ (state_a & state_c) ^ (state_b & state_c);
		uint32_t temp2 = sum0 + majority;

		state_h = state_g;
		state_g = state_f;
		state_f = state_e;
		state_e = state_d + temp1;
		state_d = state_c;
		state_c = state_b;
		state_b = state_a;
		state_a = temp1 + temp2;
	}
	context->state[0] += state_a;
	context->state[1] += state_b;
	context->state[2] += state_c;
	context->state[3] += state_d;
	context->state[4] += state_e;
	context->state[5] += state_f;
	context->state[6] += state_g;
	context->state[7] += state_h;
}

void ppu_sha256_hex(const unsigned char *data, size_t length, char output[65])
{
	Sha256 context = {{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c,
			   0x1f83d9ab, 0x5be0cd19},
			  0,
			  {0},
			  0};
	uint64_t bit_count = (uint64_t)length * 8;

	while (length >= 64) {
		ppu_sha256_block(&context, data);
		data += 64;
		length -= 64;
	}
	memcpy(context.block, data, length);
	context.block[length] = 0x80;
	context.used = length + 1;
	if (context.used > 56) {
		memset(context.block + context.used, 0, 64 - context.used);
		ppu_sha256_block(&context, context.block);
		context.used = 0;
	}
	memset(context.block + context.used, 0, 56 - context.used);
	for (int index = 0; index < 8; index++)
		context.block[63 - index] = (unsigned char)(bit_count >> (index * 8));
	ppu_sha256_block(&context, context.block);
	static const char hexadecimal[] = "0123456789abcdef";

	for (int index = 0; index < 8; index++)
		for (int byte = 0; byte < 4; byte++) {
			unsigned value = (context.state[index] >> (24 - byte * 8)) & 255;

			output[index * 8 + byte * 2] = hexadecimal[value >> 4];
			output[index * 8 + byte * 2 + 1] = hexadecimal[value & 15];
		}
	output[64] = 0;
}
