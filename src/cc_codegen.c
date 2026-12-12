// SPDX-License-Identifier: MIT
// PPUC register allocation and assembler-text generation.

#define _POSIX_C_SOURCE 200809L
#include "cc_internal.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int alloc_reg(PpuCcGenerator *g, PpuCcExpr *x)
{
	for (size_t i = 0; i < g->pool_count; i++)
		if (g->avail[i]) {
			g->avail[i] = false;
			return g->pool[i];
		}
	ppu_cc_error_at(g->error, x->line, x->col,
			"register pool exhausted; provide more registers with --unsafe-regs");
	return -1;
}

static void release_reg(PpuCcGenerator *g, int r)
{
	for (size_t i = 0; i < g->pool_count; i++)
		if (g->pool[i] == r) {
			g->avail[i] = true;
			return;
		}
}

static void emit(PpuCcGenerator *g, const char *text, uint64_t reads, uint64_t writes)
{
	if (g->last_writes & reads) {
		ppu_buf_puts(&g->lines, "nop\n");
		g->instruction_count++;
		g->last_writes = 0;
	}
	ppu_buf_puts(&g->lines, text);
	ppu_buf_putc(&g->lines, '\n');
	g->instruction_count++;
	g->last_writes = writes;
}

static void mark(PpuCcGenerator *g, const char *label)
{
	ppu_buf_printf(&g->lines, "%s:\n", label);
}

static void label(PpuCcGenerator *g, const char *purpose, char out[64])
{
	g->label_counter++;
	snprintf(out, 64, "ppuc_%s_%u", purpose, g->label_counter);
}

static const char *expr_type(PpuCcExpr *x);
static void materialize(PpuCcGenerator *g, PpuCcExpr *x, int dst);
static void gen_stmt(PpuCcGenerator *g, PpuCcStmt *s);
static void gen_condition_mode(PpuCcGenerator *g, PpuCcExpr *expr, const char *yes_label,
			       const char *no_label, bool complete);

static void operand_reg(PpuCcGenerator *g, PpuCcExpr *x, int *reg, bool *temp)
{
	if (x->kind == PPU_CC_VAR && x->u.var && x->u.var->reg >= 0) {
		*reg = x->u.var->reg;
		*temp = false;
		return;
	}
	*reg = alloc_reg(g, x);
	if (*reg < 0)
		return;
	materialize(g, x, *reg);
	*temp = true;
}

static void emit_constant(PpuCcGenerator *g, int r, uint64_t v)
{
	char b[128];
	uint64_t hi = (v >> 16) & 0xffff;
	uint64_t lo = v & 0xffff;
	snprintf(b, sizeof(b), "movi r%d[31:16], 0x%" PRIx64, r, hi);
	emit(g, b, 0, UINT64_C(1) << r);
	snprintf(b, sizeof(b), "movi r%d[15:0], 0x%" PRIx64, r, lo);
	emit(g, b, 0, UINT64_C(1) << r);
}

static void materialize_binary(PpuCcGenerator *g, PpuCcExpr *x, int dst)
{
	const char *op = x->u.binary.op;
	const char *t = expr_type(x);
	int width = ppu_cc_type_width(t);
	char field[64];
	snprintf(field, sizeof(field), "r%d[%d:0]", dst, width - 1);
	if (!strcmp(op, "+") || !strcmp(op, "-")) {
		if (x->u.binary.right->kind == PPU_CC_CONST) {
			materialize(g, x->u.binary.left, dst);
			char b[160];
			snprintf(b, sizeof(b), "%s %s, %s, 0x%" PRIx64,
				 !strcmp(op, "-") ? "sub_imm" : "add_imm", field, field,
				 x->u.binary.right->u.value);
			emit(g, b, UINT64_C(1) << dst, UINT64_C(1) << dst);
			return;
		}
		if (x->u.binary.left->kind == PPU_CC_CONST && !strcmp(op, "+")) {
			materialize(g, x->u.binary.right, dst);
			char b[160];
			snprintf(b, sizeof(b), "add_imm %s, %s, 0x%" PRIx64, field, field,
				 x->u.binary.left->u.value);
			emit(g, b, UINT64_C(1) << dst, UINT64_C(1) << dst);
			return;
		}
		if (x->u.binary.left->kind == PPU_CC_VAR && x->u.binary.right->kind == PPU_CC_VAR) {
			int left = x->u.binary.left->u.var->reg;
			int right = x->u.binary.right->u.var->reg;
			if (right == dst && left != dst) {
				int tmp = alloc_reg(g, x);
				if (tmp < 0)
					return;
				char b[80];
				snprintf(b, sizeof(b), "mov r%d, r%d", tmp, right);
				emit(g, b, UINT64_C(1) << right, UINT64_C(1) << tmp);
				right = tmp;
			}
			materialize(g, x->u.binary.left, dst);
			char b[160];
			snprintf(b, sizeof(b), "add_r r%d[7:0], r%d[7:0], r%d[7:0]", dst, dst,
				 right);
			emit(g, b, (UINT64_C(1) << dst) | (UINT64_C(1) << right),
			     UINT64_C(1) << dst);
			if (right != x->u.binary.right->u.var->reg)
				release_reg(g, right);
			return;
		}
		ppu_cc_error_at(g->error, x->line, x->col,
				"internal error: unsupported arithmetic operands");
		return;
	}
	if (!strcmp(op, "&")) {
		materialize(g, x->u.binary.left, dst);
		int right;
		bool temp = false;
		if (x->u.binary.right->kind == PPU_CC_VAR)
			right = x->u.binary.right->u.var->reg;
		else {
			right = alloc_reg(g, x);
			if (right < 0)
				return;
			materialize(g, x->u.binary.right, right);
			temp = true;
		}
		if (right == dst) {
			int replacement = alloc_reg(g, x);
			if (replacement < 0)
				return;
			char b[80];
			snprintf(b, sizeof(b), "mov r%d, r%d", replacement, right);
			emit(g, b, UINT64_C(1) << right, UINT64_C(1) << replacement);
			if (temp)
				release_reg(g, right);
			right = replacement;
			temp = true;
		}
		char b[160];
		snprintf(b, sizeof(b), "and_r r%d, r%d, r%d", dst, dst, right);
		emit(g, b, (UINT64_C(1) << dst) | (UINT64_C(1) << right), UINT64_C(1) << dst);
		if (temp)
			release_reg(g, right);
		return;
	}
	ppu_cc_error_at(g->error, x->line, x->col, "internal error: unsupported binary operator");
}

static void materialize(PpuCcGenerator *g, PpuCcExpr *x, int dst)
{
	if (x->kind == PPU_CC_VAR) {
		int src = x->u.var->reg;
		if (src != dst) {
			char b[80];
			snprintf(b, sizeof(b), "mov r%d, r%d", dst, src);
			emit(g, b, UINT64_C(1) << src, UINT64_C(1) << dst);
		}
		return;
	}
	if (x->kind == PPU_CC_CONST) {
		emit_constant(g, dst, x->u.value);
		return;
	}
	if (x->kind == PPU_CC_PACKET) {
		uint64_t base =
			!strcmp(x->u.packet.layer, "hdr") || !strcmp(x->u.packet.layer, "l2")
				? 0x2900
				: 0x2800;
		uint64_t off = base + 2 * x->u.packet.index->u.value;
		uint64_t sub = 0x520 | ((uint64_t)ppu_cc_type_width(x->u.packet.type) / 8 - 1);
		char b[160];
		snprintf(b, sizeof(b), "ld_pkt r%d, PKT[0x%" PRIx64 "], subop=0x%03" PRIx64, dst,
			 off, sub);
		emit(g, b, UINT64_C(1) << 6, UINT64_C(1) << dst);
		return;
	}
	if (x->kind == PPU_CC_META) {
		char b[128];
		snprintf(b, sizeof(b), "ld_meta r%d, META[0x%" PRIx64 "]", dst,
			 x->u.offset->u.value);
		emit(g, b, 0, UINT64_C(1) << dst);
		return;
	}
	if (x->kind == PPU_CC_BINARY) {
		materialize_binary(g, x, dst);
		return;
	}
	if (x->kind == PPU_CC_CALL) {
		PpuCcFunction *function = x->u.call.function;
		int *param_regs = ppu_calloc(function->param_count, sizeof(*param_regs));
		bool ready = true;

		for (size_t index = 0; index < function->param_count; index++) {
			param_regs[index] = alloc_reg(g, x);
			if (param_regs[index] < 0) {
				ready = false;
				break;
			}
		}
		if (!ready) {
			free(param_regs);
			return;
		}
		for (size_t index = 0; index < function->param_count; index++) {
			materialize(g, x->u.call.args[index], param_regs[index]);
			function->params[index].reg = param_regs[index];
		}
		int result_reg = alloc_reg(g, x);

		if (result_reg < 0) {
			free(param_regs);
			return;
		}
		PpuCcInlineFrame *frame = &g->inline_frames[g->inline_count++];

		frame->result_reg = result_reg;
		label(g, "inline_end", frame->end_label);
		gen_stmt(g, function->body);
		g->inline_count--;
		mark(g, frame->end_label);
		if (dst != result_reg) {
			char buffer[80];

			snprintf(buffer, sizeof(buffer), "mov r%d, r%d", dst, result_reg);
			emit(g, buffer, UINT64_C(1) << result_reg, UINT64_C(1) << dst);
		}
		release_reg(g, result_reg);
		for (size_t index = 0; index < function->param_count; index++) {
			release_reg(g, param_regs[index]);
			function->params[index].reg = -1;
		}
		free(param_regs);
		return;
	}
	if (x->kind == PPU_CC_ASSIGN_EXPR) {
		int target = x->u.assign.target->u.var->reg;

		materialize(g, x->u.assign.value, target);
		if (dst != target) {
			char buffer[80];

			snprintf(buffer, sizeof(buffer), "mov r%d, r%d", dst, target);
			emit(g, buffer, UINT64_C(1) << target, UINT64_C(1) << dst);
		}
		return;
	}
	ppu_cc_error_at(g->error, x->line, x->col, "internal error: cannot materialize expression");
}

static const char *expr_type(PpuCcExpr *x)
{
	if (x->kind == PPU_CC_CONST)
		return ppu_cc_infer_type(x->u.value);
	if (x->kind == PPU_CC_VAR)
		return x->u.var->type;
	if (x->kind == PPU_CC_PACKET)
		return x->u.packet.type;
	if (x->kind == PPU_CC_META)
		return "u32";
	if (x->kind == PPU_CC_BINARY)
		return x->u.binary.left->kind == PPU_CC_CONST ? expr_type(x->u.binary.right)
							      : expr_type(x->u.binary.left);
	if (x->kind == PPU_CC_CALL)
		return x->u.call.function->return_type;
	if (x->kind == PPU_CC_ASSIGN_EXPR)
		return x->u.assign.target->u.var->type;
	return "u32";
}

static bool stmt_terminates(PpuCcStmt *s)
{
	if (!s)
		return false;
	if (s->kind == PPU_CC_RETURN || s->kind == PPU_CC_TRAP || s->kind == PPU_CC_DROP)
		return true;
	if (s->kind == PPU_CC_BLOCK)
		return s->u.block.count && stmt_terminates(s->u.block.items[s->u.block.count - 1]);
	if (s->kind == PPU_CC_IF)
		return s->u.if_stmt.else_body && stmt_terminates(s->u.if_stmt.then_body) &&
		       stmt_terminates(s->u.if_stmt.else_body);
	if (s->kind == PPU_CC_DO)
		return stmt_terminates(s->u.do_stmt.body);
	if (s->kind == PPU_CC_SWITCH) {
		bool has_default = false;
		bool all_terminate = true;

		for (size_t index = 0; index < s->u.switch_stmt.body->u.block.count; index++) {
			PpuCcStmt *case_stmt = s->u.switch_stmt.body->u.block.items[index];

			has_default |= case_stmt->u.case_stmt.is_default;
			all_terminate &= stmt_terminates(case_stmt->u.case_stmt.body);
		}
		return has_default && all_terminate;
	}
	return false;
}

static bool contains_drop_stmt(PpuCcStmt *s)
{
	if (s->kind == PPU_CC_DROP)
		return true;
	if (s->kind == PPU_CC_BLOCK) {
		for (size_t i = 0; i < s->u.block.count; i++)
			if (contains_drop_stmt(s->u.block.items[i]))
				return true;
	}
	if (s->kind == PPU_CC_IF)
		return contains_drop_stmt(s->u.if_stmt.then_body) ||
		       (s->u.if_stmt.else_body && contains_drop_stmt(s->u.if_stmt.else_body));
	if (s->kind == PPU_CC_WHILE)
		return contains_drop_stmt(s->u.while_stmt.body);
	if (s->kind == PPU_CC_FOR)
		return contains_drop_stmt(s->u.for_stmt.initializer) ||
		       contains_drop_stmt(s->u.for_stmt.body);
	if (s->kind == PPU_CC_DO)
		return contains_drop_stmt(s->u.do_stmt.body);
	if (s->kind == PPU_CC_SWITCH)
		return contains_drop_stmt(s->u.switch_stmt.body);
	if (s->kind == PPU_CC_CASE)
		return contains_drop_stmt(s->u.case_stmt.body);
	return false;
}

static void gen_stmt(PpuCcGenerator *g, PpuCcStmt *s);

static void gen_block(PpuCcGenerator *g, PpuCcStmt *b)
{
	PpuCcSymbol **decl = NULL;
	size_t n = 0;
	for (size_t i = 0; i < b->u.block.count; i++) {
		PpuCcStmt *s = b->u.block.items[i];
		if (s->kind == PPU_CC_DECL) {
			int r = alloc_reg(g, (PpuCcExpr *)s);
			if (r < 0)
				goto done;
			s->u.decl.symbol->reg = r;
			decl = ppu_realloc(decl, (n + 1) * sizeof(*decl));
			decl[n++] = s->u.decl.symbol;
			if (s->u.decl.initializer)
				materialize(g, s->u.decl.initializer, r);
		} else
			gen_stmt(g, s);
	}
	for (size_t i = n; i > 0; i--) {
		release_reg(g, decl[i - 1]->reg);
		decl[i - 1]->reg = -1;
	}
	free(decl);
	return;
done:
	free(decl);
}

static void gen_atomic_condition(PpuCcGenerator *g, PpuCcExpr *expr, const char *yes_label,
				 const char *no_label, bool complete)
{
	PpuCcCondition *condition = expr->condition;
	PpuCcExpr *base = condition->operand->kind == PPU_CC_FIELD
				  ? condition->operand->u.field.base
				  : condition->operand;
	int operand = -1;
	bool temp = false;

	operand_reg(g, base, &operand, &temp);
	if (operand < 0)
		return;
	int width = condition->field_width ? condition->field_width
					   : ppu_cc_type_width(condition->value_type);
	char buffer[256];

	if (!strcmp(condition->kind, "eq") || !strcmp(condition->kind, "ne")) {
		const char *target = !strcmp(condition->kind, "eq") ? yes_label : no_label;

		snprintf(buffer, sizeof(buffer), "cbr r%d[%d:%d] == 0x%" PRIx64 " -> %s", operand,
			 condition->src_bit + width - 1, condition->src_bit, condition->immediate,
			 target);
		emit(g, buffer, UINT64_C(1) << operand, 0);
		if (!strcmp(condition->kind, "eq")) {
			snprintf(buffer, sizeof(buffer), "jmp %s", no_label);
			emit(g, buffer, 0, 0);
		}
	} else if (!strcmp(condition->kind, "lt") || !strcmp(condition->kind, "le") ||
		   !strcmp(condition->kind, "gt") || !strcmp(condition->kind, "ge")) {
		const char *operator = !strcmp(condition->kind, "lt")	? "<"
				       : !strcmp(condition->kind, "le") ? "<="
				       : !strcmp(condition->kind, "gt") ? ">"
									: ">=";

		snprintf(buffer, sizeof(buffer), "cbr r%d[%d:%d] %s 0x%" PRIx64 " -> %s", operand,
			 condition->src_bit + width - 1, condition->src_bit, operator,
			 condition->immediate, yes_label);
		emit(g, buffer, UINT64_C(1) << operand, 0);
		if (complete) {
			snprintf(buffer, sizeof(buffer), "jmp %s", no_label);
			emit(g, buffer, 0, 0);
		}
	} else {
		snprintf(buffer, sizeof(buffer), "breg_branch %s, %s, r%d[%d]", yes_label, no_label,
			 operand, condition->bit);
		emit(g, buffer, UINT64_C(1) << operand, 0);
	}
	if (temp)
		release_reg(g, operand);
}

static void gen_scalar_condition(PpuCcGenerator *g, PpuCcExpr *expr, const char *yes_label,
				 const char *no_label)
{
	int operand = -1;
	bool temp = false;

	operand_reg(g, expr, &operand, &temp);
	if (operand < 0)
		return;
	int width = ppu_cc_type_width(expr_type(expr));
	char buffer[256];

	snprintf(buffer, sizeof(buffer), "cbr r%d[%d:0] != 0x0 -> %s", operand, width - 1,
		 yes_label);
	emit(g, buffer, UINT64_C(1) << operand, 0);
	snprintf(buffer, sizeof(buffer), "jmp %s", no_label);
	emit(g, buffer, 0, 0);
	if (temp)
		release_reg(g, operand);
}

static void gen_condition_mode(PpuCcGenerator *g, PpuCcExpr *expr, const char *yes_label,
			       const char *no_label, bool complete)
{
	if (expr->kind == PPU_CC_UNARY) {
		gen_condition_mode(g, expr->u.unary.operand, no_label, yes_label, complete);
		return;
	}
	if (expr->kind == PPU_CC_BINARY &&
	    (!strcmp(expr->u.binary.op, "&&") || !strcmp(expr->u.binary.op, "||"))) {
		char next_label[64];

		label(g, "condition", next_label);
		if (!strcmp(expr->u.binary.op, "&&")) {
			gen_condition_mode(g, expr->u.binary.left, next_label, no_label, complete);
			mark(g, next_label);
			gen_condition_mode(g, expr->u.binary.right, yes_label, no_label, complete);
		} else {
			gen_condition_mode(g, expr->u.binary.left, yes_label, next_label, complete);
			mark(g, next_label);
			gen_condition_mode(g, expr->u.binary.right, yes_label, no_label, complete);
		}
		return;
	}
	if (expr->condition) {
		gen_atomic_condition(g, expr, yes_label, no_label, complete);
		return;
	}
	gen_scalar_condition(g, expr, yes_label, no_label);
}

static void gen_condition(PpuCcGenerator *g, PpuCcExpr *expr, const char *yes_label,
			  const char *no_label)
{
	gen_condition_mode(g, expr, yes_label, no_label, true);
}

static void gen_if(PpuCcGenerator *g, PpuCcStmt *s)
{
	char then_label[64];
	char else_label[64];
	char end_label[64];

	label(g, "then", then_label);
	label(g, "else", else_label);
	label(g, "end", end_label);
	bool legacy_relational = s->u.if_stmt.condition->condition &&
				 (!strcmp(s->u.if_stmt.condition->condition->kind, "lt") ||
				  !strcmp(s->u.if_stmt.condition->condition->kind, "le") ||
				  !strcmp(s->u.if_stmt.condition->condition->kind, "gt") ||
				  !strcmp(s->u.if_stmt.condition->condition->kind, "ge"));

	gen_condition_mode(g, s->u.if_stmt.condition, then_label, else_label, !legacy_relational);
	bool then_terminates = stmt_terminates(s->u.if_stmt.then_body);
	bool else_terminates =
		s->u.if_stmt.else_body ? stmt_terminates(s->u.if_stmt.else_body) : false;
	char buffer[96];

	mark(g, then_label);
	gen_stmt(g, s->u.if_stmt.then_body);
	if (!then_terminates) {
		snprintf(buffer, sizeof(buffer), "jmp %s", end_label);
		emit(g, buffer, 0, 0);
	}
	mark(g, else_label);
	if (s->u.if_stmt.else_body) {
		gen_stmt(g, s->u.if_stmt.else_body);
		if (!else_terminates) {
			snprintf(buffer, sizeof(buffer), "jmp %s", end_label);
			emit(g, buffer, 0, 0);
		}
	}
	if (!(then_terminates && (!s->u.if_stmt.else_body || else_terminates)))
		mark(g, end_label);
}

static void push_target(PpuCcGenerator *g, const char *break_label, const char *continue_label,
			bool is_loop)
{
	PpuCcTarget *target = &g->targets[g->target_count++];

	snprintf(target->break_label, sizeof(target->break_label), "%s", break_label);
	snprintf(target->continue_label, sizeof(target->continue_label), "%s", continue_label);
	target->is_loop = is_loop;
}

static void gen_while(PpuCcGenerator *g, PpuCcStmt *stmt)
{
	char start_label[64];
	char body_label[64];
	char end_label[64];

	label(g, "while", start_label);
	label(g, "while_body", body_label);
	label(g, "while_end", end_label);
	mark(g, start_label);
	gen_condition(g, stmt->u.while_stmt.condition, body_label, end_label);
	mark(g, body_label);
	push_target(g, end_label, start_label, true);
	gen_stmt(g, stmt->u.while_stmt.body);
	g->target_count--;
	if (!stmt_terminates(stmt->u.while_stmt.body)) {
		char buffer[96];

		snprintf(buffer, sizeof(buffer), "jmp %s", start_label);
		emit(g, buffer, 0, 0);
	}
	mark(g, end_label);
}

static void gen_do(PpuCcGenerator *g, PpuCcStmt *stmt)
{
	char start_label[64];
	char end_label[64];

	label(g, "do", start_label);
	label(g, "do_end", end_label);
	mark(g, start_label);
	push_target(g, end_label, start_label, true);
	gen_stmt(g, stmt->u.do_stmt.body);
	g->target_count--;
	if (!stmt_terminates(stmt->u.do_stmt.body))
		gen_condition(g, stmt->u.do_stmt.condition, start_label, end_label);
	mark(g, end_label);
}

static void gen_for(PpuCcGenerator *g, PpuCcStmt *stmt)
{
	char start_label[64];
	char body_label[64];
	char continue_label[64];
	char end_label[64];
	int initializer_reg = -1;

	label(g, "for", start_label);
	label(g, "for_body", body_label);
	label(g, "for_continue", continue_label);
	label(g, "for_end", end_label);
	if (stmt->u.for_stmt.initializer) {
		if (stmt->u.for_stmt.initializer->kind == PPU_CC_DECL) {
			PpuCcStmt *initializer = stmt->u.for_stmt.initializer;

			initializer_reg = alloc_reg(g, (PpuCcExpr *)initializer);
			if (initializer_reg < 0)
				return;
			initializer->u.decl.symbol->reg = initializer_reg;
			if (initializer->u.decl.initializer)
				materialize(g, initializer->u.decl.initializer, initializer_reg);
		} else {
			gen_stmt(g, stmt->u.for_stmt.initializer);
		}
	}
	mark(g, start_label);
	if (stmt->u.for_stmt.condition)
		gen_condition(g, stmt->u.for_stmt.condition, body_label, end_label);
	mark(g, body_label);
	push_target(g, end_label, continue_label, true);
	gen_stmt(g, stmt->u.for_stmt.body);
	g->target_count--;
	if (!stmt_terminates(stmt->u.for_stmt.body)) {
		mark(g, continue_label);
		if (stmt->u.for_stmt.post) {
			int post_reg = alloc_reg(g, stmt->u.for_stmt.post);

			if (post_reg < 0)
				goto done;
			materialize(g, stmt->u.for_stmt.post, post_reg);
			release_reg(g, post_reg);
		}
		char buffer[96];

		snprintf(buffer, sizeof(buffer), "jmp %s", start_label);
		emit(g, buffer, 0, 0);
	}
	mark(g, end_label);
done:
	if (initializer_reg >= 0) {
		PpuCcStmt *initializer = stmt->u.for_stmt.initializer;

		release_reg(g, initializer_reg);
		initializer->u.decl.symbol->reg = -1;
	}
}

static void gen_switch(PpuCcGenerator *g, PpuCcStmt *stmt)
{
	size_t case_count = stmt->u.switch_stmt.body->u.block.count;
	char (*labels)[64] = ppu_malloc((case_count ? case_count : 1) * sizeof(*labels));
	size_t default_index = SIZE_MAX;
	int selector = -1;
	bool temp = false;
	char end_label[64];
	char buffer[256];

	label(g, "switch_end", end_label);
	operand_reg(g, stmt->u.switch_stmt.selector, &selector, &temp);
	if (selector < 0) {
		free(labels);
		return;
	}
	for (size_t index = 0; index < case_count; index++) {
		PpuCcStmt *case_stmt = stmt->u.switch_stmt.body->u.block.items[index];

		label(g, "case", labels[index]);
		if (case_stmt->u.case_stmt.is_default)
			default_index = index;
	}
	int width = ppu_cc_type_width(expr_type(stmt->u.switch_stmt.selector));

	for (size_t index = 0; index < case_count; index++) {
		PpuCcStmt *case_stmt = stmt->u.switch_stmt.body->u.block.items[index];

		if (case_stmt->u.case_stmt.is_default)
			continue;
		snprintf(buffer, sizeof(buffer), "cbr r%d[%d:0] == 0x%" PRIx64 " -> %s", selector,
			 width - 1, case_stmt->u.case_stmt.value, labels[index]);
		emit(g, buffer, UINT64_C(1) << selector, 0);
	}
	snprintf(buffer, sizeof(buffer), "jmp %s",
		 default_index == SIZE_MAX ? end_label : labels[default_index]);
	emit(g, buffer, 0, 0);
	if (temp)
		release_reg(g, selector);
	push_target(g, end_label, "", false);
	for (size_t index = 0; index < case_count; index++) {
		PpuCcStmt *case_stmt = stmt->u.switch_stmt.body->u.block.items[index];

		mark(g, labels[index]);
		gen_stmt(g, case_stmt->u.case_stmt.body);
	}
	g->target_count--;
	mark(g, end_label);
	free(labels);
}

static void gen_break_or_continue(PpuCcGenerator *g, bool is_break)
{
	size_t index = g->target_count;
	char buffer[96];

	if (is_break) {
		if (!index)
			return;
		snprintf(buffer, sizeof(buffer), "jmp %s", g->targets[index - 1].break_label);
		emit(g, buffer, 0, 0);
		return;
	}
	while (index > 0) {
		PpuCcTarget *target = &g->targets[--index];

		if (target->is_loop) {
			snprintf(buffer, sizeof(buffer), "jmp %s", target->continue_label);
			emit(g, buffer, 0, 0);
			return;
		}
	}
}

static void gen_stmt(PpuCcGenerator *g, PpuCcStmt *s)
{
	if (s->kind == PPU_CC_BLOCK) {
		gen_block(g, s);
		return;
	}
	if (s->kind == PPU_CC_ASSIGN) {
		if (s->u.assign.target->kind == PPU_CC_VAR) {
			materialize(g, s->u.assign.value, s->u.assign.target->u.var->reg);
			return;
		}
		if (s->u.assign.target->kind == PPU_CC_META) {
			int r;
			bool temp;
			operand_reg(g, s->u.assign.value, &r, &temp);
			if (r < 0)
				return;
			char b[128];
			snprintf(b, sizeof(b), "st_meta META[0x%" PRIx64 "] <- r%d",
				 s->u.assign.target->u.offset->u.value, r);
			emit(g, b, UINT64_C(1) << r, 0);
			emit(g, "nop", 0, 0);
			if (temp)
				release_reg(g, r);
			return;
		}
		ppu_cc_error_at(
			g->error, s->line, s->col,
			"feature gate is enabled but no hardware-verified codegen backend is "
			"installed; keep it disabled");
		return;
	}
	if (s->kind == PPU_CC_SET_L2_TCI) {
		int r;
		bool temp;
		operand_reg(g, s->u.call.argument, &r, &temp);
		if (r < 0)
			return;
		char b[128];
		snprintf(b, sizeof(b), "st_pkt16 L2+14 <- r%d", r);
		emit(g, b, (UINT64_C(1) << r) | (UINT64_C(1) << 6), 0);
		emit(g, "nop", 0, 0);
		if (temp)
			release_reg(g, r);
		return;
	}
	if (s->kind == PPU_CC_RETURN) {
		if (g->inline_count) {
			PpuCcInlineFrame *frame = &g->inline_frames[g->inline_count - 1];

			materialize(g, s->u.call.argument, frame->result_reg);
			char buffer[96];

			snprintf(buffer, sizeof(buffer), "jmp %s", frame->end_label);
			emit(g, buffer, 0, 0);
			return;
		}
		emit(g, "ret_hook", 0, 0);
		return;
	}
	if (s->kind == PPU_CC_TRAP) {
		emit(g, "trap", 0, 0);
		return;
	}
	if (s->kind == PPU_CC_DROP) {
		emit(g, "jmp 4286", 0, 0);
		return;
	}
	if (s->kind == PPU_CC_IF) {
		gen_if(g, s);
		return;
	}
	if (s->kind == PPU_CC_WHILE) {
		gen_while(g, s);
		return;
	}
	if (s->kind == PPU_CC_FOR) {
		gen_for(g, s);
		return;
	}
	if (s->kind == PPU_CC_DO) {
		gen_do(g, s);
		return;
	}
	if (s->kind == PPU_CC_SWITCH) {
		gen_switch(g, s);
		return;
	}
	if (s->kind == PPU_CC_BREAK || s->kind == PPU_CC_CONTINUE) {
		gen_break_or_continue(g, s->kind == PPU_CC_BREAK);
		return;
	}
	ppu_cc_error_at(g->error, s->line, s->col,
			"internal error: cannot ppu_cc_generate statement");
}

int ppu_cc_hook_pc(const char *h)
{
	return !strcmp(h, "lan_ingress") ? 10 : !strcmp(h, "lan_egress") ? 561 : 935;
}

char *ppu_cc_generate(PpuCcGenerator *g, PpuCcProgram *p, const char *source_name, char **warnings,
		      size_t warning_count)
{
	ppu_buf_printf(&g->lines, "; ppuc source: %s\n", source_name);
	ppu_buf_printf(&g->lines, "; hook %s (PC %d)\n", p->hook, ppu_cc_hook_pc(p->hook));
	ppu_buf_puts(&g->lines, "; register pool: ");
	for (size_t i = 0; i < g->pool_count; i++)
		ppu_buf_printf(&g->lines, "%sr%d", i ? ", " : "", g->pool[i]);
	ppu_buf_putc(&g->lines, '\n');
	if (warning_count) {
		ppu_buf_puts(&g->lines, "; WARNING: ");
		for (size_t i = 0; i < warning_count; i++)
			ppu_buf_printf(&g->lines, "%s%s", i ? "; " : "", warnings[i]);
		ppu_buf_putc(&g->lines, '\n');
	}
	ppu_buf_printf(&g->lines, ".org %" PRIu64 "\n", g->region.first);
	bool has_drop = contains_drop_stmt(p->body);

	for (size_t index = 0; index < p->function_count; index++)
		has_drop |= contains_drop_stmt(p->functions[index]->body);
	if (has_drop)
		ppu_buf_puts(&g->lines, ".extern_target 4286\n");
	gen_stmt(g, p->body);
	return ppu_buf_take(&g->lines);
}
