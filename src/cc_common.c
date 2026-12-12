// SPDX-License-Identifier: MIT
// Shared PPUC diagnostics and recursive AST ownership helpers.

#define _POSIX_C_SOURCE 200809L
#include "cc_internal.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ppu_cc_error(PpuCcError *error, const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	vsnprintf(error->msg, sizeof(error->msg), format, arguments);
	va_end(arguments);
}

void ppu_cc_error_at(PpuCcError *error, size_t line, size_t column, const char *format, ...)
{
	va_list arguments;

	error->line = line;
	error->col = column;
	error->has_pos = true;
	va_start(arguments, format);
	vsnprintf(error->msg, sizeof(error->msg), format, arguments);
	va_end(arguments);
}

void ppu_cc_copy_error(char *output, size_t output_size, const PpuCcError *error)
{
	if (!output || !output_size)
		return;
	if (error->has_pos)
		snprintf(output, output_size, "line %zu, column %zu: %s", error->line, error->col,
			 error->msg);
	else
		snprintf(output, output_size, "%s", error->msg);
}

char *ppu_cc_strdup(const char *text)
{
	char *copy = ppu_malloc(strlen(text) + 1);

	strcpy(copy, text);
	return copy;
}

char *ppu_cc_strndup(const char *text, size_t length)
{
	char *copy = ppu_malloc(length + 1);

	memcpy(copy, text, length);
	copy[length] = 0;
	return copy;
}

void ppu_cc_tokens_free(PpuCcTokens *tokens)
{
	for (size_t index = 0; index < tokens->count; index++)
		free(tokens->items[index].value);
	free(tokens->items);
	memset(tokens, 0, sizeof(*tokens));
}

static void cc_free_condition(PpuCcCondition *condition)
{
	if (!condition)
		return;
	free(condition->kind);
	free(condition->value_type);
	free(condition);
}

static void cc_free_expr(PpuCcExpr *expr)
{
	if (!expr)
		return;
	free(expr->name);
	cc_free_condition(expr->condition);
	switch (expr->kind) {
	case PPU_CC_PACKET:
		free(expr->u.packet.layer);
		free(expr->u.packet.type);
		cc_free_expr(expr->u.packet.index);
		break;
	case PPU_CC_META:
		cc_free_expr(expr->u.offset);
		break;
	case PPU_CC_FIELD:
		cc_free_expr(expr->u.field.base);
		break;
	case PPU_CC_BINARY:
		free(expr->u.binary.op);
		cc_free_expr(expr->u.binary.left);
		cc_free_expr(expr->u.binary.right);
		break;
	case PPU_CC_UNARY:
		free(expr->u.unary.op);
		cc_free_expr(expr->u.unary.operand);
		break;
	case PPU_CC_CALL:
		free(expr->u.call.name);
		for (size_t index = 0; index < expr->u.call.arg_count; index++)
			cc_free_expr(expr->u.call.args[index]);
		free(expr->u.call.args);
		break;
	case PPU_CC_ASSIGN_EXPR:
		cc_free_expr(expr->u.assign.target);
		cc_free_expr(expr->u.assign.value);
		break;
	default:
		break;
	}
	free(expr);
}

void ppu_cc_expr_free(PpuCcExpr *expr)
{
	cc_free_expr(expr);
}

static void cc_free_symbol(PpuCcSymbol *symbol)
{
	if (!symbol)
		return;
	free(symbol->name);
	free(symbol->type);
}

static void cc_free_stmt(PpuCcStmt *stmt);

void ppu_cc_stmt_free(PpuCcStmt *stmt)
{
	cc_free_stmt(stmt);
}

static void cc_free_stmt(PpuCcStmt *stmt)
{
	if (!stmt)
		return;
	ppu_cc_stmt_free(stmt->next);
	switch (stmt->kind) {
	case PPU_CC_BLOCK:
		for (size_t index = 0; index < stmt->u.block.count; index++)
			cc_free_stmt(stmt->u.block.items[index]);
		free(stmt->u.block.items);
		break;
	case PPU_CC_DECL:
		free(stmt->u.decl.name);
		free(stmt->u.decl.type);
		cc_free_expr(stmt->u.decl.initializer);
		if (stmt->u.decl.symbol) {
			cc_free_symbol(stmt->u.decl.symbol);
			free(stmt->u.decl.symbol);
		}
		break;
	case PPU_CC_ASSIGN:
		cc_free_expr(stmt->u.assign.target);
		cc_free_expr(stmt->u.assign.value);
		break;
	case PPU_CC_IF:
		cc_free_expr(stmt->u.if_stmt.condition);
		cc_free_stmt(stmt->u.if_stmt.then_body);
		cc_free_stmt(stmt->u.if_stmt.else_body);
		break;
	case PPU_CC_DROP:
	case PPU_CC_SET_L2_TCI:
	case PPU_CC_RETURN:
		cc_free_expr(stmt->u.call.argument);
		break;
	case PPU_CC_WHILE:
		cc_free_expr(stmt->u.while_stmt.condition);
		cc_free_stmt(stmt->u.while_stmt.body);
		break;
	case PPU_CC_FOR:
		cc_free_stmt(stmt->u.for_stmt.initializer);
		cc_free_expr(stmt->u.for_stmt.condition);
		cc_free_expr(stmt->u.for_stmt.post);
		cc_free_stmt(stmt->u.for_stmt.body);
		break;
	case PPU_CC_DO:
		cc_free_stmt(stmt->u.do_stmt.body);
		cc_free_expr(stmt->u.do_stmt.condition);
		break;
	case PPU_CC_SWITCH:
		cc_free_expr(stmt->u.switch_stmt.selector);
		cc_free_stmt(stmt->u.switch_stmt.body);
		break;
	case PPU_CC_CASE:
		cc_free_stmt(stmt->u.case_stmt.body);
		break;
	default:
		break;
	}
	free(stmt);
}

void ppu_cc_function_free(PpuCcFunction *function)
{
	if (!function)
		return;
	free(function->name);
	free(function->return_type);
	for (size_t index = 0; index < function->param_count; index++)
		cc_free_symbol(&function->params[index]);
	free(function->params);
	cc_free_stmt(function->body);
	free(function);
}

void ppu_cc_program_free(PpuCcProgram *program)
{
	if (!program)
		return;
	free(program->hook);
	cc_free_stmt(program->body);
	for (size_t index = 0; index < program->function_count; index++)
		ppu_cc_function_free(program->functions[index]);
	free(program->functions);
	free(program);
}
