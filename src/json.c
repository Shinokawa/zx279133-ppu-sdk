// SPDX-License-Identifier: MIT
// Small JSON parser, DOM, and serializer implementation.

#define _POSIX_C_SOURCE 200809L
#include "ppu.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	const char *cursor;
	char *error;
	size_t error_size;
	int depth;
} Parser;

static void json_error(Parser *parser, const char *fmt, ...)
{
	if (parser->error && !*parser->error) {
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(parser->error, parser->error_size, fmt, ap);
		va_end(ap);
	}
}

static void json_skip_space(Parser *parser)
{
	while (isspace((unsigned char)*parser->cursor))
		parser->cursor++;
}

static PpuJson *json_new_value(PpuJsonType t)
{
	PpuJson *j = ppu_calloc(1, sizeof(*j));
	j->type = t;
	return j;
}

static void json_append_item(PpuJson *j, char *key, PpuJson *item)
{
	j->items = ppu_realloc(j->items, (j->count + 1) * sizeof(*j->items));
	if (j->type == PPU_JSON_OBJECT)
		j->keys = ppu_realloc(j->keys, (j->count + 1) * sizeof(*j->keys));
	if (j->type == PPU_JSON_OBJECT)
		j->keys[j->count] = key;
	j->items[j->count++] = item;
}

static int json_hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static bool json_append_utf8(PpuBuffer *b, unsigned cp)
{
	if (cp <= 0x7f)
		ppu_buf_putc(b, (char)cp);
	else if (cp <= 0x7ff) {
		ppu_buf_putc(b, (char)(0xc0 | (cp >> 6)));
		ppu_buf_putc(b, (char)(0x80 | (cp & 63)));
	} else if (cp <= 0xffff) {
		ppu_buf_putc(b, (char)(0xe0 | (cp >> 12)));
		ppu_buf_putc(b, (char)(0x80 | ((cp >> 6) & 63)));
		ppu_buf_putc(b, (char)(0x80 | (cp & 63)));
	} else if (cp <= 0x10ffff) {
		ppu_buf_putc(b, (char)(0xf0 | (cp >> 18)));
		ppu_buf_putc(b, (char)(0x80 | ((cp >> 12) & 63)));
		ppu_buf_putc(b, (char)(0x80 | ((cp >> 6) & 63)));
		ppu_buf_putc(b, (char)(0x80 | (cp & 63)));
	} else
		return false;
	return true;
}

static char *json_parse_string(Parser *parser)
{
	if (*parser->cursor != '"') {
		json_error(parser, "expected string");
		return NULL;
	}
	parser->cursor++;
	PpuBuffer b;
	ppu_buf_init(&b);
	while (*parser->cursor && *parser->cursor != '"') {
		unsigned char c = (unsigned char)*parser->cursor++;
		if (c < 0x20) {
			json_error(parser, "control character in string");
			ppu_buf_free(&b);
			return NULL;
		}
		if (c != '\\') {
			ppu_buf_putc(&b, (char)c);
			continue;
		}
		if (!*parser->cursor) {
			json_error(parser, "unterminated escape");
			ppu_buf_free(&b);
			return NULL;
		}
		char e = *parser->cursor++;
		switch (e) {
		case '"':
		case '\\':
		case '/':
			ppu_buf_putc(&b, e);
			break;
		case 'b':
			ppu_buf_putc(&b, '\b');
			break;
		case 'f':
			ppu_buf_putc(&b, '\f');
			break;
		case 'n':
			ppu_buf_putc(&b, '\n');
			break;
		case 'r':
			ppu_buf_putc(&b, '\r');
			break;
		case 't':
			ppu_buf_putc(&b, '\t');
			break;
		case 'u': {
			if (strlen(parser->cursor) < 4) {
				json_error(parser, "short unicode escape");
				ppu_buf_free(&b);
				return NULL;
			}
			unsigned cp = 0;
			for (int i = 0; i < 4; i++) {
				int h = json_hex_value(parser->cursor[i]);
				if (h < 0) {
					json_error(parser, "bad unicode escape");
					ppu_buf_free(&b);
					return NULL;
				}
				cp = (cp << 4) | (unsigned)h;
			}
			parser->cursor += 4;
			if (cp >= 0xd800 && cp <= 0xdbff && parser->cursor[0] == '\\' &&
			    parser->cursor[1] == 'u') {
				const char *save = parser->cursor;
				parser->cursor += 2;
				unsigned lo = 0;
				bool ok = strlen(parser->cursor) >= 4;
				for (int i = 0; ok && i < 4; i++) {
					int h = json_hex_value(parser->cursor[i]);
					if (h < 0) {
						ok = false;
						break;
					}
					lo = (lo << 4) | (unsigned)h;
				}
				if (ok && lo >= 0xdc00 && lo <= 0xdfff) {
					parser->cursor += 4;
					cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
				} else
					parser->cursor = save;
			}
			if (!json_append_utf8(&b, cp)) {
				json_error(parser, "invalid unicode code point");
				ppu_buf_free(&b);
				return NULL;
			}
			break;
		}
		default:
			json_error(parser, "invalid escape");
			ppu_buf_free(&b);
			return NULL;
		}
	}
	if (*parser->cursor != '"') {
		json_error(parser, "unterminated string");
		ppu_buf_free(&b);
		return NULL;
	}
	parser->cursor++;
	return ppu_buf_take(&b);
}

static PpuJson *json_parse_value(Parser *parser)
{
	json_skip_space(parser);
	if (++parser->depth > 256) {
		json_error(parser, "JSON nesting too deep");
		parser->depth--;
		return NULL;
	}
	PpuJson *j = NULL;
	if (!strncmp(parser->cursor, "null", 4)) {
		parser->cursor += 4;
		j = json_new_value(PPU_JSON_NULL);
	} else if (!strncmp(parser->cursor, "true", 4)) {
		parser->cursor += 4;
		j = json_new_value(PPU_JSON_BOOL);
		j->boolean = true;
	} else if (!strncmp(parser->cursor, "false", 5)) {
		parser->cursor += 5;
		j = json_new_value(PPU_JSON_BOOL);
	} else if (*parser->cursor == '"') {
		char *s = json_parse_string(parser);
		if (s) {
			j = json_new_value(PPU_JSON_STRING);
			j->text = s;
		}
	} else if (*parser->cursor == '[') {
		parser->cursor++;
		j = json_new_value(PPU_JSON_ARRAY);
		json_skip_space(parser);
		if (*parser->cursor == ']')
			parser->cursor++;
		else
			for (;;) {
				PpuJson *v = json_parse_value(parser);
				if (!v)
					goto fail;
				json_append_item(j, NULL, v);
				json_skip_space(parser);
				if (*parser->cursor == ']') {
					parser->cursor++;
					break;
				}
				if (*parser->cursor != ',') {
					json_error(parser, "expected ',' or ']'");
					goto fail;
				}
				parser->cursor++;
			}
	} else if (*parser->cursor == '{') {
		parser->cursor++;
		j = json_new_value(PPU_JSON_OBJECT);
		json_skip_space(parser);
		if (*parser->cursor == '}')
			parser->cursor++;
		else
			for (;;) {
				json_skip_space(parser);
				char *k = json_parse_string(parser);
				if (!k)
					goto fail;
				json_skip_space(parser);
				if (*parser->cursor != ':') {
					free(k);
					json_error(parser, "expected ':'");
					goto fail;
				}
				parser->cursor++;
				PpuJson *v = json_parse_value(parser);
				if (!v) {
					free(k);
					goto fail;
				}
				json_append_item(j, k, v);
				json_skip_space(parser);
				if (*parser->cursor == '}') {
					parser->cursor++;
					break;
				}
				if (*parser->cursor != ',') {
					json_error(parser, "expected ',' or '}'");
					goto fail;
				}
				parser->cursor++;
			}
	} else {
		const char *start = parser->cursor;
		if (*parser->cursor == '-')
			parser->cursor++;
		if (*parser->cursor == '0')
			parser->cursor++;
		else {
			if (!isdigit((unsigned char)*parser->cursor)) {
				json_error(parser, "invalid value");
				goto done;
			}
			while (isdigit((unsigned char)*parser->cursor))
				parser->cursor++;
		}
		if (*parser->cursor == '.') {
			parser->cursor++;
			if (!isdigit((unsigned char)*parser->cursor)) {
				json_error(parser, "invalid number");
				goto done;
			}
			while (isdigit((unsigned char)*parser->cursor))
				parser->cursor++;
		}
		if (*parser->cursor == 'e' || *parser->cursor == 'E') {
			parser->cursor++;
			if (*parser->cursor == '+' || *parser->cursor == '-')
				parser->cursor++;
			if (!isdigit((unsigned char)*parser->cursor)) {
				json_error(parser, "invalid number");
				goto done;
			}
			while (isdigit((unsigned char)*parser->cursor))
				parser->cursor++;
		}
		size_t n = (size_t)(parser->cursor - start);
		char *tmp = ppu_malloc(n + 1);
		memcpy(tmp, start, n);
		tmp[n] = 0;
		j = json_new_value(PPU_JSON_NUMBER);
		j->number = strtod(tmp, NULL);
		j->text = tmp;
	}
done:
	parser->depth--;
	return j;
fail:
	ppu_json_free(j);
	parser->depth--;
	return NULL;
}

PpuJson *ppu_json_parse(const char *text, char *error, size_t error_size)
{
	if (error && error_size)
		*error = 0;
	Parser parser = {text, error, error_size, 0};
	PpuJson *j = json_parse_value(&parser);
	json_skip_space(&parser);
	if (j && *parser.cursor) {
		json_error(&parser, "trailing JSON data");
		ppu_json_free(j);
		return NULL;
	}
	if (!j && error && !*error)
		snprintf(error, error_size, "invalid JSON");
	return j;
}

void ppu_json_free(PpuJson *j)
{
	if (!j)
		return;
	for (size_t i = 0; i < j->count; i++) {
		if (j->type == PPU_JSON_OBJECT)
			free(j->keys[i]);
		ppu_json_free(j->items[i]);
	}
	free(j->items);
	free(j->keys);
	free(j->text);
	free(j);
}

PpuJson *ppu_json_obj_get(const PpuJson *obj, const char *key)
{
	if (!obj || obj->type != PPU_JSON_OBJECT)
		return NULL;
	for (size_t i = 0; i < obj->count; i++)
		if (!strcmp(obj->keys[i], key))
			return obj->items[i];
	return NULL;
}

const char *ppu_json_string(const PpuJson *j, const char *fallback)
{
	return j && j->type == PPU_JSON_STRING ? j->text : fallback;
}

double ppu_json_number(const PpuJson *j, double fallback)
{
	return j && j->type == PPU_JSON_NUMBER ? j->number : fallback;
}

bool ppu_json_bool(const PpuJson *j, bool fallback)
{
	return j && j->type == PPU_JSON_BOOL ? j->boolean : fallback;
}

static void compact_to(const PpuJson *j, PpuBuffer *b)
{
	switch (j->type) {
	case PPU_JSON_NULL:
		ppu_buf_puts(b, "null");
		break;
	case PPU_JSON_BOOL:
		ppu_buf_puts(b, j->boolean ? "true" : "false");
		break;
	case PPU_JSON_NUMBER:
		ppu_buf_puts(b, j->text ? j->text : "0");
		break;
	case PPU_JSON_STRING: {
		ppu_buf_putc(b, '"');
		for (const unsigned char *p = (const unsigned char *)j->text; *p; p++) {
			switch (*p) {
			case '"':
				ppu_buf_puts(b, "\\\"");
				break;
			case '\\':
				ppu_buf_puts(b, "\\\\");
				break;
			case '\n':
				ppu_buf_puts(b, "\\n");
				break;
			case '\r':
				ppu_buf_puts(b, "\\r");
				break;
			case '\t':
				ppu_buf_puts(b, "\\t");
				break;
			default:
				if (*p < 0x20)
					ppu_buf_printf(b, "\\u%04x", *p);
				else
					ppu_buf_putc(b, (char)*p);
			}
		}
		ppu_buf_putc(b, '"');
		break;
	}
	case PPU_JSON_ARRAY:
	case PPU_JSON_OBJECT:
		ppu_buf_putc(b, j->type == PPU_JSON_ARRAY ? '[' : '{');
		for (size_t i = 0; i < j->count; i++) {
			if (i)
				ppu_buf_putc(b, ',');
			if (j->type == PPU_JSON_OBJECT) {
				PpuBuffer k;
				ppu_buf_init(&k);
				ppu_buf_putc(&k, '"');
				for (const char *p = j->keys[i]; *p; p++) {
					if (*p == '"' || *p == '\\')
						ppu_buf_putc(&k, '\\');
					ppu_buf_putc(&k, *p);
				}
				ppu_buf_putc(&k, '"');
				ppu_buf_append(b, k.data, k.len);
				ppu_buf_free(&k);
				ppu_buf_putc(b, ':');
			}
			compact_to(j->items[i], b);
		}
		ppu_buf_putc(b, j->type == PPU_JSON_ARRAY ? ']' : '}');
		break;
	}
}

char *ppu_json_compact(const PpuJson *j)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	compact_to(j, &b);
	return ppu_buf_take(&b);
}

static void pretty_to(const PpuJson *j, PpuBuffer *b, int depth)
{
	if (j->type != PPU_JSON_ARRAY && j->type != PPU_JSON_OBJECT) {
		compact_to(j, b);
		return;
	}
	bool arr = j->type == PPU_JSON_ARRAY;
	ppu_buf_putc(b, arr ? '[' : '{');
	if (j->count) {
		ppu_buf_putc(b, '\n');
		for (size_t i = 0; i < j->count; i++) {
			for (int k = 0; k < depth + 1; k++)
				ppu_buf_puts(b, "  ");
			if (!arr) {
				PpuBuffer k;
				ppu_buf_init(&k);
				ppu_buf_putc(&k, '"');
				for (const char *p = j->keys[i]; *p; p++) {
					if (*p == '"' || *p == '\\')
						ppu_buf_putc(&k, '\\');
					ppu_buf_putc(&k, *p);
				}
				ppu_buf_putc(&k, '"');
				ppu_buf_append(b, k.data, k.len);
				ppu_buf_free(&k);
				ppu_buf_puts(b, ": ");
			}
			pretty_to(j->items[i], b, depth + 1);
			if (i + 1 < j->count)
				ppu_buf_putc(b, ',');
			ppu_buf_putc(b, '\n');
		}
		for (int k = 0; k < depth; k++)
			ppu_buf_puts(b, "  ");
	}
	ppu_buf_putc(b, arr ? ']' : '}');
}

char *ppu_json_pretty(const PpuJson *j)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	pretty_to(j, &b, 0);
	ppu_buf_putc(&b, '\n');
	return ppu_buf_take(&b);
}

PpuJson *ppu_json_new(PpuJsonType type)
{
	return json_new_value(type);
}

PpuJson *ppu_json_string_new(const char *s)
{
	PpuJson *j = json_new_value(PPU_JSON_STRING);
	j->text = ppu_strdup(s);
	return j;
}

PpuJson *ppu_json_int_new(int64_t n)
{
	PpuJson *j = json_new_value(PPU_JSON_NUMBER);
	char b[64];
	snprintf(b, sizeof(b), "%" PRId64, n);
	j->text = ppu_strdup(b);
	j->number = (double)n;
	return j;
}

PpuJson *ppu_json_bool_new(bool b)
{
	PpuJson *j = json_new_value(PPU_JSON_BOOL);
	j->boolean = b;
	return j;
}

void ppu_json_add(PpuJson *j, const char *key, PpuJson *v)
{
	if (j->type == PPU_JSON_OBJECT && key) {
		for (size_t i = 0; i < j->count; i++) {
			if (!strcmp(j->keys[i], key)) {
				ppu_json_free(j->items[i]);
				j->items[i] = v;
				return;
			}
		}
	}
	json_append_item(j, key ? ppu_strdup(key) : NULL, v);
}

static int cmp_json_key(const void *a, const void *b)
{
	const PpuJson *const *x = a;
	const PpuJson *const *y = b;
	return strcmp((*x)->text, (*y)->text);
}

void ppu_json_sort(PpuJson *j)
{
	if (!j)
		return;
	if (j->type == PPU_JSON_OBJECT) {
		PpuJson **items = ppu_malloc(j->count * sizeof(*items));
		for (size_t i = 0; i < j->count; i++)
			items[i] = ppu_json_string_new(j->keys[i]);
		qsort(items, j->count, sizeof(*items), cmp_json_key);
		char **keys = ppu_malloc(j->count * sizeof(*keys));
		PpuJson **vals = ppu_malloc(j->count * sizeof(*vals));
		for (size_t i = 0; i < j->count; i++) {
			keys[i] = items[i]->text;
			items[i]->text = NULL;
			for (size_t k = 0; k < j->count; k++)
				if (!strcmp(j->keys[k], keys[i])) {
					vals[i] = j->items[k];
					break;
				}
			ppu_json_free(items[i]);
		}
		for (size_t i = 0; i < j->count; i++) {
			free(j->keys[i]);
			j->keys[i] = keys[i];
			j->items[i] = vals[i];
		}
		free(items);
		free(keys);
		free(vals);
	}
	for (size_t i = 0; i < j->count; i++)
		ppu_json_sort(j->items[i]);
}

PpuJson *ppu_json_copy(const PpuJson *value)
{
	if (!value)
		return NULL;

	char *text = ppu_json_compact(value);
	PpuJson *copy = ppu_json_parse(text, NULL, 0);

	free(text);
	return copy;
}
