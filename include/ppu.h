// SPDX-License-Identifier: MIT
// Common buffers, filesystem helpers, hashes, and the JSON DOM.

#ifndef PPU_H
#define PPU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PPU_VERSION    "1.0"
#define PPU_WORD_LIMIT (UINT64_C(1) << 59)
#define PPU_WORD_MASK  (PPU_WORD_LIMIT - 1)
#define PPU_TRAP_WORD  UINT64_C(0x0080000017D80000)
#define PPU_NOP_WORD   UINT64_C(0)
#define PPU_IDLE_WORD  UINT64_C(0x0018000000000040)
#define PPU_RET_WORD   UINT64_C(0x0508000800000520)
#define PPU_ERROR_SIZE 1024

typedef struct {
	char *data;
	size_t len;
	size_t cap;
} PpuBuffer;

/* Initialize an empty growable buffer. */
void ppu_buf_init(PpuBuffer *buffer);

/* The buffer contents as a C string; an untouched buffer reads as "". */
static inline const char *ppu_buf_cstr(const PpuBuffer *buffer)
{
	return buffer->data ? buffer->data : "";
}

/* Release a growable buffer and reset it to empty. */
void ppu_buf_free(PpuBuffer *buffer);
/* Ensure capacity for additional bytes plus a trailing NUL. */
void ppu_buf_reserve(PpuBuffer *buffer, size_t extra);
/* Append raw bytes to a buffer. */
void ppu_buf_append(PpuBuffer *buffer, const void *data, size_t length);
/* Append a NUL-terminated string to a buffer. */
void ppu_buf_puts(PpuBuffer *buffer, const char *text);
/* Append one character to a buffer. */
void ppu_buf_putc(PpuBuffer *buffer, char character);
/* Append printf-formatted text to a buffer. */
void ppu_buf_printf(PpuBuffer *buffer, const char *format, ...);
/* Detach and return the buffer's NUL-terminated storage. */
char *ppu_buf_take(PpuBuffer *buffer);

/* Duplicate a string with checked allocation. */
char *ppu_strdup(const char *text);
/* Allocate zero or more bytes with checked allocation. */
void *ppu_malloc(size_t size);
/* Allocate an array with checked allocation. */
void *ppu_calloc(size_t count, size_t size);
/* Resize an allocation with checked allocation. */
void *ppu_realloc(void *pointer, size_t size);
/* Read an entire file and return a NUL-terminated buffer. */
char *ppu_read_file(const char *path, size_t *length);
/* Write an entire file, returning zero on success. */
int ppu_write_file(const char *path, const void *data, size_t length);
/* Return a newly allocated directory portion of a path. */
char *ppu_path_dirname(const char *path);
/* Join two path components with one slash. */
char *ppu_path_join(const char *directory, const char *name);
/* Replace the final filename extension. */
char *ppu_replace_extension(const char *path, const char *extension);
/* Resolve a data file for installed and build-tree layouts. */
const char *ppu_data_path(const char *name);
/* Update an IEEE CRC-32 value. */
uint32_t ppu_crc32(uint32_t crc, const unsigned char *data, size_t length);
/* Compute lowercase hexadecimal SHA-256. */
void ppu_sha256_hex(const unsigned char *data, size_t length, char output[65]);

typedef enum {
	PPU_JSON_NULL,
	PPU_JSON_BOOL,
	PPU_JSON_NUMBER,
	PPU_JSON_STRING,
	PPU_JSON_ARRAY,
	PPU_JSON_OBJECT
} PpuJsonType;

typedef struct PpuJson PpuJson;

struct PpuJson {
	PpuJsonType type;
	char *text;
	double number;
	bool boolean;
	PpuJson **items;
	char **keys;
	size_t count;
};

/* Parse a JSON document into a DOM. */
PpuJson *ppu_json_parse(const char *text, char *error, size_t error_size);
/* Recursively free a JSON DOM. */
void ppu_json_free(PpuJson *value);
/* Look up the first object member with a key. */
PpuJson *ppu_json_obj_get(const PpuJson *object, const char *key);
/* Return a string member or a fallback. */
const char *ppu_json_string(const PpuJson *value, const char *fallback);
/* Return a numeric member or a fallback. */
double ppu_json_number(const PpuJson *value, double fallback);
/* Return a boolean member or a fallback. */
bool ppu_json_bool(const PpuJson *value, bool fallback);
/* Serialize a JSON DOM without insignificant whitespace. */
char *ppu_json_compact(const PpuJson *value);
/* Deep copy of a JSON value (NULL stays NULL). */
PpuJson *ppu_json_copy(const PpuJson *value);
/* Serialize a JSON DOM with two-space indentation. */
char *ppu_json_pretty(const PpuJson *value);
/* Allocate an empty JSON value of a requested type. */
PpuJson *ppu_json_new(PpuJsonType type);
/* Allocate a JSON string value. */
PpuJson *ppu_json_string_new(const char *text);
/* Allocate a JSON integer value. */
PpuJson *ppu_json_int_new(int64_t number);
/* Allocate a JSON boolean value. */
PpuJson *ppu_json_bool_new(bool boolean);
/* Append an array item or object member, taking ownership of value. */
void ppu_json_add(PpuJson *container, const char *key, PpuJson *value);
/* Recursively sort object members by key. */
void ppu_json_sort(PpuJson *value);

/* Compare ASCII strings without case sensitivity. */
static inline bool ppu_str_ieq(const char *left, const char *right)
{
	while (*left && *right) {
		char a = *left++;
		char b = *right++;

		if (a >= 'A' && a <= 'Z')
			a = (char)(a + ('a' - 'A'));
		if (b >= 'A' && b <= 'Z')
			b = (char)(b + ('a' - 'A'));
		if (a != b)
			return false;
	}
	return *left == *right;
}

#endif
