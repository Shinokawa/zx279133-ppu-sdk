// SPDX-License-Identifier: MIT
// Readable explanations of instruction words that the assembler does not encode yet.
// The bit layouts follow the findings published by the independent cnjn/zx279133_npu
// project (see ATTRIBUTION.md); they are not verified on our board and are only used
// to annotate disassembly (`ppu dis --explain`), never to generate code.

#define _POSIX_C_SOURCE 200809L
#include "isa.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ALWAYS_CONDITION 0x029u

/* Register read by each 4-bit condition selector; -1 = not a register (constant / unknown). */
static const int condition_registers[16] = {
	-1, 12, 2, 8, 9, 10, 11, 32, -1, 36, 40, 44, 0, 1, 13, 41,
};

/* Compare relations indexed by (bit 51 << 3) | bits 12:10. */
static const char *const compare_relations[16] = {
	"eq",	 "ne",	  "z",	 "nz",	 "tst", "tstn", "ntst", "land",
	"lnand", "landn", "lor", "lnor", "gt",	"ge",	"lt",	"le",
};

static const char *const cset_relations[16] = {
	"eq",  "ne",   "z",   "nz",  "tst", "tstn", "land", "landn",
	"lor", "lorn", "c10", "c11", "c12", "c13",  "c14",  "c15",
};

static const char *const logic_ops[8] = {
	"and", "andn", "andc", "nor", "nand", "orc", "orn", "or",
};

static const char *lookup_name(unsigned op)
{
	static const char *const names[] = {
		[2] = "idx",	  [3] = "stat",	     [4] = "hash",	[5] = "ins",
		[6] = "dpi",	  [7] = "ptr",	     [8] = "crc16",	[9] = "crc32",
		[10] = "div",	  [11] = "crc16div", [12] = "crc32div", [13] = "rnddiv",
		[14] = "mul16",	  [15] = "cksum",    [16] = "and64",	[17] = "glock17",
		[18] = "glock18",
	};

	if (op < sizeof(names) / sizeof(names[0]) && names[op])
		return names[op];
	return NULL;
}

/* Bits hi..lo of a word. */
static uint64_t bits(uint64_t word, unsigned hi, unsigned lo)
{
	return (word >> lo) & ((UINT64_C(1) << (hi - lo + 1)) - 1);
}

static int64_t sign_extend(uint64_t value, unsigned width)
{
	uint64_t sign = UINT64_C(1) << (width - 1);

	return value & sign ? (int64_t)value - (int64_t)(UINT64_C(1) << width) : (int64_t)value;
}

/* Small bounded string builder. */
typedef struct {
	char *data;
	size_t size;
	size_t len;
} Text;

static void text_add(Text *t, const char *format, ...)
{
	va_list args;

	if (t->len >= t->size)
		return;
	va_start(args, format);
	int n = vsnprintf(t->data + t->len, t->size - t->len, format, args);
	va_end(args);
	if (n > 0)
		t->len += (size_t)n < t->size - t->len ? (size_t)n : t->size - t->len - 1;
}

/* A register field given as a bit address (register * 32 + low bit) and a width. */
static void add_reg(Text *t, uint64_t bit_address, uint64_t width)
{
	uint64_t reg = bit_address / 32;
	uint64_t low = bit_address % 32;

	if (low + width > 32)
		text_add(t, "m[0x%" PRIx64 ":+%" PRIu64 "]", bit_address, width);
	else if (width == 32)
		text_add(t, "r%" PRIu64, reg);
	else if (width == 1)
		text_add(t, "r%" PRIu64 "[%" PRIu64 "]", reg, low);
	else
		text_add(t, "r%" PRIu64 "[%" PRIu64 ":%" PRIu64 "]", reg, low + width - 1, low);
}

/* Bytes loaded into registers starting at a byte address; high bytes come first. */
static void add_loaded(Text *t, uint64_t byte_address, uint64_t count)
{
	uint64_t parts[8][2];
	size_t n = 0;
	uint64_t reg = byte_address / 4;
	uint64_t low = byte_address % 4;
	uint64_t left = count;

	while (left && n < 8) {
		uint64_t width = 32 - low * 8 < left * 8 ? 32 - low * 8 : left * 8;

		parts[n][0] = reg * 32 + low * 8;
		parts[n][1] = width;
		n++;
		left -= width / 8;
		reg--;
		low = 0;
	}
	if (n == 1) {
		add_reg(t, parts[0][0], parts[0][1]);
		return;
	}
	text_add(t, "{");
	for (size_t i = n; i-- > 0;) {
		add_reg(t, parts[i][0], parts[i][1]);
		if (i)
			text_add(t, ", ");
	}
	text_add(t, "}");
}

static void add_header(Text *t, uint64_t base, int64_t offset)
{
	text_add(t, "h%" PRIu64 "%+" PRId64, base, offset);
}

/* Prefix "[rN.b] " for conditional instructions (nothing for the always-true code). */
static void add_condition(Text *t, uint64_t code)
{
	unsigned selector = (unsigned)(code >> 6);
	bool inverted = (code >> 5) & 1;
	unsigned bit = (unsigned)(code & 31);

	if (code == ALWAYS_CONDITION)
		return;
	text_add(t, "[%s", inverted ? "!" : "");
	if (selector == 0)
		text_add(t, "0.%u] ", bit);
	else if (condition_registers[selector] < 0)
		text_add(t, "q%u.%u] ", selector, bit);
	else
		text_add(t, "r%d.%u] ", condition_registers[selector], bit);
}

static const char *x_suffix(uint64_t word)
{
	return bits(word, 15, 15) ? ".x" : "";
}

static bool explain_command(Text *t, uint64_t word)
{
	uint64_t family = word & 0x7fffff;
	unsigned op = (unsigned)(family & 31);
	const char *name;

	if (family == 0)
		text_add(t, "send");
	else if (family == 0x20)
		text_add(t, "drop");
	else if (family == 7)
		text_add(t, "dup.req");
	else if ((family & 0x1f) == 0 && (family >> 5) >= 2 && (family >> 5) <= 15)
		text_add(t, "drop.err %" PRIu64, (family >> 5) - 2);
	else if ((family & 0x1ff) == 1 && (family >> 9) < 16)
		text_add(t, "dup %" PRIu64, family >> 9);
	else if ((name = lookup_name(op)) || (op >= 19 && op <= 31)) {
		uint64_t extra = (family >> 5) & 0x1ffff;

		if (name)
			text_add(t, "lkup.%s", name);
		else
			text_add(t, "lkup.op%u", op);
		text_add(t, "%s s%" PRIu64 ", #%" PRIu64, (family >> 22) & 1 ? ".h" : "",
			 bits(word, 24, 23), bits(word, 36, 29));
		if (extra)
			text_add(t, ", 0x%" PRIx64, extra);
		if (op == 19)
			text_add(t, " (hazard: wedges the PPU when its condition is false)");
	} else {
		return false;
	}
	return true;
}

static bool explain_transfer(Text *t, uint64_t word)
{
	uint64_t top = word >> 52;

	if (top == 0x070 || top == 0x075 || top == 0x074) {
		uint64_t count = bits(word, 4, 0) + 1;
		uint64_t destination = bits(word, 51, 44);
		int64_t offset = sign_extend(bits(word, 26, 17), 10);

		if (bits(word, 43, 30))
			return false;
		add_condition(t, bits(word, 14, 5));
		if (top == 0x070) {
			text_add(t, "ld%s ", x_suffix(word));
			add_loaded(t, destination, count);
		} else {
			text_add(t, "%s%s %s[%" PRIu64 "..%" PRIu64 "]",
				 top == 0x075 ? "kld" : "xld", x_suffix(word),
				 top == 0x075 ? "key" : "idx", destination,
				 destination + count - 1);
		}
		text_add(t, ", ");
		add_header(t, bits(word, 29, 27), offset);
		return true;
	}
	if (word >> 48 == 0x0400) {
		uint64_t base = (bits(word, 16, 16) << 2) | bits(word, 4, 3);

		text_add(t, "st%s ", x_suffix(word));
		add_header(t, base, sign_extend(bits(word, 14, 5), 10));
		text_add(t, ", ");
		add_loaded(t, bits(word, 40, 33), bits(word, 2, 0) + 1);
		return true;
	}
	if (word >> 48 == 0x0408) {
		uint64_t base = (bits(word, 16, 16) << 2) | bits(word, 4, 3);

		if (bits(word, 47, 30))
			return false;
		text_add(t, "cp%s ", x_suffix(word));
		add_header(t, base, sign_extend(bits(word, 14, 5), 10));
		text_add(t, ", ");
		add_header(t, bits(word, 29, 27), sign_extend(bits(word, 26, 17), 10));
		text_add(t, ", %" PRIu64, bits(word, 2, 0) + 1);
		return true;
	}
	if (top == 0x030) {
		uint64_t count = bits(word, 2, 0) + 1;
		uint64_t immediate = bits(word, 50, 19);
		uint64_t base = (bits(word, 16, 16) << 2) | bits(word, 4, 3);

		if (count > 4 || (immediate >> (count * 8)))
			return false;
		text_add(t, "sti%s ", x_suffix(word));
		add_header(t, base, sign_extend(bits(word, 14, 5), 10));
		text_add(t, ", 0x%" PRIx64 ", %" PRIu64, immediate, count);
		return true;
	}
	return false;
}

static bool explain_move(Text *t, uint64_t word)
{
	uint64_t top = word >> 52;

	if (top == 0x050 && !bits(word, 51, 51)) {
		uint64_t dst = bits(word, 51, 41);
		uint64_t src = bits(word, 40, 30);
		uint64_t width = bits(word, 4, 0) + 1;

		add_condition(t, bits(word, 14, 5));
		if (dst == 1024 && width == 1 && src % 32 == 0 && !bits(word, 15, 15)) {
			text_add(t, "jr r%" PRIu64, src / 32);
			return true;
		}
		if (dst >= 1024)
			return false;
		text_add(t, "mov%s ", x_suffix(word));
		add_reg(t, dst, width);
		text_add(t, ", ");
		add_reg(t, src, width);
		return true;
	}
	if (top == 0x010 && !bits(word, 51, 51)) {
		uint64_t dst = bits(word, 51, 41);

		if (dst >= 1024)
			return false;
		add_condition(t, bits(word, 14, 5));
		text_add(t, "movi%s ", x_suffix(word));
		add_reg(t, dst, bits(word, 4, 0) + 1);
		text_add(t, ", 0x%" PRIx64, bits(word, 40, 25));
		return true;
	}
	if (top == 0x055 || top == 0x054) {
		uint64_t start = bits(word, 51, 44);
		uint64_t count = bits(word, 4, 0) + 1;

		add_condition(t, bits(word, 14, 5));
		text_add(t, "%s%s %s[%" PRIu64 "..%" PRIu64 "], ", top == 0x055 ? "kmov" : "xmov",
			 x_suffix(word), top == 0x055 ? "key" : "idx", start, start + count - 1);
		add_reg(t, bits(word, 40, 30), count * 8);
		return true;
	}
	if (top == 0x015 && bits(word, 11, 5) == ALWAYS_CONDITION && !(word & 0xf000)) {
		uint64_t start = bits(word, 51, 44);
		uint64_t immediate = bits(word, 40, 12);
		uint64_t count = bits(word, 4, 0) + 1;

		if ((immediate >> (count * 8)) || start + count > 48)
			return false;
		text_add(t, "kmovi key[%" PRIu64 "..%" PRIu64 "], 0x%" PRIx64, start,
			 start + count - 1, immediate);
		return true;
	}
	if (top == 0x014) {
		uint64_t start = bits(word, 51, 44);
		uint64_t immediate = (bits(word, 29, 15) << 3) | bits(word, 4, 2);
		uint64_t count = bits(word, 1, 0) + 1;

		if (immediate >> (count * 8))
			return false;
		add_condition(t, bits(word, 14, 5));
		text_add(t, "xmovi idx[%" PRIu64 "..%" PRIu64 "], 0x%" PRIx64, start,
			 start + count - 1, immediate);
		return true;
	}
	if (top == 0x001) {
		uint64_t dst = bits(word, 50, 41);
		uint64_t used = (UINT64_C(1) << 42) - 1;

		if (dst >= 1024 || (word & ~used))
			return false;
		text_add(t, "clr%s ", bits(word, 16, 16) ? ".hi" : "");
		add_reg(t, dst, bits(word, 4, 0) + 1);
		return true;
	}
	return false;
}

static bool explain_alu(Text *t, uint64_t word)
{
	uint64_t top = word >> 52;
	uint64_t dst = bits(word, 51, 41);
	uint64_t src = bits(word, 40, 30);
	uint64_t width = bits(word, 4, 0) + 1;
	uint64_t width2 = bits(word, 9, 5) + 1;
	bool bit51 = bits(word, 51, 51);
	unsigned mode = (unsigned)bits(word, 12, 10);
	char name[16];

	if (top == 0x020 || top == 0x021 || top == 0x022 || top == 0x024 || top == 0x025) {
		uint64_t immediate = bits(word, 29, 14);

		if (dst >= 1024)
			return false;
		if (top == 0x020 || top == 0x021) {
			snprintf(name, sizeof(name), "%s", top == 0x020 ? "addi" : "subi");
		} else if (top == 0x022) {
			if (bits(word, 13, 13) || (!bit51 && mode > 1))
				return false;
			snprintf(name, sizeof(name), "%si",
				 bit51 ? logic_ops[mode] : (mode ? "xnor" : "xor"));
		} else {
			if (bit51 || mode || immediate > 31 || width != width2)
				return false;
			snprintf(name, sizeof(name), "%s", top == 0x024 ? "shli" : "shri");
		}
		text_add(t, "%s ", name);
		add_reg(t, dst, width);
		text_add(t, ", ");
		add_reg(t, src, width2);
		text_add(t, ", 0x%" PRIx64, immediate);
		return true;
	}
	if (top == 0x060 || top == 0x061 || top == 0x062 || top == 0x064 || top == 0x065) {
		uint64_t src2 = bits(word, 29, 19);

		if (dst >= 1024)
			return false;
		if (top == 0x060 || top == 0x061) {
			if (bits(word, 18, 10))
				return false;
			snprintf(name, sizeof(name), "%s", top == 0x060 ? "add" : "sub");
		} else if (top == 0x062) {
			if (bits(word, 18, 13) || (!bit51 && mode > 1) || width != width2)
				return false;
			snprintf(name, sizeof(name), "%s",
				 bit51 ? logic_ops[mode] : (mode ? "xnor" : "xor"));
		} else {
			if (bit51 || bits(word, 18, 10))
				return false;
			snprintf(name, sizeof(name), "%s", top == 0x064 ? "shl" : "shr");
		}
		if (!strcmp(name, "nor") && src == src2) {
			text_add(t, "not ");
			add_reg(t, dst, width);
			text_add(t, ", ");
			add_reg(t, src, width);
			return true;
		}
		text_add(t, "%s ", name);
		add_reg(t, dst, width);
		text_add(t, ", ");
		add_reg(t, src, width);
		text_add(t, ", ");
		add_reg(t, src2, width2);
		return true;
	}
	if (top == 0x068 && (word & 0x3fff) == 0x000f) {
		uint64_t old = bits(word, 29, 19);
		uint64_t new_value = (old & ~UINT64_C(31)) | bits(word, 18, 14);

		text_add(t, "csum ");
		add_reg(t, bits(word, 50, 41), 16);
		text_add(t, ", ");
		add_reg(t, src, 16);
		text_add(t, ", ");
		add_reg(t, old, 16);
		text_add(t, ", ");
		add_reg(t, new_value, 16);
		return true;
	}
	return false;
}

static bool explain_branch(Text *t, uint64_t word)
{
	uint64_t top = word >> 52;

	if (word >> 48 == 0x0108) {
		add_condition(t, bits(word, 14, 5));
		text_add(t, "br %" PRIu64 ", else %" PRIu64, bits(word, 30, 15),
			 bits(word, 46, 31));
		return true;
	}
	if ((top == 0x029 || top == 0x069) && !bits(word, 50, 48)) {
		uint64_t target = (bits(word, 47, 41) << 6) | bits(word, 18, 13);
		unsigned relation = (unsigned)((bits(word, 51, 51) << 3) | bits(word, 12, 10));

		text_add(t, "b.%s ", compare_relations[relation]);
		add_reg(t, bits(word, 40, 30), bits(word, 4, 0) + 1);
		if (top == 0x029) {
			text_add(t, ", 0x%" PRIx64, (bits(word, 29, 19) << 5) | bits(word, 9, 5));
		} else {
			text_add(t, ", ");
			add_reg(t, bits(word, 29, 19), bits(word, 9, 5) + 1);
		}
		text_add(t, ", %" PRIu64, target);
		return true;
	}
	if (word >> 48 == 0x02c0) {
		text_add(t, "loop %" PRIu64 ", %" PRIu64 ", 0x%" PRIx64, bits(word, 31, 16),
			 bits(word, 15, 0), bits(word, 47, 32));
		return true;
	}
	if (word >> 48 == 0x0110) {
		add_condition(t, bits(word, 14, 5));
		text_add(t, "call %" PRIu64, bits(word, 29, 15));
		return true;
	}
	return false;
}

static bool explain_bits(Text *t, uint64_t word)
{
	uint64_t top49 = word >> 49;

	if (top49 == (0x028a >> 1) || top49 == (0x068a >> 1)) {
		bool register_form = top49 == (0x068a >> 1);

		if (register_form && bits(word, 18, 14))
			return false;
		text_add(t, "cset.%s r%" PRIu64 "[%" PRIu64 "], ",
			 cset_relations[bits(word, 13, 10)], 8 + bits(word, 48, 46),
			 bits(word, 45, 41));
		add_reg(t, bits(word, 40, 30), bits(word, 4, 0) + 1);
		text_add(t, ", ");
		if (register_form)
			add_reg(t, bits(word, 29, 19), bits(word, 9, 5) + 1);
		else
			text_add(t, "0x%" PRIx64, bits(word, 29, 14));
		return true;
	}
	if (top49 == (0x02aa >> 1) || top49 == (0x0522 >> 1)) {
		/* Destination bit, source bit, invert flag and enable flag of each move. */
		static const unsigned layout[3][6] = {
			{11, 7, 4, 0, 5, 6},
			{20, 16, 32, 28, 33, 34},
			{45, 41, 25, 21, 26, 27},
		};
		bool three = top49 == (0x02aa >> 1);
		uint64_t reg = 8 + bits(word, 48, 46);
		uint64_t source = bits(word, 40, 35);

		if (!three)
			add_condition(t, bits(word, 14, 5));
		text_add(t, "bmov%s", x_suffix(word));
		for (unsigned g = three ? 0 : 1; g < 3; g++) {
			const unsigned *f = layout[g];
			uint64_t dst_bit = bits(word, f[0], f[1]);
			uint64_t src_bit = bits(word, f[2], f[3]);
			bool invert = bits(word, f[4], f[4]);
			bool enable = bits(word, f[5], f[5]);

			text_add(t, "%s r%" PRIu64 ".%" PRIu64 "=",
				 g == (three ? 0u : 1u) ? "" : ",", reg, dst_bit);
			if (enable)
				text_add(t, "%sr%" PRIu64 ".%" PRIu64, invert ? "!" : "", source,
					 src_bit);
			else
				text_add(t, "%d", invert);
		}
		return true;
	}
	return false;
}

bool ppu_isa_explain(uint64_t word, uint64_t pc, char *out, size_t out_size)
{
	Text t = {out, out_size, 0};

	if (!out_size)
		return false;
	out[0] = 0;
	if (word == UINT64_C(0x0088000000000000)) {
		text_add(&t, "end");
	} else if (word == UINT64_C(0x0510000800000520)) {
		text_add(&t, "ret");
	} else if (word >> 48 == 0x0018) {
		if (!explain_command(&t, word))
			return false;
	} else if (word >> 51 == 1 && (word & 0x1f) == 0x1f && !(word & (1u << 15)) &&
		   !(word & 0xe0)) {
		uint64_t immediate =
			(bits(word, 40, 17) << 8) | (bits(word, 16, 16) << 7) | bits(word, 14, 8);

		text_add(&t, "movw ");
		add_reg(&t, bits(word, 50, 41), bits(word, 4, 0) + 1);
		text_add(&t, ", 0x%" PRIx64, immediate);
	} else if (!explain_branch(&t, word) && !explain_transfer(&t, word) &&
		   !explain_move(&t, word) && !explain_alu(&t, word) && !explain_bits(&t, word)) {
		(void)pc;
		return false;
	}
	return t.len > 0;
}
