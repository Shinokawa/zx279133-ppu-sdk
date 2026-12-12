// SPDX-License-Identifier: MIT
// Assembler v2 driver, verifier, disassembler, and container parser.

#define _POSIX_C_SOURCE 200809L
#include "asm_internal.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// SPDX-License-Identifier: MIT
// Assembler v2 parser, verifier, disassembler, and containers.

#define _POSIX_C_SOURCE 200809L
#include "assembler.h"
#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

void ppu_asm_set_error(char *err, size_t errsz, const char *fmt, ...)
{
	if (!err || !errsz)
		return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, errsz, fmt, ap);
	va_end(ap);
}

typedef struct {
	size_t line;
	uint64_t pc;
	char *text;
} Node;

static void append_node(Node **v, size_t *n, size_t *cap, Node x)
{
	if (*n == *cap) {
		*cap = *cap ? *cap * 2 : 64;
		*v = ppu_realloc(*v, *cap * sizeof(**v));
	}
	(*v)[(*n)++] = x;
}

static int cmp_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a;
	uint64_t y = *(const uint64_t *)b;
	return x < y ? -1 : x > y;
}

static int cmp_pc_insn(const void *a, const void *b)
{
	const PpuInsn *x = a;
	const PpuInsn *y = b;
	return x->pc < y->pc ? -1 : x->pc > y->pc;
}

static int cmp_label(const void *a, const void *b)
{
	const PpuLabel *x = a;
	const PpuLabel *y = b;
	if (x->pc != y->pc)
		return x->pc < y->pc ? -1 : 1;
	return strcmp(x->name, y->name);
}

static bool is_terminator(const PpuInsn *i)
{
	return !strcmp(i->family, "jmp") || !strcmp(i->family, "jr") || i->word == PPU_TRAP_WORD;
}

static size_t instruction_targets(const PpuInsn *i, uint64_t out[2])
{
	PpuDecoded d = ppu_isa_decode(i->word);
	if (!strcmp(d.family, "jmp") || !strcmp(d.family, "cbr") || !strcmp(d.family, "call")) {
		out[0] = d.fields.target_pc;
		return 1;
	}
	if (!strcmp(d.family, "branch_bit") || !strcmp(d.family, "breg_branch")) {
		out[0] = d.fields.yes_pc;
		out[1] = d.fields.no_pc;
		return 2;
	}
	return 0;
}

static bool check_hazards(PpuAssembly *a, bool strict, char *err, size_t es)
{
	PpuInsn *ordered = ppu_malloc(a->count * sizeof(*ordered));
	memcpy(ordered, a->items, a->count * sizeof(*ordered));
	qsort(ordered, a->count, sizeof(*ordered), cmp_pc_insn);
	for (size_t i = 1; i < a->count; i++) {
		PpuInsn *p = &ordered[i - 1];
		PpuInsn *c = &ordered[i];
		if (p->pc + 1 != c->pc)
			continue;
		uint64_t overlap = p->writes & c->reads;
		if (overlap) {
			if (overlap == UINT64_MAX)
				ppu_asm_error_once(
					err, es,
					"PC %" PRIu64
					": RAW-guard hazard: %s reads one or more registers "
					"(conservative unknown access sets) written by the "
					"immediately preceding %s at PC %" PRIu64
					"; insert nop (F15: the following instruction must "
					"not read a "
					"register written by any register-writing family)",
					c->pc, c->text, p->family, p->pc);
			else {
				PpuBuffer rs;
				ppu_buf_init(&rs);
				for (int r = 0; r < 64; r++)
					if (overlap & (UINT64_C(1) << r)) {
						if (rs.len)
							ppu_buf_puts(&rs, ", ");
						ppu_buf_printf(&rs, "r%d", r);
					}
				ppu_asm_error_once(
					err, es,
					"PC %" PRIu64
					": RAW-guard hazard: %s reads %s written by the "
					"immediately preceding %s at PC %" PRIu64
					"; insert nop (F15: the following instruction must "
					"not read a "
					"register written by any register-writing family)",
					c->pc, c->text, rs.data ? rs.data : "", p->family, p->pc);
				ppu_buf_free(&rs);
			}
			free(ordered);
			return false;
		}
		bool ps = !strcmp(p->family, "st_meta") || !strcmp(p->family, "st_pkt_imm") ||
			  !strcmp(p->family, "st_pkt_reg");
		bool cs = !strcmp(c->family, "st_meta") || !strcmp(c->family, "st_pkt_imm") ||
			  !strcmp(c->family, "st_pkt_reg");
		if (ps) {
			bool consecutive = !strict && cs;
			if (!consecutive && c->word != PPU_NOP_WORD) {
				ppu_asm_error_once(
					err, es,
					"PC %" PRIu64
					": store-guard hazard: instruction after %s at PC %" PRIu64
					" must be nop",
					c->pc, p->family, p->pc);
				free(ordered);
				return false;
			}
		}
	}
	free(ordered);
	return true;
}

static bool check_control_flow(PpuAssembly *a, bool forward_only, char *err, size_t es)
{
	bool intersects = false;
	for (size_t i = 0; i < a->count; i++)
		if (a->items[i].pc >= a->abi_region.first && a->items[i].pc <= a->abi_region.last) {
			intersects = true;
			break;
		}
	if (!intersects)
		return true;
	PpuInsn *ordered = ppu_malloc(a->count * sizeof(*ordered));
	memcpy(ordered, a->items, a->count * sizeof(*ordered));
	qsort(ordered, a->count, sizeof(*ordered), cmp_pc_insn);
	for (size_t i = 0; i < a->count; i++) {
		PpuInsn *x = &ordered[i];
		uint64_t t[2];
		size_t nt = instruction_targets(x, t);
		bool ret = !strncasecmp(x->text, "ret_hook", 8);
		for (size_t j = 0; j < nt; j++) {
			uint64_t target = t[j];
			bool in = target >= a->abi_region.first && target <= a->abi_region.last;
			if (in) {
				if (forward_only && target == x->pc) {
					ppu_asm_error_once(
						err, es,
						"line %zu: PC %" PRIu64
						": self-loop branch target %" PRIu64
						" is not forward-only; use '--allow-backward' only "
						"for deliberate loop tests",
						x->line, x->pc, target);
					free(ordered);
					return false;
				}
				if (forward_only && target < x->pc) {
					ppu_asm_error_once(
						err, es,
						"line %zu: PC %" PRIu64
						": backward branch target %" PRIu64
						" is not forward-only; use '--allow-backward' only "
						"for deliberate loop tests",
						x->line, x->pc, target);
					free(ordered);
					return false;
				}
			} else if (!ppu_asm_is_external_target(a, target) && !ret) {
				ppu_asm_error_once(err, es,
						   "line %zu: branch target %" PRIu64
						   " is outside the lab region %" PRIu64
						   "..%" PRIu64 "; add '.extern_target %" PRIu64
						   "'",
						   x->line, target, a->abi_region.first,
						   a->abi_region.last, target);
				free(ordered);
				return false;
			}
		}
	}
	for (size_t i = 0; i < a->count; i++) {
		PpuInsn *x = &ordered[i];
		if (i + 1 < a->count && ordered[i + 1].pc == x->pc + 1)
			continue;
		if (!is_terminator(x)) {
			ppu_asm_error_once(err, es,
					   "line %zu: PC %" PRIu64
					   ": contiguous program ends with '%s'; expected a "
					   "is_terminator (jmp, "
					   "ret_hook, trap, or jr)",
					   x->line, x->pc, x->text);
			free(ordered);
			return false;
		}
	}
	free(ordered);
	return true;
}

bool ppu_asm_assemble(const char *source, uint64_t origin, const char *abi_path, bool check_hazard,
		      bool strict_store, bool forward_only, bool verify_control_flow,
		      PpuAssembly *out, char *err, size_t es)
{
	if (err && es)
		*err = 0;
	memset(out, 0, sizeof(*out));
	out->origin = origin;
	if (origin > 65535)
		return ppu_asm_error_once(err, es, "origin must be an integer in 0..65535");
	if (!ppu_asm_load_abi(abi_path, &out->abi_region, err, es))
		return false;
	out->region = out->abi_region;
	Node *nodes = NULL;
	size_t nn = 0;
	size_t ncap = 0;
	uint64_t current = origin;
	char *lines = ppu_strdup(source);
	char *cursor = lines;
	size_t line_no = 0;
	while (cursor) {
		char *raw = cursor;
		char *nl = strchr(cursor, '\n');
		if (nl) {
			*nl = 0;
			cursor = nl + 1;
		} else
			cursor = NULL;
		line_no++;
		char *work = ppu_strdup(raw);
		char *cut = strpbrk(work, "#;");
		if (cut)
			*cut = 0;
		char *line = ppu_asm_trim(work);
		if (!*line) {
			free(work);
			continue;
		}
		for (;;) {
			char *colon = strchr(line, ':');
			if (!colon)
				break;
			bool valid = colon != line;
			for (char *p = line; p < colon; p++)
				if (!isalnum((unsigned char)*p) && *p != '_')
					valid = false;
			if (!valid || (!isalpha((unsigned char)*line) && *line != '_'))
				break;
			*colon = 0;
			char *name = ppu_asm_trim(line);
			if (!ppu_asm_is_identifier(name)) {
				ppu_asm_error_once(err, es, "line %zu: invalid label '%s'", line_no,
						   name);
				free(work);
				free(lines);
				goto bad;
			}
			for (size_t i = 0; i < out->label_count; i++)
				if (!strcmp(out->labels[i].name, name)) {
					ppu_asm_error_once(err, es,
							   "line %zu: duplicate label '%s'",
							   line_no, name);
					free(work);
					free(lines);
					goto bad;
				}
			if (out->label_count == out->label_cap) {
				out->label_cap = out->label_cap ? out->label_cap * 2 : 16;
				out->labels = ppu_realloc(out->labels,
							  out->label_cap * sizeof(*out->labels));
			}
			out->labels[out->label_count++] =
				(PpuLabel){ppu_strdup(name), current, line_no};
			line = ppu_asm_trim(colon + 1);
			if (!*line)
				break;
		}
		if (!*line) {
			free(work);
			continue;
		}
		char *m = ppu_strdup(line);
		char *space = strpbrk(m, " \t");
		char *operands = "";
		if (space) {
			*space = 0;
			operands = ppu_asm_trim(space + 1);
		}
		for (char *p = m; *p; p++)
			*p = (char)tolower((unsigned char)*p);
		if (!strcmp(m, ".org")) {
			char **ops;
			size_t n;
			if (!ppu_asm_split_operands(operands, &ops, &n, err, es)) {
				free(m);
				free(work);
				free(lines);
				goto bad;
			}
			if (n != 1) {
				ppu_asm_free_operands(ops, n);
				free(m);
				free(work);
				free(lines);
				ppu_asm_error_once(err, es,
						   "line %zu: .org expects 1 operand(s), got %zu",
						   line_no, n);
				goto bad;
			}
			char *s = ppu_strdup(ops[0]);
			for (char *p = s; *p; p++)
				*p = (char)tolower((unsigned char)*p);
			if (!strncmp(s, "lab", 3)) {
				char *plus = strchr(s, '+');
				if (plus) {
					int64_t off;
					if (!ppu_asm_parse_i64(ppu_asm_trim(plus + 1), &off) ||
					    off < 0) {
						ppu_asm_error_once(
							err, es,
							"line %zu: invalid .org address '%s'",
							line_no, ops[0]);
						free(s);
						ppu_asm_free_operands(ops, n);
						free(m);
						free(work);
						free(lines);
						goto bad;
					}
					current = out->region.first + (uint64_t)off;
				} else if (!*ppu_asm_trim(s + 3))
					current = out->region.first;
				else {
					ppu_asm_error_once(err, es,
							   "line %zu: invalid .org address '%s'",
							   line_no, ops[0]);
					free(s);
					ppu_asm_free_operands(ops, n);
					free(m);
					free(work);
					free(lines);
					goto bad;
				}
			} else {
				int64_t v;
				if (!ppu_asm_parse_integer(ops[0], ".org address", &v, err, es)) {
					free(s);
					ppu_asm_free_operands(ops, n);
					free(m);
					free(work);
					free(lines);
					goto bad;
				}
				current = (uint64_t)v;
			}
			if (current > 65535) {
				free(s);
				ppu_asm_free_operands(ops, n);
				free(m);
				free(work);
				free(lines);
				ppu_asm_error_once(err, es,
						   "line %zu: .org address out of range 0..65535",
						   line_no);
				goto bad;
			}
			free(s);
			ppu_asm_free_operands(ops, n);
			free(m);
			free(work);
			continue;
		}
		if (!strcmp(m, ".region")) {
			char *s = ppu_strdup(operands);
			char *p = s;
			char *av[8];
			size_t an = 0;
			while (*p && an < 8) {
				while (isspace((unsigned char)*p) || *p == ',')
					p++;
				if (!*p)
					break;
				av[an++] = p;
				while (*p && !isspace((unsigned char)*p) && *p != ',')
					p++;
				if (*p)
					*p++ = 0;
			}
			if (an != 2) {
				free(s);
				free(m);
				free(work);
				free(lines);
				ppu_asm_error_once(
					err, es, "line %zu: .region expects 2 operand(s), got %zu",
					line_no, an);
				goto bad;
			}
			int64_t f;
			int64_t l;
			if (!ppu_asm_parse_integer(av[0], ".region first", &f, err, es) ||
			    !ppu_asm_parse_integer(av[1], ".region last", &l, err, es)) {
				free(s);
				free(m);
				free(work);
				free(lines);
				goto bad;
			}
			if (f < 0 || l < f || l > 65535) {
				free(s);
				free(m);
				free(work);
				free(lines);
				ppu_asm_error_once(
					err, es,
					"line %zu: .region must satisfy 0 <= FIRST <= LAST <= "
					"65535",
					line_no);
				goto bad;
			}
			if (l < 7) {
				free(s);
				free(m);
				free(work);
				free(lines);
				ppu_asm_error_once(
					err, es,
					"line %zu: .region LAST must be at least 7 for the "
					"last-7 trampoline",
					line_no);
				goto bad;
			}
			out->region = (PpuRegion){(uint64_t)f, (uint64_t)l};
			out->explicit_region = true;
			free(s);
			free(m);
			free(work);
			continue;
		}
		if (!strcmp(m, ".extern_target")) {
			char **ops;
			size_t n;
			if (!ppu_asm_split_operands(operands, &ops, &n, err, es)) {
				free(m);
				free(work);
				free(lines);
				goto bad;
			}
			if (!n) {
				ppu_asm_free_operands(ops, n);
				free(m);
				free(work);
				free(lines);
				ppu_asm_error_once(err, es,
						   "line %zu: .extern_target needs at least one PC",
						   line_no);
				goto bad;
			}
			for (size_t i = 0; i < n; i++) {
				int64_t v;
				if (!ppu_asm_parse_integer(ops[i], ".extern_target PC", &v, err,
							   es) ||
				    v < 0 || v > 65535) {
					ppu_asm_free_operands(ops, n);
					free(m);
					free(work);
					free(lines);
					ppu_asm_error_once(
						err, es,
						"line %zu: .extern_target PC out of range 0..65535",
						line_no);
					goto bad;
				}
				ppu_asm_add_external_target(out, (uint64_t)v);
			}
			ppu_asm_free_operands(ops, n);
			free(m);
			free(work);
			continue;
		}
		if (!strcmp(m, ".word")) {
			char **ops;
			size_t n;
			if (!ppu_asm_split_operands(operands, &ops, &n, err, es)) {
				free(m);
				free(work);
				free(lines);
				goto bad;
			}
			if (!n) {
				ppu_asm_free_operands(ops, n);
				free(m);
				free(work);
				free(lines);
				ppu_asm_error_once(err, es,
						   "line %zu: .word needs at least one word",
						   line_no);
				goto bad;
			}
			for (size_t i = 0; i < n; i++) {
				int64_t v;
				if (!ppu_asm_parse_integer(ops[i], ".word value", &v, err, es)) {
					ppu_asm_free_operands(ops, n);
					free(m);
					free(work);
					free(lines);
					goto bad;
				}
				if (v < 0 || (uint64_t)v >= PPU_WORD_LIMIT) {
					ppu_asm_free_operands(ops, n);
					free(m);
					free(work);
					free(lines);
					ppu_asm_error_once(err, es,
							   "line %zu: .word 0x%" PRIx64
							   " does not fit 59 bits",
							   line_no, (uint64_t)v);
					goto bad;
				}
				if (current > 65535) {
					ppu_asm_free_operands(ops, n);
					free(m);
					free(work);
					free(lines);
					ppu_asm_error_once(err, es,
							   "line %zu: program PC exceeds 65535",
							   line_no);
					goto bad;
				}
				PpuBuffer text;
				ppu_buf_init(&text);
				ppu_buf_printf(&text, ".word 0x%016" PRIx64, (uint64_t)v);
				append_node(&nodes, &nn, &ncap,
					    (Node){line_no, current, ppu_buf_take(&text)});
				current++;
			}
			ppu_asm_free_operands(ops, n);
			free(m);
			free(work);
			continue;
		}
		if (current > 65535) {
			free(m);
			free(work);
			free(lines);
			ppu_asm_error_once(err, es, "line %zu: program PC exceeds 65535", line_no);
			goto bad;
		}
		append_node(&nodes, &nn, &ncap, (Node){line_no, current, ppu_strdup(line)});
		current++;
		free(m);
		free(work);
	}
	free(lines);
	if (nn) {
		uint64_t *pcs = ppu_malloc(nn * sizeof(*pcs));
		for (size_t i = 0; i < nn; i++)
			pcs[i] = nodes[i].pc;
		qsort(pcs, nn, sizeof(*pcs), cmp_u64);
		for (size_t i = 1; i < nn; i++)
			if (pcs[i] == pcs[i - 1]) {
				ppu_asm_error_once(err, es,
						   "duplicate program PC(s) after .org: %" PRIu64,
						   pcs[i]);
				free(pcs);
				goto bad;
			}
		free(pcs);
	}
	uint64_t first = UINT64_MAX;
	uint64_t last = 0;
	for (size_t i = 0; i < nn; i++) {
		if (nodes[i].pc < first)
			first = nodes[i].pc;
		if (nodes[i].pc > last)
			last = nodes[i].pc;
	}
	for (size_t i = 0; i < nn; i++) {
		char *line = ppu_strdup(nodes[i].text);
		char *m = ppu_strdup(line);
		char *space = strpbrk(m, " \t");
		char *operands = "";
		if (space) {
			*space = 0;
			operands = ppu_asm_trim(space + 1);
		}
		for (char *p = m; *p; p++)
			*p = (char)tolower((unsigned char)*p);
		char **ops = NULL;
		size_t n = 0;
		if (!ppu_asm_split_operands(operands, &ops, &n, err, es)) {
			free(line);
			free(m);
			goto bad;
		}
		uint64_t word = 0;
		bool ok;
		if (!strcmp(m, ".word")) {
			int64_t v;
			ok = n == 1 && ppu_asm_parse_integer(ops[0], ".word value", &v, err, es);
			if (ok)
				word = (uint64_t)v;
		} else
			ok = ppu_asm_encode_instruction(m, ops, n, nodes[i].pc, out, &word, err,
							es);
		ppu_asm_free_operands(ops, n);
		free(line);
		free(m);
		if (!ok) {
			if (err && !*err)
				ppu_asm_error_once(err, es, "line %zu: assembly failed",
						   nodes[i].line);
			else if (err) {
				size_t z = strlen(err);
				char tmp[PPU_ERROR_SIZE];
				snprintf(tmp, sizeof(tmp), "line %zu: %s", nodes[i].line, err);
				snprintf(err, es, "%s", tmp);
				(void)z;
			}
			goto bad;
		}
		if (word >= PPU_WORD_LIMIT) {
			ppu_asm_error_once(err, es,
					   "line %zu: encoded word 0x%" PRIx64
					   " does not fit 59 bits",
					   nodes[i].line, word);
			goto bad;
		}
		PpuDecoded d = ppu_isa_decode(word);
		PpuRegAccess ac = ppu_isa_register_accesses(&d);
		uint64_t reads = ac.reads_unknown ? UINT64_MAX : ac.reads;
		uint64_t writes = ac.writes_unknown ? UINT64_MAX : ac.writes;
		ppu_asm_append_instruction(out,
					   (PpuInsn){nodes[i].pc, word, ppu_strdup(nodes[i].text),
						     d.family, reads, writes, nodes[i].line});
	}
	for (size_t i = 0; i < out->count; i++) {
		PpuInsn *x = &out->items[i];
		if (!strncasecmp(x->text, ".word", 5))
			continue;
		uint64_t t[2];
		size_t nt = instruction_targets(x, t);
		for (size_t j = 0; j < nt; j++) {
			if (!strncasecmp(x->text, "ret_hook", 8))
				continue;
			bool in_program = nn && t[j] >= first && t[j] <= last;
			bool in_region = out->explicit_region && t[j] >= out->region.first &&
					 t[j] <= out->region.last;
			if (!ppu_asm_is_external_target(out, t[j]) && !in_program && !in_region) {
				ppu_asm_error_once(
					err, es,
					"line %zu: branch target %" PRIu64
					" is outside the program area; add '.extern_target %" PRIu64
					"' for a factory-code return or define an internal label",
					x->line, t[j], t[j]);
				goto bad;
			}
		}
	}
	if (verify_control_flow && !check_control_flow(out, forward_only, err, es))
		goto bad;
	if (check_hazard && !check_hazards(out, strict_store, err, es))
		goto bad;
	for (size_t i = 0; i < nn; i++)
		free(nodes[i].text);
	free(nodes);
	return true;
bad:
	for (size_t i = 0; i < nn; i++)
		free(nodes[i].text);
	free(nodes);
	ppu_asm_free(out);
	return false;
}

void ppu_asm_free(PpuAssembly *a)
{
	for (size_t i = 0; i < a->count; i++)
		free(a->items[i].text);
	free(a->items);
	for (size_t i = 0; i < a->label_count; i++)
		free(a->labels[i].name);
	free(a->labels);
	free(a->externs);
	memset(a, 0, sizeof(*a));
}

char *ppu_asm_format_listing(const PpuAssembly *a)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	ppu_buf_printf(&b, "; origin %" PRIu64 "; region %" PRIu64 "..%" PRIu64 "\n", a->origin,
		       a->region.first, a->region.last);
	if (a->extern_count) {
		uint64_t *e = ppu_malloc(a->extern_count * sizeof(*e));
		memcpy(e, a->externs, a->extern_count * sizeof(*e));
		qsort(e, a->extern_count, sizeof(*e), cmp_u64);
		ppu_buf_puts(&b, "; extern targets ");
		for (size_t i = 0; i < a->extern_count; i++)
			ppu_buf_printf(&b, "%s%" PRIu64, i ? ", " : "", e[i]);
		ppu_buf_putc(&b, '\n');
		free(e);
	}
	PpuLabel *l = NULL;
	if (a->label_count) {
		l = ppu_malloc(a->label_count * sizeof(*l));
		memcpy(l, a->labels, a->label_count * sizeof(*l));
		qsort(l, a->label_count, sizeof(*l), cmp_label);
	}
	for (size_t i = 0; i < a->label_count; i++)
		ppu_buf_printf(&b, "%s = %" PRIu64 "\n", l[i].name, l[i].pc);
	free(l);
	PpuInsn *items = ppu_malloc(a->count * sizeof(*items));
	memcpy(items, a->items, a->count * sizeof(*items));
	qsort(items, a->count, sizeof(*items), cmp_pc_insn);
	for (size_t i = 0; i < a->count; i++)
		ppu_buf_printf(&b, "%04" PRIu64 ": %016" PRIx64 "  %s\n", items[i].pc,
			       items[i].word, items[i].text);
	free(items);
	return ppu_buf_take(&b);
}

char *ppu_asm_format_json(const PpuAssembly *a)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	ppu_buf_puts(&b, "{\n");
	PpuInsn *items = ppu_malloc(a->count * sizeof(*items));
	memcpy(items, a->items, a->count * sizeof(*items));
	qsort(items, a->count, sizeof(*items), cmp_pc_insn);
	for (size_t i = 0; i < a->count; i++)
		ppu_buf_printf(&b, "  \"%" PRIu64 "\": \"0x%016" PRIx64 "\"%s\n", items[i].pc,
			       items[i].word, i + 1 < a->count ? "," : "");
	ppu_buf_puts(&b, "}\n");
	free(items);
	return ppu_buf_take(&b);
}

PpuBuffer ppu_asm_pack_words(const uint64_t *words, size_t count)
{
	PpuBuffer b;
	ppu_buf_init(&b);
	for (size_t i = 0; i < count; i++) {
		unsigned char x[8];
		for (int j = 0; j < 8; j++)
			x[j] = (unsigned char)(words[i] >> (56 - 8 * j));
		ppu_buf_append(&b, x, 8);
	}
	return b;
}

typedef struct {
	uint64_t pc;
	char *name;
	size_t count;
} DisLabel;

static int cmp_dislabel(const void *a, const void *b)
{
	const DisLabel *x = a;
	const DisLabel *y = b;
	return x->pc < y->pc ? -1 : x->pc > y->pc;
}

static const char *format_disassembly_target(uint64_t v, void *arg)
{
	DisLabel *l = arg;
	if (!l) {
		static char num0[32];
		snprintf(num0, sizeof(num0), "%" PRIu64, v);
		return num0;
	}
	for (size_t i = 0; i < l->count; i++)
		if (l[i].pc == v)
			return l[i].name;
	static char num[32];
	snprintf(num, sizeof(num), "%" PRIu64, v);
	return num;
}

char *ppu_asm_disassemble_words(const uint64_t *words, size_t count, uint64_t origin,
				const char *abi_path, char *err, size_t es)
{
	if (err && es)
		*err = 0;
	if (!count)
		return NULL;
	if (origin > 65535 || origin + count > 65536) {
		ppu_asm_error_once(err, es,
				   origin > 65535
					   ? "disassembly origin must be an integer in 0..65535"
					   : "disassembly range exceeds PC 65535");
		return NULL;
	}
	for (size_t i = 0; i < count; i++)
		if (words[i] >= PPU_WORD_LIMIT) {
			ppu_asm_error_once(
				err, es, "PC %" PRIu64 ": word 0x%" PRIx64 " does not fit 59 bits",
				origin + i, words[i]);
			return NULL;
		}
	PpuRegion r;
	if (!ppu_asm_load_abi(abi_path, &r, err, es))
		return NULL;
	(void)r;
	uint64_t first = origin;
	uint64_t last = origin + count - 1;
	uint64_t *targets_all = ppu_malloc(count * 4 * sizeof(uint64_t));
	size_t nt = 0;
	for (size_t i = 0; i < count; i++) {
		PpuInsn tmp = {origin + i, words[i], "", NULL, 0, 0, 0};
		uint64_t t[2];
		size_t n = instruction_targets(&tmp, t);
		for (size_t j = 0; j < n; j++)
			targets_all[nt++] = t[j];
	}
	qsort(targets_all, nt, sizeof(uint64_t), cmp_u64);
	DisLabel *labels = NULL;
	size_t nl = 0;
	uint64_t *externs = NULL;
	size_t ne = 0;
	for (size_t i = 0; i < nt; i++) {
		if (i && targets_all[i] == targets_all[i - 1])
			continue;
		uint64_t t = targets_all[i];
		if (t >= first && t <= last) {
			labels = ppu_realloc(labels, (nl + 1) * sizeof(*labels));
			char name[32];
			snprintf(name, sizeof(name), "pc_%" PRIu64, t);
			labels[nl] = (DisLabel){t, ppu_strdup(name), 0};
			nl++;
		} else {
			externs = ppu_realloc(externs, (ne + 1) * sizeof(*externs));
			externs[ne++] = t;
		}
	}
	if (nl)
		qsort(labels, nl, sizeof(*labels), cmp_dislabel);
	for (size_t i = 0; i < nl; i++)
		labels[i].count = nl;
	free(targets_all);
	PpuBuffer b;
	ppu_buf_init(&b);
	ppu_buf_printf(&b, ".org %" PRIu64 "\n", origin);
	for (size_t i = 0; i < ne; i++)
		ppu_buf_printf(&b, ".extern_target %" PRIu64 "\n", externs[i]);
	size_t li = 0;
	for (size_t i = 0; i < count; i++) {
		uint64_t pc = origin + i;
		if (li < nl && labels[li].pc == pc) {
			ppu_buf_printf(&b, "%s:\n", labels[li].name);
			li++;
		}
		PpuDecoded d = ppu_isa_decode(words[i]);
		if (!strcmp(d.family, "jmp") && !strcmp(d.confidence, "confirmed") &&
		    d.fields.cur_pc_plus_1 - 1 != pc) {
			ppu_buf_printf(&b,
				       ".word 0x%016" PRIx64
				       " ; relocated jmp: embedded cur_pc %" PRIu64
				       ", slot %" PRIu64 "\n",
				       words[i], d.fields.cur_pc_plus_1 - 1, pc);
			continue;
		}
		char *text = ppu_isa_format_verified_store(words[i]);
		if (!text)
			text = ppu_isa_format_instruction(&d, format_disassembly_target, labels);
		ppu_buf_printf(&b, "%s\n", text);
		free(text);
	}
	for (size_t i = 0; i < nl; i++)
		free(labels[i].name);
	free(labels);
	free(externs);
	return ppu_buf_take(&b);
}

char *ppu_asm_disassemble_word(uint64_t word, int64_t pc, const char *comment, char *err, size_t es)
{
	PpuDecoded d = ppu_isa_decode(word);
	if (pc < 0)
		pc = (!strcmp(d.family, "jmp") && !strcmp(d.confidence, "confirmed"))
			     ? (int64_t)(d.fields.cur_pc_plus_1 - 1)
			     : 0;
	char *s = ppu_asm_disassemble_words(&word, 1, (uint64_t)pc, NULL, err, es);
	if (!s)
		return NULL;
	if (comment && *comment) {
		PpuBuffer b;
		ppu_buf_init(&b);
		ppu_buf_puts(&b, s);
		size_t n = strlen(ppu_buf_cstr(&b));
		while (n && b.data[n - 1] == '\n')
			b.data[--n] = 0;
		ppu_buf_printf(&b, " ; %s\n", comment);
		free(s);
		return ppu_buf_take(&b);
	}
	return s;
}

bool ppu_asm_parse_container(const unsigned char *data, size_t len, PpuWords *out, char *err,
			     size_t es)
{
	memset(out, 0, sizeof(*out));
	if (len < 16)
		return ppu_asm_error_once(err, es, "file too small");
	uint32_t magic = ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
			 ((uint32_t)data[2] << 8) | data[3];
	uint32_t num = ((uint32_t)data[8] << 24) | ((uint32_t)data[9] << 16) |
		       ((uint32_t)data[10] << 8) | data[11];
	uint32_t first = ((uint32_t)data[12] << 24) | ((uint32_t)data[13] << 16) |
			 ((uint32_t)data[14] << 8) | data[15];
	if (magic != 0xffffaaaa)
		return ppu_asm_error_once(err, es, "bad magic 0x%x", magic);
	if (num != 12288)
		return ppu_asm_error_once(err, es, "unexpected instruction count %u", num);
	if (!first || first > num)
		return ppu_asm_error_once(err, es, "invalid loaded instruction count %u", first);
	if (16 + (size_t)num * 8 > len)
		return ppu_asm_error_once(err, es, "truncated instruction array");
	out->items = ppu_malloc(num * sizeof(uint64_t));
	out->count = num;
	out->loaded = first;
	for (size_t i = 0; i < num; i++) {
		const unsigned char *p = data + 16 + i * 8;
		out->items[i] = ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
				((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
				((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
				((uint64_t)p[6] << 8) | p[7];
	}
	return true;
}

void ppu_words_free(PpuWords *w)
{
	free(w->items);
	memset(w, 0, sizeof(*w));
}
