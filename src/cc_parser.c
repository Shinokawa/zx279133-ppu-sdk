// SPDX-License-Identifier: MIT
// Recursive-descent parser for PPUC, including inline functions and loops.

#define _POSIX_C_SOURCE 200809L
#include "cc_internal.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
	PpuCcTokens *tokens;
	size_t position;
	PpuCcError *error;
} Parser;

static PpuCcToken *cc_current_token(Parser *parser)
{
	return &parser->tokens->items[parser->position];
}

static PpuCcToken *cc_advance_token(Parser *parser)
{
	PpuCcToken *token = cc_current_token(parser);

	if (strcmp(token->kind, "EOF"))
		parser->position++;
	return token;
}

static bool cc_token_is(Parser *parser, const char *value)
{
	return !strcmp(cc_current_token(parser)->value, value);
}

static bool cc_match_token(Parser *parser, const char *value)
{
	if (!cc_token_is(parser, value))
		return false;
	cc_advance_token(parser);
	return true;
}

static bool cc_expect_token(Parser *parser, const char *value, const char *message)
{
	if (!cc_token_is(parser, value)) {
		ppu_cc_error_at(parser->error, cc_current_token(parser)->line,
				cc_current_token(parser)->col, "%s", message);
		return false;
	}
	cc_advance_token(parser);
	return true;
}

static PpuCcToken *cc_expect_identifier(Parser *parser, const char *message)
{
	if (strcmp(cc_current_token(parser)->kind, "IDENT")) {
		ppu_cc_error_at(parser->error, cc_current_token(parser)->line,
				cc_current_token(parser)->col, "%s", message);
		return NULL;
	}
	return cc_advance_token(parser);
}

static PpuCcExpr *expr_new(PpuCcExprKind kind, size_t line, size_t column)
{
	PpuCcExpr *expr = ppu_calloc(1, sizeof(*expr));

	expr->kind = kind;
	expr->line = line;
	expr->col = column;
	return expr;
}

static PpuCcStmt *stmt_new(PpuCcStmtKind kind, size_t line, size_t column)
{
	PpuCcStmt *stmt = ppu_calloc(1, sizeof(*stmt));

	stmt->kind = kind;
	stmt->line = line;
	stmt->col = column;
	return stmt;
}

static int cc_operator_precedence(const char *operator)
{
	if (!strcmp(operator, "||"))
		return 1;
	if (!strcmp(operator, "&&"))
		return 2;
	if (!strcmp(operator, "|"))
		return 3;
	if (!strcmp(operator, "&"))
		return 4;
	if (!strcmp(operator, "==") || !strcmp(operator, "!="))
		return 5;
	if (!strcmp(operator, "<") || !strcmp(operator, "<=") || !strcmp(operator, ">") ||
	    !strcmp(operator, ">="))
		return 6;
	if (!strcmp(operator, "<<"))
		return 7;
	if (!strcmp(operator, "+") || !strcmp(operator, "-"))
		return 8;
	return 0;
}

static PpuCcExpr *parse_expr(Parser *parser, int minimum);

static PpuCcExpr *parse_packet(Parser *parser, PpuCcToken *token)
{
	PpuCcExpr *expr = expr_new(PPU_CC_PACKET, token->line, token->col);
	PpuCcToken *layer = NULL;
	PpuCcToken *type = NULL;
	PpuCcExpr *index = NULL;

	if (!cc_expect_token(parser, ".", "expected '.' before packet layer"))
		goto fail;
	layer = cc_expect_identifier(parser, "expected packet layer l2, l3, l4, or hdr");
	if (!layer || !cc_expect_token(parser, ".", "expected '.' before packet load type"))
		goto fail;
	type = cc_expect_identifier(parser, "expected packet load type u8, u16, or u32");
	if (!type || !cc_expect_token(parser, "[", "expected '[' after packet load type"))
		goto fail;
	index = parse_expr(parser, 1);
	if (!index || !cc_expect_token(parser, "]", "expected ']' after packet index"))
		goto fail;
	expr->u.packet.layer = ppu_cc_strdup(layer->value);
	expr->u.packet.type = ppu_cc_strdup(type->value);
	expr->u.packet.index = index;
	return expr;
fail:
	ppu_cc_expr_free(index);
	ppu_cc_expr_free(expr);
	return NULL;
}

static PpuCcExpr *parse_meta(Parser *parser, PpuCcToken *token)
{
	PpuCcExpr *expr = expr_new(PPU_CC_META, token->line, token->col);

	if (!cc_expect_token(parser, "[", "expected '[', for example meta[0x1858]"))
		goto fail;
	expr->u.offset = parse_expr(parser, 1);
	if (!expr->u.offset || !cc_expect_token(parser, "]", "expected ']' after metadata offset"))
		goto fail;
	return expr;
fail:
	ppu_cc_expr_free(expr);
	return NULL;
}

static PpuCcExpr *field_suffix(Parser *parser, PpuCcExpr *expr)
{
	PpuCcToken *msb = NULL;
	PpuCcToken *lsb = NULL;

	if (!expr)
		return NULL;
	if (!cc_match_token(parser, "["))
		return expr;
	msb = cc_current_token(parser);
	if (strcmp(msb->kind, "INT")) {
		ppu_cc_error_at(parser->error, msb->line, msb->col,
				"expected field msb in '[msb:lsb]'");
		goto fail;
	}
	cc_advance_token(parser);
	if (!cc_expect_token(parser, ":", "expected ':' in register field"))
		goto fail;
	lsb = cc_current_token(parser);
	if (strcmp(lsb->kind, "INT")) {
		ppu_cc_error_at(parser->error, lsb->line, lsb->col,
				"expected field lsb in '[msb:lsb]'");
		goto fail;
	}
	cc_advance_token(parser);
	if (!cc_expect_token(parser, "]", "expected ']' after register field"))
		goto fail;
	PpuCcExpr *field = expr_new(PPU_CC_FIELD, msb->line, msb->col);

	field->u.field.base = expr;
	field->u.field.msb = atoi(msb->value);
	field->u.field.lsb = atoi(lsb->value);
	return field;
fail:
	ppu_cc_expr_free(expr);
	return NULL;
}

static PpuCcExpr *named_header_field(Parser *parser, PpuCcToken *token)
{
	if (!cc_expect_token(parser, ".", "expected '.' after header name"))
		return NULL;
	PpuCcToken *field = cc_expect_identifier(parser, "expected named header field");

	if (!field)
		return NULL;
	const char *type = NULL;
	uint64_t index = 0;

	if (!strcmp(token->value, "ip")) {
		type = "u8";
		if (!strcmp(field->value, "ver_ihl"))
			index = 0;
		else if (!strcmp(field->value, "ttl"))
			index = 8;
		else if (!strcmp(field->value, "proto"))
			index = 9;
		else
			goto bad_field;
	} else if (!strcmp(token->value, "udp") || !strcmp(token->value, "tcp")) {
		if (strcmp(field->value, "dport"))
			goto bad_field;
		type = "u16";
		index = 22;
	} else {
		goto bad_field;
	}
	PpuCcExpr *expr = expr_new(PPU_CC_PACKET, token->line, token->col);
	PpuCcExpr *offset = expr_new(PPU_CC_CONST, field->line, field->col);

	offset->u.value = index;
	expr->u.packet.layer = ppu_cc_strdup("l3");
	expr->u.packet.type = ppu_cc_strdup(type);
	expr->u.packet.index = offset;
	return expr;
bad_field:
	ppu_cc_error_at(parser->error, field->line, field->col,
			"unknown named header field '%s.%s'", token->value, field->value);
	return NULL;
}

static PpuCcExpr *parse_call(Parser *parser, PpuCcToken *token)
{
	PpuCcExpr *expr = expr_new(PPU_CC_CALL, token->line, token->col);

	expr->u.call.name = ppu_cc_strdup(token->value);
	cc_advance_token(parser);
	if (!cc_expect_token(parser, "(", "expected '(' after function name"))
		goto fail;
	if (!cc_token_is(parser, ")")) {
		for (;;) {
			PpuCcExpr *argument = parse_expr(parser, 1);

			if (!argument)
				goto fail;
			expr->u.call.args =
				ppu_realloc(expr->u.call.args, (expr->u.call.arg_count + 1) *
								       sizeof(*expr->u.call.args));
			expr->u.call.args[expr->u.call.arg_count++] = argument;
			if (!cc_match_token(parser, ","))
				break;
		}
	}
	if (!cc_expect_token(parser, ")", "expected ')' after function arguments"))
		goto fail;
	return expr;
fail:
	ppu_cc_expr_free(expr);
	return NULL;
}

static PpuCcExpr *parse_primary(Parser *parser)
{
	PpuCcToken *token = cc_current_token(parser);

	if (!strcmp(token->kind, "INT")) {
		cc_advance_token(parser);
		char *text = ppu_cc_strdup(token->value);
		char *output = text;

		for (char *cursor = text; *cursor; cursor++)
			if (*cursor != '_')
				*output++ = *cursor;
		*output = 0;
		PpuCcExpr *expr = expr_new(PPU_CC_CONST, token->line, token->col);

		expr->u.value = strtoull(text, NULL, !strncasecmp(text, "0x", 2) ? 16 : 10);
		free(text);
		return expr;
	}
	if (cc_match_token(parser, "(")) {
		PpuCcExpr *expr = parse_expr(parser, 1);

		if (!expr)
			return NULL;
		if (!cc_expect_token(parser, ")", "expected ')' after expression")) {
			ppu_cc_expr_free(expr);
			return NULL;
		}
		return expr;
	}
	if (cc_match_token(parser, "!")) {
		PpuCcExpr *expr = expr_new(PPU_CC_UNARY, token->line, token->col);

		expr->u.unary.op = ppu_cc_strdup("!");
		expr->u.unary.operand = parse_primary(parser);
		if (!expr->u.unary.operand) {
			ppu_cc_expr_free(expr);
			return NULL;
		}
		return expr;
	}
	if (cc_token_is(parser, "-") && parser->position + 1 < parser->tokens->count &&
	    !strcmp(parser->tokens->items[parser->position + 1].kind, "INT")) {
		ppu_cc_error_at(parser->error, token->line, token->col,
				"negative constants are not supported; PPUC types are unsigned");
		return NULL;
	}
	if (cc_token_is(parser, "*") || cc_token_is(parser, "&")) {
		ppu_cc_error_at(parser->error, token->line, token->col,
				"pointers and address-of are not supported in PPUC");
		return NULL;
	}
	if (cc_token_is(parser, "true") || cc_token_is(parser, "false")) {
		ppu_cc_error_at(parser->error, token->line, token->col,
				"boolean literals are not supported; use 0 or 1");
		return NULL;
	}
	if (strcmp(token->kind, "IDENT"))
		goto bad_expression;
	if (!strcmp(parser->tokens->items[parser->position + 1].value, "(")) {
		if (!strcmp(token->value, "trap") || !strcmp(token->value, "drop") ||
		    !strcmp(token->value, "set_l2_tci")) {
			ppu_cc_error_at(parser->error, token->line, token->col,
					"intrinsics are statements, not expressions");
			return NULL;
		}
		return parse_call(parser, token);
	}
	if (!strcmp(token->value, "ip") || !strcmp(token->value, "udp") ||
	    !strcmp(token->value, "tcp")) {
		cc_advance_token(parser);
		return named_header_field(parser, token);
	}
	if (cc_token_is(parser, "pkt")) {
		cc_advance_token(parser);
		return field_suffix(parser, parse_packet(parser, token));
	}
	if (cc_token_is(parser, "meta")) {
		cc_advance_token(parser);
		return field_suffix(parser, parse_meta(parser, token));
	}
	cc_advance_token(parser);
	PpuCcExpr *expr = expr_new(PPU_CC_VAR, token->line, token->col);

	expr->name = ppu_cc_strdup(token->value);
	return field_suffix(parser, expr);
bad_expression:
	ppu_cc_error_at(parser->error, token->line, token->col, "expected expression, found '%s'",
			token->value);
	return NULL;
}

static PpuCcExpr *parse_expr(Parser *parser, int minimum)
{
	PpuCcExpr *left = parse_primary(parser);

	if (!left)
		return NULL;
	for (;;) {
		int precedence = cc_operator_precedence(cc_current_token(parser)->value);

		if (precedence < minimum)
			return left;
		PpuCcToken *operator = cc_advance_token(parser);
		PpuCcExpr *right = parse_expr(parser, precedence + 1);

		if (!right) {
			ppu_cc_expr_free(left);
			return NULL;
		}
		PpuCcExpr *binary = expr_new(PPU_CC_BINARY, operator->line, operator->col);

		binary->u.binary.op = ppu_cc_strdup(operator->value);
		binary->u.binary.left = left;
		binary->u.binary.right = right;
		left = binary;
	}
}

static PpuCcStmt *parse_stmt(Parser *parser);

static PpuCcStmt *parse_block(Parser *parser)
{
	PpuCcToken *open = cc_current_token(parser);
	PpuCcStmt *block = stmt_new(PPU_CC_BLOCK, open->line, open->col);

	if (!cc_expect_token(parser, "{", "expected '{' to start a block"))
		goto fail;
	while (!cc_token_is(parser, "}")) {
		if (!strcmp(cc_current_token(parser)->kind, "EOF")) {
			ppu_cc_error_at(parser->error, open->line, open->col,
					"unterminated block; expected '}'");
			goto fail;
		}
		PpuCcStmt *stmt = parse_stmt(parser);

		if (!stmt)
			goto fail;
		block->u.block.items =
			ppu_realloc(block->u.block.items,
				    (block->u.block.count + 1) * sizeof(*block->u.block.items));
		block->u.block.items[block->u.block.count++] = stmt;
	}
	cc_advance_token(parser);
	return block;
fail:
	ppu_cc_stmt_free(block);
	return NULL;
}

static bool cc_is_type_token(PpuCcToken *token)
{
	return !strcmp(token->value, "u8") || !strcmp(token->value, "u16") ||
	       !strcmp(token->value, "u32");
}

static PpuCcStmt *parse_decl(Parser *parser)
{
	bool is_const = cc_match_token(parser, "const");
	PpuCcToken *type = cc_advance_token(parser);
	PpuCcStmt *stmt = NULL;
	PpuCcToken *name = NULL;
	PpuCcExpr *initializer = NULL;

	if (!cc_is_type_token(type)) {
		ppu_cc_error_at(parser->error, type->line, type->col,
				"expected u8, u16, or u32 after const");
		return NULL;
	}
	if (cc_token_is(parser, "*")) {
		ppu_cc_error_at(parser->error, cc_current_token(parser)->line,
				cc_current_token(parser)->col,
				"pointers are not supported; PPUC has no indirection");
		return NULL;
	}
	name = cc_expect_identifier(parser, "expected variable name after type");
	if (!name)
		return NULL;
	if (cc_token_is(parser, "(")) {
		ppu_cc_error_at(parser->error, cc_current_token(parser)->line,
				cc_current_token(parser)->col,
				"function definitions require the inline keyword");
		return NULL;
	}
	if (cc_match_token(parser, "=")) {
		initializer = parse_expr(parser, 1);
		if (!initializer)
			goto fail;
	}
	if (is_const && !initializer) {
		ppu_cc_error_at(parser->error, name->line, name->col,
				"const declarations require an initializer");
		return NULL;
	}
	if (!cc_expect_token(parser, ";", "expected ';' after variable declaration"))
		goto fail;
	stmt = stmt_new(PPU_CC_DECL, type->line, type->col);
	stmt->u.decl.name = ppu_cc_strdup(name->value);
	stmt->u.decl.type = ppu_cc_strdup(type->value);
	stmt->u.decl.initializer = initializer;
	stmt->u.decl.symbol = ppu_calloc(1, sizeof(*stmt->u.decl.symbol));
	stmt->u.decl.symbol->is_const = is_const;
	return stmt;
fail:
	ppu_cc_expr_free(initializer);
	return NULL;
}

static PpuCcExpr *parse_lvalue(Parser *parser)
{
	PpuCcToken *token = cc_current_token(parser);

	if (strcmp(token->kind, "IDENT")) {
		ppu_cc_error_at(parser->error, token->line, token->col,
				"expected assignment target");
		return NULL;
	}
	if (!strcmp(parser->tokens->items[parser->position + 1].kind, "IDENT") ||
	    !strcmp(parser->tokens->items[parser->position + 1].value, "*")) {
		ppu_cc_error_at(parser->error, token->line, token->col,
				"unknown type '%s'; expected u8, u16, or u32", token->value);
		return NULL;
	}
	if (cc_token_is(parser, "pkt")) {
		cc_advance_token(parser);
		return parse_packet(parser, token);
	}
	if (cc_token_is(parser, "meta")) {
		cc_advance_token(parser);
		return parse_meta(parser, token);
	}
	cc_advance_token(parser);
	PpuCcExpr *expr = expr_new(PPU_CC_VAR, token->line, token->col);

	expr->name = ppu_cc_strdup(token->value);
	return expr;
}

static PpuCcStmt *parse_simple_stmt(Parser *parser)
{
	PpuCcToken *token = cc_current_token(parser);
	PpuCcExpr *target = parse_lvalue(parser);
	PpuCcExpr *value = NULL;

	if (!target)
		return NULL;
	if (cc_match_token(parser, "=")) {
		value = parse_expr(parser, 1);
		if (!value)
			goto fail;
	}
	if (!cc_expect_token(parser, ";", "expected ';' after statement"))
		goto fail;
	PpuCcStmt *stmt = stmt_new(PPU_CC_ASSIGN, token->line, token->col);

	stmt->u.assign.target = target;
	stmt->u.assign.value = value;
	return stmt;
fail:
	ppu_cc_expr_free(target);
	ppu_cc_expr_free(value);
	return NULL;
}

static PpuCcStmt *parse_for(Parser *parser)
{
	PpuCcToken *token = cc_advance_token(parser);
	PpuCcStmt *stmt = stmt_new(PPU_CC_FOR, token->line, token->col);

	if (!cc_expect_token(parser, "(", "expected '(' after 'for'"))
		goto fail;
	if (!cc_token_is(parser, ";")) {
		if (cc_is_type_token(cc_current_token(parser)) || cc_token_is(parser, "const"))
			stmt->u.for_stmt.initializer = parse_decl(parser);
		else
			stmt->u.for_stmt.initializer = parse_simple_stmt(parser);
		if (!stmt->u.for_stmt.initializer)
			goto fail;
	} else {
		cc_advance_token(parser);
	}
	if (!cc_token_is(parser, ";")) {
		stmt->u.for_stmt.condition = parse_expr(parser, 1);
		if (!stmt->u.for_stmt.condition)
			goto fail;
	}
	if (!cc_expect_token(parser, ";", "expected ';' after for condition"))
		goto fail;
	if (!cc_token_is(parser, ")")) {
		PpuCcExpr *target = parse_lvalue(parser);

		if (!target)
			goto fail;
		if (!cc_expect_token(parser, "=", "expected assignment in for iteration")) {
			ppu_cc_expr_free(target);
			goto fail;
		}
		PpuCcExpr *value = parse_expr(parser, 1);

		if (!value) {
			ppu_cc_expr_free(target);
			goto fail;
		}
		stmt->u.for_stmt.post = expr_new(PPU_CC_ASSIGN_EXPR, target->line, target->col);
		stmt->u.for_stmt.post->u.assign.target = target;
		stmt->u.for_stmt.post->u.assign.value = value;
	}
	if (!cc_expect_token(parser, ")", "expected ')' after for iteration"))
		goto fail;
	stmt->u.for_stmt.body = parse_stmt(parser);
	if (!stmt->u.for_stmt.body)
		goto fail;
	return stmt;
fail:
	ppu_cc_stmt_free(stmt);
	return NULL;
}

static PpuCcStmt *parse_switch(Parser *parser)
{
	PpuCcToken *token = cc_advance_token(parser);
	PpuCcStmt *stmt = stmt_new(PPU_CC_SWITCH, token->line, token->col);
	PpuCcStmt *body = NULL;

	if (!cc_expect_token(parser, "(", "expected '(' after 'switch'"))
		goto fail;
	stmt->u.switch_stmt.selector = parse_expr(parser, 1);
	if (!stmt->u.switch_stmt.selector ||
	    !cc_expect_token(parser, ")", "expected ')' after switch selector") ||
	    !cc_expect_token(parser, "{", "expected '{' after switch selector"))
		goto fail;
	body = stmt_new(PPU_CC_BLOCK, token->line, token->col);
	while (!cc_token_is(parser, "}")) {
		PpuCcToken *case_token = cc_current_token(parser);
		PpuCcToken *value_token = NULL;
		PpuCcStmt *case_stmt = NULL;
		bool is_default = cc_match_token(parser, "default");

		if (!is_default) {
			if (!cc_match_token(parser, "case")) {
				ppu_cc_error_at(parser->error, case_token->line, case_token->col,
						"expected case, default, or '}' in switch");
				goto fail_body;
			}
			value_token = cc_current_token(parser);
			if (strcmp(value_token->kind, "INT")) {
				ppu_cc_error_at(parser->error, value_token->line, value_token->col,
						"case labels require integer constants");
				goto fail_body;
			}
			value_token = cc_advance_token(parser);
		}
		if (!cc_expect_token(parser, ":", "expected ':' after case label"))
			goto fail_body;
		case_stmt = stmt_new(PPU_CC_CASE, case_token->line, case_token->col);
		case_stmt->u.case_stmt.is_default = is_default;
		if (!is_default) {
			char *text = ppu_cc_strdup(value_token->value);
			char *output = text;

			for (char *cursor = text; *cursor; cursor++)
				if (*cursor != '_')
					*output++ = *cursor;
			*output = 0;
			case_stmt->u.case_stmt.value =
				strtoull(text, NULL, !strncasecmp(text, "0x", 2) ? 16 : 10);
			free(text);
		}
		PpuCcStmt *case_body = stmt_new(PPU_CC_BLOCK, case_token->line, case_token->col);

		while (!cc_token_is(parser, "}") && !cc_token_is(parser, "case") &&
		       !cc_token_is(parser, "default")) {
			PpuCcStmt *item = parse_stmt(parser);

			if (!item)
				goto fail_case;
			case_body->u.block.items = ppu_realloc(
				case_body->u.block.items,
				(case_body->u.block.count + 1) * sizeof(*case_body->u.block.items));
			case_body->u.block.items[case_body->u.block.count++] = item;
		}
		case_stmt->u.case_stmt.body = case_body;
		body->u.block.items =
			ppu_realloc(body->u.block.items,
				    (body->u.block.count + 1) * sizeof(*body->u.block.items));
		body->u.block.items[body->u.block.count++] = case_stmt;
		continue;
	fail_case:
		ppu_cc_stmt_free(case_body);
		ppu_cc_stmt_free(case_stmt);
		goto fail_body;
	}
	cc_advance_token(parser);
	stmt->u.switch_stmt.body = body;
	return stmt;
fail_body:
	ppu_cc_stmt_free(body);
fail:
	ppu_cc_stmt_free(stmt);
	return NULL;
}

static PpuCcStmt *parse_if(Parser *parser)
{
	PpuCcToken *token = cc_current_token(parser);
	PpuCcStmt *stmt = stmt_new(PPU_CC_IF, token->line, token->col);

	if (!cc_expect_token(parser, "(", "expected '(' after 'if'"))
		goto fail;
	stmt->u.if_stmt.condition = parse_expr(parser, 1);
	if (!stmt->u.if_stmt.condition ||
	    !cc_expect_token(parser, ")", "expected ')' after if condition"))
		goto fail;
	stmt->u.if_stmt.then_body = parse_stmt(parser);
	if (!stmt->u.if_stmt.then_body)
		goto fail;
	if (cc_match_token(parser, "else")) {
		stmt->u.if_stmt.else_body = parse_stmt(parser);
		if (!stmt->u.if_stmt.else_body)
			goto fail;
	}
	return stmt;
fail:
	ppu_cc_stmt_free(stmt);
	return NULL;
}

static PpuCcStmt *parse_intrinsic(Parser *parser, PpuCcStmtKind kind)
{
	PpuCcToken *token = cc_advance_token(parser);
	PpuCcStmt *stmt = stmt_new(kind, token->line, token->col);

	if (!cc_expect_token(parser, "(", "intrinsic requires '('"))
		goto fail;
	if (kind != PPU_CC_TRAP && !cc_token_is(parser, ")")) {
		stmt->u.call.argument = parse_expr(parser, 1);
		if (!stmt->u.call.argument)
			goto fail;
	}
	if (kind == PPU_CC_TRAP && !cc_token_is(parser, ")")) {
		ppu_cc_error_at(parser->error, cc_current_token(parser)->line,
				cc_current_token(parser)->col, "trap() takes no arguments");
		goto fail;
	}
	if (!cc_expect_token(parser, ")", "expected ')' after intrinsic argument"))
		goto fail;
	if (!cc_expect_token(parser, ";", "expected ';' after intrinsic"))
		goto fail;
	return stmt;
fail:
	ppu_cc_stmt_free(stmt);
	return NULL;
}

static PpuCcStmt *parse_stmt(Parser *parser)
{
	PpuCcToken *token = cc_current_token(parser);

	if (cc_token_is(parser, "{"))
		return parse_block(parser);
	if (cc_match_token(parser, "if"))
		return parse_if(parser);
	if (cc_match_token(parser, "while")) {
		PpuCcStmt *stmt = stmt_new(PPU_CC_WHILE, token->line, token->col);

		if (!cc_expect_token(parser, "(", "expected '(' after 'while'"))
			goto fail_loop;
		stmt->u.while_stmt.condition = parse_expr(parser, 1);
		if (!stmt->u.while_stmt.condition ||
		    !cc_expect_token(parser, ")", "expected ')' after while condition"))
			goto fail_loop;
		stmt->u.while_stmt.body = parse_stmt(parser);
		if (!stmt->u.while_stmt.body)
			goto fail_loop;
		return stmt;
	fail_loop:
		ppu_cc_stmt_free(stmt);
		return NULL;
	}
	if (cc_match_token(parser, "do")) {
		PpuCcStmt *stmt = stmt_new(PPU_CC_DO, token->line, token->col);

		stmt->u.do_stmt.body = parse_stmt(parser);
		if (!stmt->u.do_stmt.body ||
		    !cc_expect_token(parser, "while", "expected 'while' after do body") ||
		    !cc_expect_token(parser, "(", "expected '(' after 'while'"))
			goto fail_do;
		stmt->u.do_stmt.condition = parse_expr(parser, 1);
		if (!stmt->u.do_stmt.condition ||
		    !cc_expect_token(parser, ")", "expected ')' after do condition") ||
		    !cc_expect_token(parser, ";", "expected ';' after do while"))
			goto fail_do;
		return stmt;
	fail_do:
		ppu_cc_stmt_free(stmt);
		return NULL;
	}
	if (cc_token_is(parser, "for"))
		return parse_for(parser);
	if (cc_token_is(parser, "switch"))
		return parse_switch(parser);
	if (cc_match_token(parser, "break") || cc_match_token(parser, "continue")) {
		bool is_break = !strcmp(token->value, "break");
		PpuCcStmt *stmt = stmt_new(is_break ? PPU_CC_BREAK : PPU_CC_CONTINUE, token->line,
					   token->col);

		if (!cc_expect_token(parser, ";", "expected ';' after loop keyword")) {
			ppu_cc_stmt_free(stmt);
			return NULL;
		}
		return stmt;
	}
	if (cc_match_token(parser, "return")) {
		PpuCcStmt *stmt = stmt_new(PPU_CC_RETURN, token->line, token->col);

		if (!cc_token_is(parser, ";")) {
			stmt->u.call.argument = parse_expr(parser, 1);
			if (!stmt->u.call.argument)
				goto fail_return;
		}
		if (!cc_expect_token(parser, ";", "expected ';' after return"))
			goto fail_return;
		return stmt;
	fail_return:
		ppu_cc_stmt_free(stmt);
		return NULL;
	}
	if (cc_token_is(parser, "trap"))
		return parse_intrinsic(parser, PPU_CC_TRAP);
	if (cc_token_is(parser, "set_l2_tci"))
		return parse_intrinsic(parser, PPU_CC_SET_L2_TCI);
	if (cc_token_is(parser, "drop"))
		return parse_intrinsic(parser, PPU_CC_DROP);
	if (cc_is_type_token(token) || cc_token_is(parser, "const"))
		return parse_decl(parser);
	if (cc_token_is(parser, "case") || cc_token_is(parser, "default")) {
		ppu_cc_error_at(parser->error, token->line, token->col,
				"case/default labels are valid only inside switch");
		return NULL;
	}
	if (cc_token_is(parser, "else") || cc_token_is(parser, "hook") ||
	    cc_token_is(parser, "inline")) {
		ppu_cc_error_at(parser->error, token->line, token->col, "unexpected '%s'",
				token->value);
		return NULL;
	}
	return parse_simple_stmt(parser);
}

static PpuCcFunction *parse_inline_function(Parser *parser)
{
	PpuCcToken *keyword = cc_advance_token(parser);
	PpuCcToken *return_type = cc_expect_identifier(parser, "expected inline return type");
	PpuCcFunction *function = NULL;
	PpuCcToken *name = NULL;

	if (!return_type)
		return NULL;
	if (!cc_is_type_token(return_type)) {
		ppu_cc_error_at(parser->error, return_type->line, return_type->col,
				"inline return type must be u8, u16, or u32");
		return NULL;
	}
	name = cc_expect_identifier(parser, "expected inline function name");
	if (!name)
		return NULL;
	function = ppu_calloc(1, sizeof(*function));
	function->name = ppu_cc_strdup(name->value);
	function->return_type = ppu_cc_strdup(return_type->value);
	function->line = keyword->line;
	function->col = keyword->col;
	if (!cc_expect_token(parser, "(", "expected '(' after inline function name"))
		goto fail;
	if (!cc_token_is(parser, ")")) {
		for (;;) {
			PpuCcToken *type = cc_expect_identifier(parser, "expected parameter type");
			PpuCcToken *param = NULL;

			if (!type)
				goto fail;
			if (!cc_is_type_token(type)) {
				ppu_cc_error_at(parser->error, type->line, type->col,
						"inline parameter type must be u8, u16, or u32");
				goto fail;
			}
			param = cc_expect_identifier(parser, "expected parameter name");
			if (!param)
				goto fail;
			function->params =
				ppu_realloc(function->params, (function->param_count + 1) *
								      sizeof(*function->params));
			PpuCcSymbol *symbol = &function->params[function->param_count++];

			memset(symbol, 0, sizeof(*symbol));
			symbol->name = ppu_cc_strdup(param->value);
			symbol->type = ppu_cc_strdup(type->value);
			symbol->token = (PpuCcToken){.line = param->line, .col = param->col};
			symbol->reg = -1;
			symbol->init = true;
			if (!cc_match_token(parser, ","))
				break;
		}
	}
	if (!cc_expect_token(parser, ")", "expected ')' after inline parameters"))
		goto fail;
	function->body = parse_block(parser);
	if (!function->body)
		goto fail;
	return function;
fail:
	ppu_cc_function_free(function);
	return NULL;
}

PpuCcProgram *ppu_cc_parse(const char *source, PpuCcError *error)
{
	PpuCcTokens tokens = {0};
	PpuCcProgram *program = NULL;

	if (!ppu_cc_lex(source, &tokens, error)) {
		ppu_cc_tokens_free(&tokens);
		return NULL;
	}
	Parser parser = {&tokens, 0, error};
	program = ppu_calloc(1, sizeof(*program));
	while (cc_token_is(&parser, "inline")) {
		PpuCcFunction *function = parse_inline_function(&parser);

		if (!function)
			goto fail;
		program->functions =
			ppu_realloc(program->functions,
				    (program->function_count + 1) * sizeof(*program->functions));
		program->functions[program->function_count++] = function;
	}
	PpuCcToken *hook = cc_current_token(&parser);

	if (!cc_match_token(&parser, "hook")) {
		ppu_cc_error_at(error, hook->line, hook->col,
				"missing 'hook lan_ingress;', 'hook lan_egress;', or 'hook "
				"routed_fastpath;' declaration");
		goto fail;
	}
	PpuCcToken *name = cc_expect_identifier(&parser, "expected hook name after 'hook'");

	if (!name || !cc_expect_token(&parser, ";", "expected ';' after hook declaration"))
		goto fail;
	program->hook = ppu_cc_strdup(name->value);
	program->line = hook->line;
	program->col = hook->col;
	if (cc_token_is(&parser, "{")) {
		program->body = parse_block(&parser);
		if (!program->body || strcmp(cc_current_token(&parser)->kind, "EOF"))
			goto fail;
	} else {
		program->body = stmt_new(PPU_CC_BLOCK, cc_current_token(&parser)->line,
					 cc_current_token(&parser)->col);
		while (strcmp(cc_current_token(&parser)->kind, "EOF")) {
			PpuCcStmt *stmt = parse_stmt(&parser);

			if (!stmt)
				goto fail;
			program->body->u.block.items =
				ppu_realloc(program->body->u.block.items,
					    (program->body->u.block.count + 1) *
						    sizeof(*program->body->u.block.items));
			program->body->u.block.items[program->body->u.block.count++] = stmt;
		}
	}
	ppu_cc_tokens_free(&tokens);
	return program;
fail:
	ppu_cc_tokens_free(&tokens);
	ppu_cc_program_free(program);
	return NULL;
}
