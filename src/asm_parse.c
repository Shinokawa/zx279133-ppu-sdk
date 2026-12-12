// SPDX-License-Identifier: MIT
// Assembler operand, register, field, and offset parsers.

#define _POSIX_C_SOURCE 200809L
#include "asm_internal.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool ppu_asm_error_once(char *e, size_t n, const char *fmt, ...)
{
	if (e && n) {
		if (*e)
			return false;
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(e, n, fmt, ap);
		va_end(ap);
	}
	return false;
}

char *ppu_asm_trim(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	return s;
}

static bool ascii_case_equal(const char *a, const char *b)
{
	return ppu_str_ieq(a, b);
}

bool ppu_asm_is_identifier(const char *s)
{
	if (!isalpha((unsigned char)*s) && *s != '_')
		return false;
	for (s++; *s; s++)
		if (!isalnum((unsigned char)*s) && *s != '_')
			return false;
	return true;
}

bool ppu_asm_parse_i64(const char *value, int64_t *out)
{
	char *s = ppu_strdup(value);
	char *p = s;
	while (isspace((unsigned char)*p))
		p++;
	bool neg = false;
	if (*p == '+' || *p == '-') {
		neg = *p == '-';
		p++;
	}
	int base = 10;
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
		base = 2;
		p += 2;
	} else if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
		base = 8;
		p += 2;
	}
	if (!*p) {
		free(s);
		return false;
	}
	PpuBuffer clean;
	ppu_buf_init(&clean);
	for (; *p; p++)
		if (*p != '_')
			ppu_buf_putc(&clean, *p);
	if (!clean.len) {
		free(s);
		ppu_buf_free(&clean);
		return false;
	}
	char *end = NULL;
	errno = 0;
	unsigned long long v = strtoull(ppu_buf_cstr(&clean), &end, base);
	bool ok = !errno && end && *end == 0;
	free(s);
	ppu_buf_free(&clean);
	if (!ok)
		return false;
	if (neg) {
		if (v > UINT64_C(9223372036854775808))
			return false;
		*out = -(int64_t)v;
	} else {
		if (v > UINT64_C(9223372036854775807))
			return false;
		*out = (int64_t)v;
	}
	return true;
}

bool ppu_asm_parse_integer(const char *v, const char *what, int64_t *out, char *err, size_t es)
{
	if (!ppu_asm_parse_i64(v, out))
		return ppu_asm_error_once(err, es, "invalid %s '%s'", what, v);
	return true;
}

bool ppu_asm_parse_boolean(const char *v, bool *out, char *err, size_t es)
{
	char *s = ppu_strdup(v);
	char *t = ppu_asm_trim(s);
	if (ascii_case_equal(t, "1") || ascii_case_equal(t, "true") || ascii_case_equal(t, "yes") ||
	    ascii_case_equal(t, "one"))
		*out = true;
	else if (ascii_case_equal(t, "0") || ascii_case_equal(t, "false") ||
		 ascii_case_equal(t, "no") || ascii_case_equal(t, "zero"))
		*out = false;
	else {
		free(s);
		return ppu_asm_error_once(err, es, "invalid boolean '%s'; use 0/1 or false/true",
					  v);
	}
	free(s);
	return true;
}

static void string_vector_push(char ***v, size_t *n, size_t *cap, char *s)
{
	if (*n == *cap) {
		*cap = *cap ? *cap * 2 : 8;
		*v = ppu_realloc(*v, *cap * sizeof(**v));
	}
	(*v)[(*n)++] = s;
}

bool ppu_asm_split_operands(const char *text, char ***out, size_t *count, char *err, size_t es)
{
	*out = NULL;
	*count = 0;
	size_t cap = 0;
	char *probe = ppu_strdup(text);
	bool empty = !*ppu_asm_trim(probe);
	free(probe);
	if (empty)
		return true;
	char *s = ppu_strdup(text);
	int depth = 0;
	PpuBuffer b;
	ppu_buf_init(&b);
	for (char *p = s; *p; p++) {
		if (*p == '[' || *p == '(')
			depth++;
		else if (*p == ']' || *p == ')') {
			depth--;
			if (depth < 0) {
				ppu_asm_error_once(err, es, "unbalanced operand delimiters in '%s'",
						   text);
				goto bad;
			}
		}
		if (*p == ',' && depth == 0) {
			char *item = ppu_strdup(ppu_asm_trim(b.data ? b.data : ""));
			char *t = ppu_asm_trim(item);
			if (!*t) {
				free(item);
				ppu_asm_error_once(err, es, "empty operand in '%s'", text);
				goto bad;
			}
			string_vector_push(out, count, &cap, t);
			ppu_buf_free(&b);
			ppu_buf_init(&b);
		} else
			ppu_buf_putc(&b, *p);
	}
	if (depth) {
		ppu_asm_error_once(err, es, "unbalanced operand delimiters in '%s'", text);
		goto bad;
	}
	{
		char *item = ppu_strdup(ppu_asm_trim(b.data ? b.data : ""));
		char *t = ppu_asm_trim(item);
		if (!*t) {
			free(item);
			ppu_asm_error_once(err, es, "empty operand in '%s'", text);
			goto bad;
		}
		string_vector_push(out, count, &cap, t);
	}
	ppu_buf_free(&b);
	free(s);
	return true;
bad:
	ppu_buf_free(&b);
	free(s);
	for (size_t i = 0; i < *count; i++)
		free((*out)[i]);
	free(*out);
	*out = NULL;
	*count = 0;
	return false;
}

void ppu_asm_free_operands(char **v, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

bool ppu_asm_split_named(char **ops, size_t n, const char *const *allowed, size_t na, char ***pos,
			 size_t *np, char **keys, char **vals, size_t *nn, char *err, size_t es)
{
	*pos = NULL;
	*np = 0;
	*nn = 0;
	size_t pc = 0;
	char *copy = NULL;
	for (size_t i = 0; i < n; i++) {
		copy = ppu_strdup(ops[i]);
		char *eq = strchr(copy, '=');
		if (!eq) {
			free(copy);
			string_vector_push(pos, np, &pc, ppu_strdup(ops[i]));
			continue;
		}
		*eq = 0;
		char *k = ppu_asm_trim(copy);
		if (!ppu_asm_is_identifier(k)) {
			free(copy);
			string_vector_push(pos, np, &pc, ppu_strdup(ops[i]));
			continue;
		}
		char *v = ppu_asm_trim(eq + 1);
		bool ok = false;
		for (size_t j = 0; j < na; j++)
			if (ascii_case_equal(k, allowed[j]))
				ok = true;
		if (!ok) {
			ppu_asm_error_once(err, es, "unknown named operand '%s'", k);
			goto bad;
		}
		for (size_t j = 0; j < *nn; j++)
			if (!strcmp(keys[j], k)) {
				ppu_asm_error_once(err, es, "duplicate named operand '%s'", k);
				goto bad;
			}
		keys[*nn] = ppu_strdup(k);
		vals[*nn] = ppu_strdup(v);
		(*nn)++;
		free(copy);
		if (*nn >= 16) {
			ppu_asm_error_once(err, es, "too many named operands");
			goto bad;
		}
	}
	return true;
bad:
	free(copy);
	ppu_asm_free_operands(*pos, *np);
	ppu_asm_free_named(keys, vals, *nn);
	*pos = NULL;
	*np = 0;
	*nn = 0;
	return false;
}

void ppu_asm_free_named(char **keys, char **vals, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		free(keys[i]);
		free(vals[i]);
	}
}

bool ppu_asm_parse_register(const char *value, uint64_t *out, char *err, size_t es)
{
	char *s = ppu_strdup(value);
	char *t = ppu_asm_trim(s);
	const char *p = t;
	int add = 0;
	bool spr = false;
	if (!strncasecmp(p, "SPR[", 4)) {
		spr = true;
		p += 4;
	} else if (!strncasecmp(p, "RES[", 4)) {
		add = 32;
		p += 4;
	} else if ((p[0] == 'r' || p[0] == 'R') && isdigit((unsigned char)p[1])) {
		p++;
	} else if (!strncasecmp(p, "r[", 2)) {
		p += 2;
	} else {
		free(s);
		return ppu_asm_error_once(
			err, es, "invalid register '%s'; use SPR[n], rN, or RES[n]", value);
	}
	char *end;
	long v = strtol(p, &end, 10);
	if (end == p || v < 0) {
		free(s);
		return ppu_asm_error_once(
			err, es, "invalid register '%s'; use SPR[n], rN, or RES[n]", value);
	}
	if (*p && *end && !(end[0] == ']' && end[1] == 0)) {
		free(s);
		return ppu_asm_error_once(
			err, es, "invalid register '%s'; use SPR[n], rN, or RES[n]", value);
	}
	if (spr && v >= 32) {
		free(s);
		return ppu_asm_error_once(err, es, "register SPR index %ld out of range 0..31", v);
	}
	v += add;
	if (v >= 64) {
		free(s);
		return ppu_asm_error_once(err, es, "register index %ld out of range 0..63", v);
	}
	*out = (uint64_t)v;
	free(s);
	return true;
}

bool ppu_asm_parse_destination_register(const char *v, uint64_t *out, char *err, size_t es)
{
	if (!ppu_asm_parse_register(v, out, err, es))
		return false;
	if (*out >= 32)
		return ppu_asm_error_once(
			err, es, "destination register r%" PRIu64 " out of range; use r0..r31",
			*out);
	return true;
}

bool ppu_asm_parse_field(const char *value, uint64_t *reg, uint64_t *lsb, uint64_t *width,
			 const char *what, char *err, size_t es)
{
	char *s = ppu_strdup(value);
	char *t = ppu_asm_trim(s);
	char *open = strrchr(t, '[');
	if (!open) {
		free(s);
		return ppu_asm_error_once(err, es, "invalid %s '%s'; use rN[msb:lsb] or rN[bit]",
					  what, value);
	}
	*open = 0;
	char *rtext = ppu_asm_trim(t);
	bool pref = false;
	bool res = false;
	long rv = -1;
	char *rend = NULL;
	if (!strncasecmp(rtext, "SPR[", 4) && rtext[strlen(rtext) - 1] == ']') {
		pref = true;
		rtext[strlen(rtext) - 1] = 0;
		rv = strtol(rtext + 4, &rend, 10);
	} else if (!strncasecmp(rtext, "RES[", 4) && rtext[strlen(rtext) - 1] == ']') {
		res = true;
		rtext[strlen(rtext) - 1] = 0;
		rv = strtol(rtext + 4, &rend, 10);
	} else if ((rtext[0] == 'r' || rtext[0] == 'R') && isdigit((unsigned char)rtext[1]))
		rv = strtol(rtext + 1, &rend, 10);
	else {
		free(s);
		return ppu_asm_error_once(err, es, "invalid %s '%s'; use rN[msb:lsb] or rN[bit]",
					  what, value);
	}
	if (rv < 0 || !rend || *rend) {
		free(s);
		return ppu_asm_error_once(err, es, "%s register index out of range", what);
	}
	if (pref && rv >= 32) {
		free(s);
		return ppu_asm_error_once(err, es, "%s register index out of range", what);
	}
	*reg = (uint64_t)rv + (res ? 32 : 0);
	if (*reg >= 64) {
		free(s);
		return ppu_asm_error_once(err, es, "%s register index out of range", what);
	}
	char *close = strchr(open + 1, ']');
	if (!close || close[1]) {
		free(s);
		return ppu_asm_error_once(err, es, "invalid %s '%s'; use rN[msb:lsb] or rN[bit]",
					  what, value);
	}
	*close = 0;
	char *colon = strchr(open + 1, ':');
	if (colon)
		*colon = 0;
	int64_t a;
	int64_t b;
	if (!ppu_asm_parse_i64(ppu_asm_trim(open + 1), &a)) {
		free(s);
		return ppu_asm_error_once(err, es, "invalid %s '%s'; use rN[msb:lsb] or rN[bit]",
					  what, value);
	}
	if (colon) {
		if (!ppu_asm_parse_i64(ppu_asm_trim(colon + 1), &b)) {
			free(s);
			return ppu_asm_error_once(err, es,
						  "invalid %s '%s'; use rN[msb:lsb] or rN[bit]",
						  what, value);
		}
	} else
		b = a;
	if (a < 0 || b < 0 || a >= 32 || b > a || a - b + 1 > 32) {
		free(s);
		return ppu_asm_error_once(err, es, "%s '%s' must be a nonempty range inside 0..31",
					  what, value);
	}
	*lsb = (uint64_t)b;
	*width = (uint64_t)(a - b + 1);
	free(s);
	return true;
}

static bool parse_offset_expr(const char *expr, const char *kind, uint64_t base, bool use_base,
			      uint64_t *out, char *err, size_t es)
{
	char *s = ppu_strdup(expr);
	char *t = ppu_asm_trim(s);
	char *plus = strchr(t, '+');
	if (plus) {
		*plus = 0;
		char *l = ppu_asm_trim(t);
		char *r = ppu_asm_trim(plus + 1);
		if (ascii_case_equal(l, "HDR") || ascii_case_equal(l, "L2") ||
		    ascii_case_equal(l, "L3")) {
			int64_t n;
			if (!ppu_asm_parse_i64(r, &n) || n < 0) {
				free(s);
				return ppu_asm_error_once(err, es, "invalid %s offset '%s'", kind,
							  expr);
			}
			uint64_t b = use_base ? base
					      : (ascii_case_equal(kind, "PKT") &&
								 (ascii_case_equal(l, "HDR") ||
								  ascii_case_equal(l, "L3"))
							 ? 0x2800
							 : 0);
			*out = b + 2 * (uint64_t)n;
			free(s);
			return true;
		}
	}
	int64_t v;
	if (!ppu_asm_parse_i64(t, &v)) {
		free(s);
		return ppu_asm_error_once(err, es, "invalid %s offset '%s'; use %s[0x...]", kind,
					  expr, kind);
	}
	*out = (uint64_t)v;
	free(s);
	return true;
}

bool ppu_asm_parse_offset(const char *value, const char *kind, uint64_t base, bool use_base,
			  uint64_t *out, char *err, size_t es)
{
	char *s = ppu_strdup(value);
	char *t = ppu_asm_trim(s);
	size_t n = strlen(kind);
	bool ok = strlen(t) > n + 1 && !strncasecmp(t, kind, n) && t[n] == '[' &&
		  t[strlen(t) - 1] == ']';
	if (ok) {
		t[strlen(t) - 1] = 0;
		char *inner = ppu_asm_trim(t + n + 1);
		ok = parse_offset_expr(inner, kind, base, use_base, out, err, es);
	} else
		ok = ppu_asm_error_once(err, es, "invalid %s offset '%s'; use %s[0x...]", kind,
					value, kind);
	free(s);
	return ok;
}

bool ppu_asm_parse_offset_range(const char *value, const char *kind, uint64_t base, bool use_base,
				uint64_t *offset, uint64_t *width, char *err, size_t es)
{
	char *s = ppu_strdup(value);
	char *t = ppu_asm_trim(s);
	size_t n = strlen(kind);
	if (strlen(t) <= n + 1 || strncasecmp(t, kind, n) || t[n] != '[' ||
	    t[strlen(t) - 1] != ']') {
		free(s);
		return ppu_asm_error_once(err, es, "invalid %s offset '%s'; use %s[0x...]", kind,
					  value, kind);
	}
	t[strlen(t) - 1] = 0;
	char *inner = ppu_asm_trim(t + n + 1);
	char *dots = strstr(inner, "..");
	if (!dots) {
		uint64_t v;
		bool ok = parse_offset_expr(inner, kind, base, use_base, &v, err, es);
		free(s);
		if (ok) {
			*offset = v;
			*width = 0;
		}
		return ok;
	}
	*dots = 0;
	char *a = ppu_asm_trim(inner);
	char *b = ppu_asm_trim(dots + 2);
	uint64_t av;
	uint64_t bv;
	if (!parse_offset_expr(a, kind, base, use_base, &av, err, es) ||
	    !parse_offset_expr(b, kind, base, use_base, &bv, err, es)) {
		free(s);
		return false;
	}
	uint64_t w;
	char *ap = strchr(a, '+');
	bool rel = ap && (ascii_case_equal(ppu_asm_trim(a), "HDR") ||
			  false); /* identify prefix without modifying further */
	char *copy = ppu_strdup(a);
	char *cp = ppu_asm_trim(copy);
	char *plus2 = strchr(cp, '+');
	if (plus2) {
		*plus2 = 0;
		rel = ascii_case_equal(cp, "HDR") || ascii_case_equal(cp, "L2") ||
		      ascii_case_equal(cp, "L3");
	} else
		rel = false;
	free(copy);
	if (rel) {
		char *cb = ppu_strdup(b);
		char *tb = ppu_asm_trim(cb);
		char *pb = strchr(tb, '+');
		bool brel = pb && (ascii_case_equal(ppu_asm_trim(tb), "HDR") || false);
		char *cc = ppu_strdup(b);
		char *tc = ppu_asm_trim(cc);
		char *pp = strchr(tc, '+');
		if (pp) {
			*pp = 0;
			brel = ascii_case_equal(tc, "HDR") || ascii_case_equal(tc, "L2") ||
			       ascii_case_equal(tc, "L3");
		}
		free(cc);
		free(cb);
		if (brel) {
			uint64_t nb;
			parse_offset_expr(b, kind, base, use_base, &nb, err, es);
			w = (nb - av) / 2 + 1;
		} else {
			int64_t end;
			if (!ppu_asm_parse_i64(b, &end)) {
				free(s);
				return ppu_asm_error_once(err, es, "invalid range end");
			}
			w = (uint64_t)end - (av - base) / 2 + 1;
		}
	} else
		w = bv - av + 1;
	if (w < 1 || w > 32) {
		free(s);
		return ppu_asm_error_once(err, es, "%s byte range must contain 1..32 bytes", kind);
	}
	*offset = av;
	*width = w;
	free(s);
	return true;
}

bool ppu_asm_parse_key_selector(const char *v, uint64_t *out, char *err, size_t es)
{
	char *s = ppu_strdup(v);
	char *t = ppu_asm_trim(s);
	if (strlen(t) >= 5 && !strncasecmp(t, "KEY[", 4) && t[strlen(t) - 1] == ']') {
		t[strlen(t) - 1] = 0;
		char *dots = strstr(t + 4, "..");
		int64_t a;
		int64_t b;
		if (!ppu_asm_parse_i64(t + 4, &a)) {
			free(s);
			return ppu_asm_error_once(err, es, "invalid key selector '%s'", v);
		}
		if (dots) {
			if (!ppu_asm_parse_i64(dots + 2, &b) || b != a + 5) {
				free(s);
				return ppu_asm_error_once(
					err, es,
					"KEY range must contain six bytes, for example KEY[2..7]",
					v);
			}
		}
		if (a < 0 || a > 63) {
			free(s);
			return ppu_asm_error_once(err, es,
						  "key selector %" PRId64 " out of range 0..63", a);
		}
		*out = (uint64_t)a;
	} else {
		int64_t a;
		if (!ppu_asm_parse_i64(t, &a) || a < 0 || a > 63) {
			free(s);
			return ppu_asm_error_once(err, es, "invalid key selector '%s'", v);
		}
		*out = (uint64_t)a;
	}
	free(s);
	return true;
}

bool ppu_asm_load_abi(const char *path, PpuRegion *r, char *err, size_t es)
{
	const char *p = path ? path : ppu_data_path("lab-abi2.json");
	size_t len;
	char *text = ppu_read_file(p, &len);
	if (!text)
		return ppu_asm_error_once(err, es, "cannot read ABI %s", p);
	PpuJson *j = ppu_json_parse(text, err, es);
	free(text);
	if (!j)
		return false;
	PpuJson *a = ppu_json_obj_get(j, "first");
	PpuJson *b = ppu_json_obj_get(j, "last");
	if (!a || !b || a->type != PPU_JSON_NUMBER || b->type != PPU_JSON_NUMBER) {
		ppu_json_free(j);
		return ppu_asm_error_once(err, es, "%s: ABI must contain integer first and last",
					  p);
	}
	int64_t first = (int64_t)a->number;
	int64_t last = (int64_t)b->number;
	if (first < 0 || last < first || last > 65535) {
		ppu_json_free(j);
		return ppu_asm_error_once(
			err, es, "%s: ABI range must satisfy 0 <= first <= last <= 65535", p);
	}
	if (last < 7) {
		ppu_json_free(j);
		return ppu_asm_error_once(err, es,
					  "%s: last must be at least 7 for last-7 trampoline", p);
	}
	r->first = (uint64_t)first;
	r->last = (uint64_t)last;
	ppu_json_free(j);
	return true;
}

static uint64_t label_value(const PpuAssembly *a, const char *name, bool *found)
{
	for (size_t i = 0; i < a->label_count; i++)
		if (!strcmp(a->labels[i].name, name)) {
			*found = true;
			return a->labels[i].pc;
		}
	*found = false;
	return 0;
}

bool ppu_asm_resolve_target(const char *v, const PpuAssembly *a, uint64_t *out, char *err,
			    size_t es)
{
	char *s = ppu_strdup(v);
	char *t = ppu_asm_trim(s);
	bool found;
	uint64_t x = label_value(a, t, &found);
	if (found) {
		free(s);
		*out = x;
		return true;
	}
	if (ppu_asm_is_identifier(t)) {
		bool rc = ppu_asm_error_once(err, es, "undefined label '%s'", t);
		free(s);
		return rc;
	}
	int64_t n;
	if (!ppu_asm_parse_integer(t, "branch target", &n, err, es)) {
		free(s);
		return false;
	}
	if (n < 0 || n > 65535) {
		free(s);
		return ppu_asm_error_once(err, es,
					  "branch target %" PRId64 " out of range 0..65535", n);
	}
	*out = (uint64_t)n;
	free(s);
	return true;
}

void ppu_asm_add_external_target(PpuAssembly *a, uint64_t pc)
{
	for (size_t i = 0; i < a->extern_count; i++)
		if (a->externs[i] == pc)
			return;
	if (a->extern_count == a->extern_cap) {
		a->extern_cap = a->extern_cap ? a->extern_cap * 2 : 8;
		a->externs = ppu_realloc(a->externs, a->extern_cap * sizeof(*a->externs));
	}
	a->externs[a->extern_count++] = pc;
}

bool ppu_asm_is_external_target(const PpuAssembly *a, uint64_t pc)
{
	for (size_t i = 0; i < a->extern_count; i++)
		if (a->externs[i] == pc)
			return true;
	return false;
}

void ppu_asm_append_instruction(PpuAssembly *a, PpuInsn in)
{
	if (a->count == a->cap) {
		a->cap = a->cap ? a->cap * 2 : 64;
		a->items = ppu_realloc(a->items, a->cap * sizeof(*a->items));
	}
	a->items[a->count++] = in;
}

void ppu_asm_require_count(size_t n, size_t want, const char *m, char *err, size_t es)
{
	if (n != want)
		ppu_asm_error_once(err, es, "%s expects %zu operand(s), got %zu", m, want, n);
}

bool ppu_asm_get_named_operand(char **keys, char **vals, size_t n, const char *key,
			       const char **out)
{
	for (size_t i = 0; i < n; i++)
		if (!strcmp(keys[i], key)) {
			*out = vals[i];
			return true;
		}
	*out = NULL;
	return false;
}
