// SPDX-License-Identifier: MIT
// PPUC scope, type, control-flow, inline-call, and termination analysis.

#define _POSIX_C_SOURCE 200809L
#include "cc_internal.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	PpuCcSymbol *scopes[64][64];
	size_t counts[64];
	int depth;
	PpuCcSymbol **all;
	size_t all_count;
	size_t all_cap;
	PpuCcProgram *program;
	char *hook;
	PpuCcError *error;
	bool targets[64];
	size_t target_count;
	bool in_function;
	char *return_type;
	size_t function_index;
	bool edges[64][64];
} PpuCcSemantic;

int ppu_cc_type_width(const char *type)
{
	return !strcmp(type, "u8") ? 8 : !strcmp(type, "u16") ? 16 : 32;
}

static uint64_t type_max(const char *type)
{
	return !strcmp(type, "u8") ? 255 : !strcmp(type, "u16") ? 65535 : UINT32_MAX;
}

const char *ppu_cc_infer_type(uint64_t value)
{
	return value <= 255 ? "u8" : value <= 65535 ? "u16" : "u32";
}

static void semerr(PpuCcSemantic *semantic, PpuCcExpr *expr, const char *format, ...)
{
	va_list arguments;

	semantic->error->line = expr->line;
	semantic->error->col = expr->col;
	semantic->error->has_pos = true;
	va_start(arguments, format);
	vsnprintf(semantic->error->msg, sizeof(semantic->error->msg), format, arguments);
	va_end(arguments);
}

static void semerr_stmt(PpuCcSemantic *semantic, PpuCcStmt *stmt, const char *format, ...)
{
	va_list arguments;

	semantic->error->line = stmt->line;
	semantic->error->col = stmt->col;
	semantic->error->has_pos = true;
	va_start(arguments, format);
	vsnprintf(semantic->error->msg, sizeof(semantic->error->msg), format, arguments);
	va_end(arguments);
}

static void push_scope(PpuCcSemantic *semantic)
{
	semantic->depth++;
	semantic->counts[semantic->depth - 1] = 0;
}

static void pop_scope(PpuCcSemantic *semantic)
{
	semantic->depth--;
}

static PpuCcSymbol *lookup(PpuCcSemantic *semantic, const char *name, PpuCcExpr *expr)
{
	for (int scope = semantic->depth - 1; scope >= 0; scope--)
		for (size_t index = 0; index < semantic->counts[scope]; index++)
			if (!strcmp(semantic->scopes[scope][index]->name, name))
				return semantic->scopes[scope][index];
	semerr(semantic, expr, "undefined variable '%s'", name);
	return NULL;
}

static bool declare(PpuCcSemantic *semantic, PpuCcSymbol *symbol)
{
	for (int scope = semantic->depth - 1; scope >= 0; scope--)
		for (size_t index = 0; index < semantic->counts[scope]; index++)
			if (!strcmp(semantic->scopes[scope][index]->name, symbol->name)) {
				semantic->error->line = symbol->token.line;
				semantic->error->col = symbol->token.col;
				semantic->error->has_pos = true;
				ppu_cc_error(semantic->error,
					     "variable '%s' is already declared in this scope",
					     symbol->name);
				return false;
			}
	if (semantic->all_count == semantic->all_cap) {
		semantic->all_cap = semantic->all_cap ? semantic->all_cap * 2 : 32;
		semantic->all =
			ppu_realloc(semantic->all, semantic->all_cap * sizeof(*semantic->all));
	}
	semantic->all[semantic->all_count++] = symbol;
	semantic->scopes[semantic->depth - 1][semantic->counts[semantic->depth - 1]++] = symbol;
	return true;
}

typedef struct {
	bool *bits;
	size_t count;
} Snap;

static Snap snapshot(PpuCcSemantic *semantic)
{
	Snap state = {ppu_malloc(semantic->all_count * sizeof(bool)), semantic->all_count};

	for (size_t index = 0; index < semantic->all_count; index++)
		state.bits[index] = semantic->all[index]->init;
	return state;
}

static void restore_apply(PpuCcSemantic *semantic, Snap state)
{
	for (size_t index = 0; index < state.count; index++)
		semantic->all[index]->init = state.bits[index];
}

static void restore(PpuCcSemantic *semantic, Snap state)
{
	restore_apply(semantic, state);
	free(state.bits);
}

static bool snap_get(Snap state, size_t index)
{
	return index < state.count ? state.bits[index] : false;
}

static const char *check_expr(PpuCcSemantic *semantic, PpuCcExpr *expr, const char *expected);

static bool constant_index(PpuCcSemantic *semantic, PpuCcExpr *expr, const char *what,
			   uint64_t *output)
{
	if (expr->kind != PPU_CC_CONST) {
		semerr(semantic, expr,
		       "%s must be an integer literal; dynamic indexing has no confirmed encoding",
		       what);
		return false;
	}
	*output = expr->u.value;
	return true;
}

static bool is_bit_test(PpuCcExpr *expr)
{
	if (expr->kind != PPU_CC_BINARY || strcmp(expr->u.binary.op, "&"))
		return false;
	PpuCcExpr *mask = expr->u.binary.right;

	return mask->kind == PPU_CC_BINARY && !strcmp(mask->u.binary.op, "<<") &&
	       mask->u.binary.left->kind == PPU_CC_CONST && mask->u.binary.left->u.value == 1;
}

static bool is_comparison(PpuCcExpr *expr)
{
	if (expr->kind != PPU_CC_BINARY)
		return false;
	const char *operator = expr->u.binary.op;

	return !strcmp(operator, "==") || !strcmp(operator, "!=") || !strcmp(operator, "<") ||
	       !strcmp(operator, "<=") || !strcmp(operator, ">") || !strcmp(operator, ">=");
}

static bool constant_value(PpuCcSemantic *semantic, PpuCcExpr *expr, uint64_t *value)
{
	if (expr->kind == PPU_CC_CONST) {
		*value = expr->u.value;
		return true;
	}
	if (expr->kind == PPU_CC_VAR) {
		PpuCcSymbol *symbol = lookup(semantic, expr->name, expr);

		if (!symbol)
			return false;
		expr->u.var = symbol;
		if (symbol->has_constant) {
			*value = symbol->constant_value;
			return true;
		}
	}
	return false;
}

static bool check_condition(PpuCcSemantic *semantic, PpuCcExpr *expr)
{
	if (is_comparison(expr)) {
		const char *operator = expr->u.binary.op;
		PpuCcExpr *operand = NULL;
		PpuCcExpr *constant = NULL;

		uint64_t left_constant = 0;
		uint64_t right_constant = 0;
		bool left_is_constant =
			constant_value(semantic, expr->u.binary.left, &left_constant);
		bool right_is_constant =
			constant_value(semantic, expr->u.binary.right, &right_constant);

		if (left_is_constant && !right_is_constant) {
			operand = expr->u.binary.right;
			constant = expr->u.binary.left;
		} else if (right_is_constant && !left_is_constant) {
			operand = expr->u.binary.left;
			constant = expr->u.binary.right;
		} else if (left_is_constant && right_is_constant) {
			semerr(semantic, expr,
			       "constant-variable equality is required; constant folding is not "
			       "implemented");
			return false;
		} else {
			semerr(semantic, expr,
			       "CBR compares one value with an immediate; variable-variable "
			       "comparisons are unsupported");
			return false;
		}
		int source_bit = 0;
		int field_width = 0;
		const char *value_type = NULL;

		if (operand->kind == PPU_CC_FIELD) {
			const char *base_type = check_expr(semantic, operand->u.field.base, NULL);

			if (!base_type)
				return false;
			if (operand->u.field.lsb < 0 ||
			    operand->u.field.msb < operand->u.field.lsb ||
			    operand->u.field.msb >= ppu_cc_type_width(base_type)) {
				semerr(semantic, operand,
				       "register field must be nonempty and inside 0..%d",
				       ppu_cc_type_width(base_type) - 1);
				return false;
			}
			source_bit = operand->u.field.lsb;
			field_width = operand->u.field.msb - operand->u.field.lsb + 1;
			value_type = field_width <= 8 ? "u8" : field_width <= 16 ? "u16" : "u32";
		} else {
			value_type = check_expr(semantic, operand, NULL);
		}
		if (!value_type || !check_expr(semantic, constant, value_type))
			return false;
		uint64_t immediate = left_is_constant ? left_constant : right_constant;

		if (immediate > 65535) {
			semerr(semantic, constant,
			       "comparison immediate 0x%" PRIx64
			       " exceeds the confirmed CBR range 0..65535",
			       immediate);
			return false;
		}
		if ((!strcmp(operator, "<") || !strcmp(operator, "<=") || !strcmp(operator, ">") ||
		     !strcmp(operator, ">=")) &&
		    strcmp(value_type, "u8") && strcmp(value_type, "u16")) {
			semerr(semantic, expr,
			       "extended compares are verified only for u8/u16 fields");
			return false;
		}
		PpuCcCondition *condition = ppu_calloc(1, sizeof(*condition));

		condition->kind = ppu_cc_strdup(!strcmp(operator, "==")	  ? "eq"
						: !strcmp(operator, "!=") ? "ne"
						: !strcmp(operator, "<")  ? "lt"
						: !strcmp(operator, "<=") ? "le"
						: !strcmp(operator, ">")  ? "gt"
									  : "ge");
		condition->operand = operand;
		condition->value_type = ppu_cc_strdup(value_type);
		condition->immediate = immediate;
		condition->src_bit = source_bit;
		condition->field_width = field_width;
		expr->condition = condition;
		return true;
	}
	if (is_bit_test(expr)) {
		PpuCcExpr *mask = expr->u.binary.right;

		if (mask->u.binary.right->kind != PPU_CC_CONST) {
			semerr(semantic, mask->u.binary.right,
			       "bit-test shift n must be an integer literal");
			return false;
		}
		int bit = (int)mask->u.binary.right->u.value;

		if (bit < 0 || bit > 31) {
			semerr(semantic, mask->u.binary.right, "bit-test shift must be in 0..31");
			return false;
		}
		const char *value_type = check_expr(semantic, expr->u.binary.left, NULL);

		if (!value_type)
			return false;
		if (bit >= ppu_cc_type_width(value_type)) {
			semerr(semantic, mask->u.binary.right, "bit %d is outside %s", bit,
			       value_type);
			return false;
		}
		PpuCcCondition *condition = ppu_calloc(1, sizeof(*condition));

		condition->kind = ppu_cc_strdup("bit");
		condition->operand = expr->u.binary.left;
		condition->value_type = ppu_cc_strdup(value_type);
		condition->bit = bit;
		expr->condition = condition;
		return true;
	}
	semerr(semantic, expr, "condition must be a comparison or the bit test 'x & (1 << n)'");
	return false;
}

static bool check_bool_expr(PpuCcSemantic *semantic, PpuCcExpr *expr)
{
	if (expr->kind == PPU_CC_UNARY) {
		if (strcmp(expr->u.unary.op, "!")) {
			semerr(semantic, expr, "unsupported unary operator '%s'", expr->u.unary.op);
			return false;
		}
		return check_bool_expr(semantic, expr->u.unary.operand);
	}
	if (expr->kind == PPU_CC_BINARY &&
	    (!strcmp(expr->u.binary.op, "&&") || !strcmp(expr->u.binary.op, "||")))
		return check_bool_expr(semantic, expr->u.binary.left) &&
		       check_bool_expr(semantic, expr->u.binary.right);
	if (is_comparison(expr) || is_bit_test(expr))
		return check_condition(semantic, expr);
	return check_expr(semantic, expr, NULL) != NULL;
}

static PpuCcFunction *find_function(PpuCcSemantic *semantic, const char *name)
{
	for (size_t index = 0; index < semantic->program->function_count; index++)
		if (!strcmp(semantic->program->functions[index]->name, name))
			return semantic->program->functions[index];
	return NULL;
}

static const char *check_expr(PpuCcSemantic *semantic, PpuCcExpr *expr, const char *expected)
{
	if (expr->kind == PPU_CC_CONST) {
		if (expected) {
			if (expr->u.value > type_max(expected)) {
				semerr(semantic, expr, "constant 0x%" PRIx64 " does not fit %s",
				       expr->u.value, expected);
				return NULL;
			}
			return expected;
		}
		return ppu_cc_infer_type(expr->u.value);
	}
	if (expr->kind == PPU_CC_VAR) {
		PpuCcSymbol *symbol = lookup(semantic, expr->name, expr);

		if (!symbol)
			return NULL;
		expr->u.var = symbol;
		if (!symbol->init) {
			semerr(semantic, expr, "variable '%s' may be used before initialization",
			       expr->name);
			return NULL;
		}
		if (expected && strcmp(symbol->type, expected)) {
			semerr(semantic, expr, "type mismatch: %s is %s, expected %s", expr->name,
			       symbol->type, expected);
			return NULL;
		}
		return symbol->type;
	}
	if (expr->kind == PPU_CC_PACKET) {
		if (strcmp(expr->u.packet.type, "u8") && strcmp(expr->u.packet.type, "u16") &&
		    strcmp(expr->u.packet.type, "u32")) {
			semerr(semantic, expr, "packet load type must be u8, u16, or u32");
			return NULL;
		}
		if (!strcmp(expr->u.packet.layer, "l4")) {
			semerr(semantic, expr,
			       "not supported until hardware-verified: L4 packet-load "
			       "base/encoding is unknown; ASM.md documents only header/L3 LD_PKT "
			       "offsets (feature 'l4_packet_loads' is disabled)");
			return NULL;
		}
		uint64_t base =
			!strcmp(expr->u.packet.layer, "hdr") || !strcmp(expr->u.packet.layer, "l2")
				? 0x2900
			: !strcmp(expr->u.packet.layer, "l3") ? 0x2800
							      : UINT64_MAX;

		if (base == UINT64_MAX) {
			semerr(semantic, expr, "packet layer must be l2, l3, l4, or hdr");
			return NULL;
		}
		uint64_t index = 0;

		if (!constant_index(semantic, expr->u.packet.index, "packet index", &index))
			return NULL;
		uint64_t offset = base + 2 * index;
		uint64_t width = (uint64_t)ppu_cc_type_width(expr->u.packet.type) / 8;

		if (offset >= 0x3000 || offset + width > 0x3000) {
			semerr(semantic, expr,
			       "packet index produces an LD_PKT offset outside 0..0x2fff");
			return NULL;
		}
		if (expected && strcmp(expected, expr->u.packet.type)) {
			semerr(semantic, expr, "type mismatch: packet load is %s, expected %s",
			       expr->u.packet.type, expected);
			return NULL;
		}
		return expr->u.packet.type;
	}
	if (expr->kind == PPU_CC_META) {
		uint64_t offset = 0;

		if (!constant_index(semantic, expr->u.offset, "metadata offset", &offset))
			return NULL;
		if (offset >= 0x2000) {
			semerr(semantic, expr, "metadata offset must be in 0..0x1fff");
			return NULL;
		}
		if (expected && strcmp(expected, "u32")) {
			semerr(semantic, expr,
			       "metadata loads produce u32; no truncating conversion is available");
			return NULL;
		}
		return "u32";
	}
	if (expr->kind == PPU_CC_FIELD) {
		semerr(semantic, expr,
		       "register fields are currently allowed only in if conditions");
		return NULL;
	}
	if (expr->kind == PPU_CC_ASSIGN_EXPR) {
		if (expr->u.assign.target->kind != PPU_CC_VAR) {
			semerr(semantic, expr, "assignment expressions require a variable target");
			return NULL;
		}
		PpuCcSymbol *symbol =
			lookup(semantic, expr->u.assign.target->name, expr->u.assign.target);

		if (!symbol)
			return NULL;
		if (symbol->is_const) {
			semerr(semantic, expr, "cannot assign to const variable '%s'",
			       symbol->name);
			return NULL;
		}
		expr->u.assign.target->u.var = symbol;
		if (!check_expr(semantic, expr->u.assign.value, symbol->type))
			return NULL;
		symbol->init = true;
		return symbol->type;
	}
	if (expr->kind == PPU_CC_UNARY) {
		semerr(semantic, expr, "boolean operators are allowed only in conditions");
		return NULL;
	}
	if (expr->kind == PPU_CC_CALL) {
		PpuCcFunction *function = find_function(semantic, expr->u.call.name);

		if (!function) {
			semerr(semantic, expr, "undefined inline function '%s'", expr->u.call.name);
			return NULL;
		}
		if (expr->u.call.arg_count != function->param_count) {
			semerr(semantic, expr,
			       "inline function '%s' expects %zu arguments, got %zu",
			       function->name, function->param_count, expr->u.call.arg_count);
			return NULL;
		}
		for (size_t index = 0; index < expr->u.call.arg_count; index++)
			if (!check_expr(semantic, expr->u.call.args[index],
					function->params[index].type))
				return NULL;
		if (semantic->in_function) {
			size_t callee = 0;

			while (callee < semantic->program->function_count &&
			       semantic->program->functions[callee] != function)
				callee++;

			semantic->edges[semantic->function_index][callee] = true;
		}
		expr->u.call.function = function;
		if (expected && strcmp(expected, function->return_type)) {
			semerr(semantic, expr,
			       "type mismatch: inline function returns %s, expected %s",
			       function->return_type, expected);
			return NULL;
		}
		return function->return_type;
	}
	if (expr->kind == PPU_CC_BINARY) {
		const char *operator = expr->u.binary.op;

		if (is_comparison(expr)) {
			semerr(semantic, expr, "comparisons are allowed only in if conditions");
			return NULL;
		}
		if (!strcmp(operator, "&&") || !strcmp(operator, "||")) {
			semerr(semantic, expr, "boolean operators are allowed only in conditions");
			return NULL;
		}
		if (!strcmp(operator, "|")) {
			semerr(semantic, expr, "bitwise OR is not hardware-verified");
			return NULL;
		}
		if (!strcmp(operator, "<<")) {
			semerr(semantic, expr,
			       "shifts are supported only in the bit-test form 'x & (1 << n)'");
			return NULL;
		}
		if (strcmp(operator, "+") && strcmp(operator, "-") && strcmp(operator, "&")) {
			semerr(semantic, expr, "unsupported binary operator '%s'", operator);
			return NULL;
		}
		const char *left_type = check_expr(semantic, expr->u.binary.left, NULL);
		const char *right_type = check_expr(semantic, expr->u.binary.right, NULL);

		if (!left_type || !right_type)
			return NULL;
		if (expr->u.binary.left->kind == PPU_CC_CONST &&
		    expr->u.binary.right->kind == PPU_CC_CONST) {
			semerr(semantic, expr, "constant folding is not implemented");
			return NULL;
		}
		const char *result = expr->u.binary.left->kind == PPU_CC_CONST	  ? right_type
				     : expr->u.binary.right->kind == PPU_CC_CONST ? left_type
										  : left_type;

		if (expr->u.binary.left->kind != PPU_CC_CONST &&
		    expr->u.binary.right->kind != PPU_CC_CONST && strcmp(left_type, right_type)) {
			semerr(semantic, expr, "binary operands must have the same type");
			return NULL;
		}
		if (expr->u.binary.left->kind == PPU_CC_CONST &&
		    !check_expr(semantic, expr->u.binary.left, result))
			return NULL;
		if (expr->u.binary.right->kind == PPU_CC_CONST &&
		    !check_expr(semantic, expr->u.binary.right, result))
			return NULL;
		if (expected && strcmp(result, expected)) {
			semerr(semantic, expr, "binary expression produces %s, expected %s", result,
			       expected);
			return NULL;
		}
		if (!strcmp(operator, "+") || !strcmp(operator, "-")) {
			if (!strcmp(result, "u32")) {
				semerr(semantic, expr,
				       "32-bit arithmetic is not hardware-verified; use u8 or u16");
				return NULL;
			}
			bool left_value = expr->u.binary.left->kind != PPU_CC_CONST;
			bool right_value = expr->u.binary.right->kind != PPU_CC_CONST;

			if (!strcmp(operator, "-") && !left_value) {
				semerr(semantic, expr,
				       "subtraction requires a variable on the left");
				return NULL;
			}
			if (left_value && right_value &&
			    (strcmp(operator, "+") || strcmp(result, "u8"))) {
				semerr(semantic, expr,
				       "register-register arithmetic is verified only for u8 "
				       "addition");
				return NULL;
			}
		}
		return result;
	}
	semerr(semantic, expr, "unsupported expression");
	return NULL;
}

static bool check_packet_walk(PpuCcSemantic *semantic, PpuCcExpr *expr);

static bool check_packet_stmt(PpuCcSemantic *semantic, PpuCcStmt *stmt)
{
	if (!stmt)
		return true;
	switch (stmt->kind) {
	case PPU_CC_BLOCK:
		for (size_t index = 0; index < stmt->u.block.count; index++)
			if (!check_packet_stmt(semantic, stmt->u.block.items[index]))
				return false;
		return true;
	case PPU_CC_DECL:
		return check_packet_walk(semantic, stmt->u.decl.initializer);
	case PPU_CC_ASSIGN:
		return check_packet_walk(semantic, stmt->u.assign.target) &&
		       check_packet_walk(semantic, stmt->u.assign.value);
	case PPU_CC_IF:
		return check_packet_walk(semantic, stmt->u.if_stmt.condition) &&
		       check_packet_stmt(semantic, stmt->u.if_stmt.then_body) &&
		       check_packet_stmt(semantic, stmt->u.if_stmt.else_body);
	case PPU_CC_WHILE:
		return check_packet_walk(semantic, stmt->u.while_stmt.condition) &&
		       check_packet_stmt(semantic, stmt->u.while_stmt.body);
	case PPU_CC_FOR:
		return check_packet_stmt(semantic, stmt->u.for_stmt.initializer) &&
		       check_packet_walk(semantic, stmt->u.for_stmt.condition) &&
		       check_packet_walk(semantic, stmt->u.for_stmt.post) &&
		       check_packet_stmt(semantic, stmt->u.for_stmt.body);
	case PPU_CC_DO:
		return check_packet_stmt(semantic, stmt->u.do_stmt.body) &&
		       check_packet_walk(semantic, stmt->u.do_stmt.condition);
	case PPU_CC_SWITCH:
		return check_packet_walk(semantic, stmt->u.switch_stmt.selector) &&
		       check_packet_stmt(semantic, stmt->u.switch_stmt.body);
	case PPU_CC_CASE:
		return check_packet_stmt(semantic, stmt->u.case_stmt.body);
	case PPU_CC_DROP:
	case PPU_CC_SET_L2_TCI:
	case PPU_CC_RETURN:
		return check_packet_walk(semantic, stmt->u.call.argument);
	default:
		return true;
	}
}

static bool check_packet_walk(PpuCcSemantic *semantic, PpuCcExpr *expr)
{
	if (!expr)
		return true;
	if (expr->kind == PPU_CC_PACKET) {
		bool l3 = !strcmp(semantic->hook, "routed_fastpath") &&
			  !strcmp(expr->u.packet.layer, "l3");

		if (!l3) {
			semerr(semantic, expr, "pkt.%s loads are not available at hook %s: %s",
			       expr->u.packet.layer, semantic->hook,
			       !strcmp(semantic->hook, "routed_fastpath")
				       ? "only L3-relative loads are verified at PC 935 (r6[23:16] "
					 "= L3 start)"
			       : !strcmp(semantic->hook, "lan_ingress")
				       ? "r6 packet bases at PC 10 have not been verified"
				       : "r6 is 0 at the PC 561 entry; packet bases are set later "
					 "(PC 595/642)");
			return false;
		}
	}
	if (expr->kind == PPU_CC_FIELD)
		return check_packet_walk(semantic, expr->u.field.base);
	if (expr->kind == PPU_CC_META)
		return check_packet_walk(semantic, expr->u.offset);
	if (expr->kind == PPU_CC_PACKET)
		return check_packet_walk(semantic, expr->u.packet.index);
	if (expr->kind == PPU_CC_UNARY)
		return check_packet_walk(semantic, expr->u.unary.operand);
	if (expr->kind == PPU_CC_ASSIGN_EXPR)
		return check_packet_walk(semantic, expr->u.assign.target) &&
		       check_packet_walk(semantic, expr->u.assign.value);
	if (expr->kind == PPU_CC_BINARY)
		return check_packet_walk(semantic, expr->u.binary.left) &&
		       check_packet_walk(semantic, expr->u.binary.right);
	if (expr->kind == PPU_CC_CALL) {
		for (size_t index = 0; index < expr->u.call.arg_count; index++)
			if (!check_packet_walk(semantic, expr->u.call.args[index]))
				return false;
	}
	return true;
}

static bool has_loop_target(PpuCcSemantic *semantic)
{
	for (size_t index = semantic->target_count; index > 0; index--)
		if (semantic->targets[index - 1])
			return true;
	return false;
}

static bool check_stmt(PpuCcSemantic *semantic, PpuCcStmt *stmt)
{
	if (stmt->kind == PPU_CC_BLOCK) {
		push_scope(semantic);
		bool terminates = false;

		for (size_t index = 0; index < stmt->u.block.count; index++) {
			PpuCcStmt *item = stmt->u.block.items[index];

			terminates = check_stmt(semantic, item);
			if (terminates && index + 1 < stmt->u.block.count) {
				semerr_stmt(semantic, stmt->u.block.items[index + 1],
					    "unreachable statement after return/trap or a fully "
					    "terminating if");
				pop_scope(semantic);
				return false;
			}
		}
		pop_scope(semantic);
		return terminates;
	}
	if (stmt->kind == PPU_CC_DECL) {
		PpuCcSymbol *symbol = stmt->u.decl.symbol;

		symbol->name = ppu_cc_strdup(stmt->u.decl.name);
		symbol->type = ppu_cc_strdup(stmt->u.decl.type);
		symbol->token = (PpuCcToken){.line = stmt->line, .col = stmt->col};
		symbol->reg = -1;
		if (!declare(semantic, symbol))
			return false;
		if (stmt->u.decl.initializer) {
			if (!check_expr(semantic, stmt->u.decl.initializer, symbol->type))
				return false;
			symbol->init = true;
			if (symbol->is_const && stmt->u.decl.initializer->kind == PPU_CC_CONST) {
				symbol->has_constant = true;
				symbol->constant_value = stmt->u.decl.initializer->u.value;
			}
		}
		return false;
	}
	if (stmt->kind == PPU_CC_ASSIGN) {
		if (!stmt->u.assign.value) {
			semerr_stmt(semantic, stmt, "expected assignment after expression");
			return false;
		}
		if (stmt->u.assign.target->kind == PPU_CC_VAR) {
			PpuCcSymbol *symbol = lookup(semantic, stmt->u.assign.target->name,
						     stmt->u.assign.target);

			if (!symbol)
				return false;
			stmt->u.assign.target->u.var = symbol;
			if (symbol->is_const) {
				semerr(semantic, stmt->u.assign.target,
				       "cannot assign to const variable '%s'", symbol->name);
				return false;
			}
			if (!check_expr(semantic, stmt->u.assign.value, symbol->type))
				return false;
			symbol->init = true;
			return false;
		}
		if (stmt->u.assign.target->kind == PPU_CC_META) {
			uint64_t offset = 0;

			if (!constant_index(semantic, stmt->u.assign.target->u.offset,
					    "metadata store offset", &offset))
				return false;
			if (offset < 0x1800 || offset > 0x18f8 || (offset & 7)) {
				semerr(semantic, stmt->u.assign.target,
				       "metadata stores require an 8-aligned offset in "
				       "0x1800..0x18f8");
				return false;
			}
			if (offset & 15) {
				semerr(semantic, stmt->u.assign.target,
				       "metadata stores currently support only the verified 0x1b "
				       "form (offset bit 3 clear)");
				return false;
			}
			if (!check_expr(semantic, stmt->u.assign.value, "u32"))
				return false;
			return false;
		}
		if (stmt->u.assign.target->kind == PPU_CC_PACKET) {
			check_expr(semantic, stmt->u.assign.target, NULL);
			semerr(semantic, stmt->u.assign.target,
			       "only set_l2_tci(expression) packet stores are supported; other "
			       "packet offsets are unverified");
			return false;
		}
		semerr_stmt(semantic, stmt,
			    "assignment target must be a variable, packet load, or metadata load");
		return false;
	}
	if (stmt->kind == PPU_CC_IF) {
		if (!check_bool_expr(semantic, stmt->u.if_stmt.condition))
			return false;
		stmt->semantic_condition = stmt->u.if_stmt.condition->condition;
		Snap input = snapshot(semantic);
		bool then_terminates = check_stmt(semantic, stmt->u.if_stmt.then_body);
		Snap then_state = snapshot(semantic);
		bool else_terminates = false;

		if (stmt->u.if_stmt.else_body) {
			restore_apply(semantic, input);
			else_terminates = check_stmt(semantic, stmt->u.if_stmt.else_body);
		}
		Snap else_state = snapshot(semantic);

		if (then_terminates && else_terminates) {
			restore(semantic, input);
			free(then_state.bits);
			free(else_state.bits);
			return true;
		}
		if (then_terminates) {
			restore(semantic, else_state);
			free(then_state.bits);
		} else if (else_terminates) {
			restore(semantic, then_state);
			free(else_state.bits);
		} else {
			for (size_t index = 0; index < semantic->all_count; index++)
				semantic->all[index]->init =
					snap_get(then_state, index) && snap_get(else_state, index);
			free(then_state.bits);
			free(else_state.bits);
		}
		free(input.bits);
		return false;
	}
	if (stmt->kind == PPU_CC_RETURN) {
		if (semantic->in_function) {
			if (!stmt->u.call.argument) {
				semerr_stmt(semantic, stmt,
					    "inline function '%s' must return a %s value",
					    semantic->return_type, semantic->return_type);
				return false;
			}
			return check_expr(semantic, stmt->u.call.argument, semantic->return_type) !=
			       NULL;
		}
		if (stmt->u.call.argument) {
			semerr_stmt(semantic, stmt, "hook return takes no value; use 'return;'");
			return false;
		}
		return true;
	}
	if (stmt->kind == PPU_CC_TRAP)
		return true;
	if (stmt->kind == PPU_CC_DROP) {
		if (strcmp(semantic->hook, "routed_fastpath")) {
			semerr_stmt(semantic, stmt,
				    "drop() is supported only at hook routed_fastpath (PC 935)");
			return false;
		}
		if (stmt->u.call.argument) {
			semerr_stmt(semantic, stmt, "drop() takes no arguments; use 'drop();'");
			return false;
		}
		return true;
	}
	if (stmt->kind == PPU_CC_SET_L2_TCI) {
		if (!stmt->u.call.argument) {
			semerr_stmt(semantic, stmt, "set_l2_tci() takes exactly one argument");
			return false;
		}
		return check_expr(semantic, stmt->u.call.argument, NULL) != NULL ? false : true;
	}
	if (stmt->kind == PPU_CC_WHILE) {
		if (!check_bool_expr(semantic, stmt->u.while_stmt.condition))
			return false;
		Snap input = snapshot(semantic);

		push_scope(semantic);
		semantic->targets[semantic->target_count++] = true;
		check_stmt(semantic, stmt->u.while_stmt.body);
		semantic->target_count--;
		pop_scope(semantic);
		restore(semantic, input);
		return false;
	}
	if (stmt->kind == PPU_CC_DO) {
		Snap input = snapshot(semantic);

		push_scope(semantic);
		semantic->targets[semantic->target_count++] = true;
		bool body_terminates = check_stmt(semantic, stmt->u.do_stmt.body);
		Snap body_state = snapshot(semantic);
		semantic->target_count--;
		pop_scope(semantic);
		if (!check_bool_expr(semantic, stmt->u.do_stmt.condition)) {
			free(input.bits);
			free(body_state.bits);
			return false;
		}
		if (body_terminates) {
			restore(semantic, input);
			free(body_state.bits);
			return true;
		}
		restore(semantic, body_state);
		free(input.bits);
		return false;
	}
	if (stmt->kind == PPU_CC_FOR) {
		Snap input = snapshot(semantic);

		push_scope(semantic);
		if (stmt->u.for_stmt.initializer) {
			check_stmt(semantic, stmt->u.for_stmt.initializer);
			if (semantic->error->msg[0])
				goto fail_for;
		}
		if (stmt->u.for_stmt.condition &&
		    !check_bool_expr(semantic, stmt->u.for_stmt.condition))
			goto fail_for;
		push_scope(semantic);
		semantic->targets[semantic->target_count++] = true;
		check_stmt(semantic, stmt->u.for_stmt.body);
		semantic->target_count--;
		pop_scope(semantic);
		if (stmt->u.for_stmt.post && !check_expr(semantic, stmt->u.for_stmt.post, NULL))
			goto fail_for;
		pop_scope(semantic);
		restore(semantic, input);
		return false;
	fail_for:
		pop_scope(semantic);
		free(input.bits);
		return false;
	}
	if (stmt->kind == PPU_CC_BREAK) {
		if (!semantic->target_count) {
			semerr_stmt(semantic, stmt, "break is valid only inside a loop or switch");
			return false;
		}
		return false;
	}
	if (stmt->kind == PPU_CC_CONTINUE) {
		if (!has_loop_target(semantic)) {
			semerr_stmt(semantic, stmt, "continue is valid only inside a loop");
			return false;
		}
		return false;
	}
	if (stmt->kind == PPU_CC_SWITCH) {
		const char *selector_type =
			check_expr(semantic, stmt->u.switch_stmt.selector, NULL);

		if (!selector_type)
			return false;
		Snap input = snapshot(semantic);
		bool has_default = false;
		bool all_terminate = true;
		uint64_t values[256];
		size_t value_count = 0;

		semantic->targets[semantic->target_count++] = false;
		for (size_t index = 0; index < stmt->u.switch_stmt.body->u.block.count; index++) {
			PpuCcStmt *case_stmt = stmt->u.switch_stmt.body->u.block.items[index];

			if (case_stmt->u.case_stmt.is_default) {
				if (has_default) {
					semerr_stmt(semantic, case_stmt,
						    "switch has more than one default label");
					semantic->target_count--;
					free(input.bits);
					return false;
				}
				has_default = true;
			} else {
				if (case_stmt->u.case_stmt.value > type_max(selector_type) ||
				    case_stmt->u.case_stmt.value > 65535) {
					semerr_stmt(
						semantic, case_stmt,
						"case value must fit %s and the verified 0..65535 "
						"CBR range",
						selector_type);
					semantic->target_count--;
					free(input.bits);
					return false;
				}
				for (size_t previous = 0; previous < value_count; previous++)
					if (values[previous] == case_stmt->u.case_stmt.value) {
						semerr_stmt(semantic, case_stmt,
							    "duplicate switch case value");
						semantic->target_count--;
						free(input.bits);
						return false;
					}
				values[value_count++] = case_stmt->u.case_stmt.value;
			}
			restore_apply(semantic, input);
			if (!check_stmt(semantic, case_stmt->u.case_stmt.body))
				all_terminate = false;
		}
		semantic->target_count--;
		if (all_terminate && has_default) {
			restore(semantic, input);
			return true;
		}
		restore(semantic, input);
		return false;
	}
	if (stmt->kind == PPU_CC_CASE) {
		semerr_stmt(semantic, stmt, "case/default labels are valid only inside switch");
		return false;
	}
	semerr_stmt(semantic, stmt, "unsupported statement");
	return false;
}

static bool analyze_function(PpuCcProgram *program, PpuCcFunction *function, size_t index,
			     PpuCcError *error)
{
	PpuCcSemantic semantic = {0};

	semantic.program = program;
	semantic.error = error;
	semantic.in_function = true;
	semantic.return_type = function->return_type;
	semantic.function_index = index;
	push_scope(&semantic);
	for (size_t param = 0; param < function->param_count; param++) {
		PpuCcSymbol *symbol = &function->params[param];

		symbol->reg = -1;
		symbol->init = true;
		if (!declare(&semantic, symbol))
			goto fail;
	}
	if (!check_stmt(&semantic, function->body)) {
		if (!error->msg[0])
			semerr_stmt(&semantic, function->body,
				    "inline function '%s' must return a %s value on every path",
				    function->name, function->return_type);
		goto fail;
	}
	memcpy(program->call_edges[index], semantic.edges[index], sizeof(semantic.edges[index]));
	free(semantic.all);
	return true;
fail:
	free(semantic.all);
	return false;
}

static bool visit_call_graph(PpuCcProgram *program, size_t index, unsigned char state[64],
			     PpuCcError *error)
{
	state[index] = 1;
	for (size_t callee = 0; callee < program->function_count; callee++) {
		if (!program->call_edges[index][callee])
			continue;
		if (state[callee] == 1) {
			PpuCcFunction *function = program->functions[callee];

			error->line = function->line;
			error->col = function->col;
			error->has_pos = true;
			ppu_cc_error(error, "recursive inline function '%s' is not supported",
				     function->name);
			return false;
		}
		if (!state[callee] && !visit_call_graph(program, callee, state, error))
			return false;
	}
	state[index] = 2;
	return true;
}

static bool detect_call_cycles(PpuCcProgram *program, PpuCcError *error)
{
	unsigned char state[64] = {0};

	for (size_t index = 0; index < program->function_count; index++)
		if (!state[index] && !visit_call_graph(program, index, state, error))
			return false;
	return true;
}

static bool analyze_program(PpuCcProgram *program, PpuCcError *error)
{
	for (size_t index = 0; index < program->function_count; index++) {
		PpuCcFunction *function = program->functions[index];

		for (size_t previous = 0; previous < index; previous++)
			if (!strcmp(program->functions[previous]->name, function->name)) {
				error->line = function->line;
				error->col = function->col;
				error->has_pos = true;
				ppu_cc_error(error, "duplicate inline function '%s'",
					     function->name);
				return false;
			}
	}
	if (strcmp(program->hook, "lan_ingress") && strcmp(program->hook, "lan_egress") &&
	    strcmp(program->hook, "routed_fastpath")) {
		error->line = program->line;
		error->col = program->col;
		error->has_pos = true;
		ppu_cc_error(error,
			     "unknown hook '%s'; expected lan_ingress (10), lan_egress (561), or "
			     "routed_fastpath (935)",
			     program->hook);
		return false;
	}
	PpuCcSemantic semantic = {0};

	semantic.program = program;
	semantic.error = error;
	semantic.hook = program->hook;
	for (size_t index = 0; index < program->function_count; index++)
		if (!analyze_function(program, program->functions[index], index, error))
			return false;
	if (!detect_call_cycles(program, error))
		return false;
	for (size_t index = 0; index < program->function_count; index++)
		if (!check_packet_stmt(&semantic, program->functions[index]->body))
			return false;
	push_scope(&semantic);
	bool terminates = check_stmt(&semantic, program->body);
	pop_scope(&semantic);
	if (error->msg[0]) {
		free(semantic.all);
		return false;
	}
	if (!terminates) {
		semerr_stmt(&semantic, program->body,
			    "every program path must end in return; or trap(); add a terminator");
		free(semantic.all);
		return false;
	}
	bool packet_ok = check_packet_stmt(&semantic, program->body);

	free(semantic.all);
	return packet_ok;
}

bool ppu_cc_analyze(PpuCcProgram *program, PpuCcError *error)
{
	return analyze_program(program, error);
}
