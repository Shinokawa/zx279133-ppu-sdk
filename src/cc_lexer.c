// SPDX-License-Identifier: MIT
// PPUC tokenizer with one-based source positions.

#define _POSIX_C_SOURCE 200809L
#include "cc_internal.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static void cc_token_push(PpuCcTokens *tokens, PpuCcToken token)
{
	if (tokens->count == tokens->cap) {
		tokens->cap = tokens->cap ? tokens->cap * 2 : 64;
		tokens->items = ppu_realloc(tokens->items, tokens->cap * sizeof(*tokens->items));
	}
	tokens->items[tokens->count++] = token;
}

static bool cc_is_alpha(char character)
{
	return isalpha((unsigned char)character) || character == '_';
}

static bool cc_is_alnum(char character)
{
	return isalnum((unsigned char)character) || character == '_';
}

static bool cc_skip_line_comment(const char *source, size_t length, size_t *position,
				 size_t *column)
{
	if (*position + 1 >= length || source[*position] != '/' || source[*position + 1] != '/')
		return false;
	while (*position < length && source[*position] != '\n') {
		(*position)++;
		(*column)++;
	}
	return true;
}

static bool cc_skip_block_comment(const char *source, size_t length, size_t *position, size_t *line,
				  size_t *column, PpuCcError *error)
{
	if (*position + 1 >= length || source[*position] != '/' || source[*position + 1] != '*')
		return false;
	size_t start_line = *line;
	size_t start_column = *column;

	*position += 2;
	*column += 2;
	while (*position + 1 < length &&
	       !(source[*position] == '*' && source[*position + 1] == '/')) {
		if (source[*position] == '\n') {
			(*line)++;
			*column = 1;
		} else {
			(*column)++;
		}
		(*position)++;
	}
	if (*position + 1 >= length) {
		ppu_cc_error_at(error, start_line, start_column, "unterminated block comment");
		return true;
	}
	*position += 2;
	*column += 2;
	return true;
}

static bool cc_lex_identifier(const char *source, size_t length, size_t *position, size_t *column,
			      PpuCcToken *token)
{
	size_t start = *position;

	while (*position < length && cc_is_alnum(source[*position])) {
		(*position)++;
		(*column)++;
	}
	strcpy(token->kind, "IDENT");
	token->value = ppu_cc_strndup(source + start, *position - start);
	return true;
}

static bool cc_lex_number(const char *source, size_t length, size_t *position, size_t *column,
			  size_t token_line, size_t token_column, PpuCcToken *token,
			  PpuCcError *error)
{
	size_t start = *position;

	if (*position + 1 < length && source[*position] == '0' &&
	    (source[*position + 1] == 'x' || source[*position + 1] == 'X')) {
		*position += 2;
		*column += 2;
		size_t digits_start = *position;

		while (*position < length && cc_is_alnum(source[*position])) {
			(*position)++;
			(*column)++;
		}
		char *digits = ppu_cc_strndup(source + digits_start, *position - digits_start);
		bool valid = *digits != 0;

		for (char *cursor = digits; *cursor; cursor++)
			if (*cursor != '_' && !isxdigit((unsigned char)*cursor))
				valid = false;
		if (!valid) {
			free(digits);
			ppu_cc_error_at(error, token_line, token_column,
					"invalid hexadecimal integer");
			return false;
		}
		free(digits);
	} else {
		while (*position < length &&
		       (isdigit((unsigned char)source[*position]) || source[*position] == '_')) {
			(*position)++;
			(*column)++;
		}
	}
	strcpy(token->kind, "INT");
	token->value = ppu_cc_strndup(source + start, *position - start);
	return true;
}

static bool cc_is_two_character_symbol(const char *source, size_t length, size_t position)
{
	if (position + 1 >= length)
		return false;
	return (source[position] == '=' && source[position + 1] == '=') ||
	       (source[position] == '!' && source[position + 1] == '=') ||
	       (source[position] == '&' && source[position + 1] == '&') ||
	       (source[position] == '|' && source[position + 1] == '|') ||
	       (source[position] == '<' && source[position + 1] == '=') ||
	       (source[position] == '>' && source[position + 1] == '=') ||
	       (source[position] == '<' && source[position + 1] == '<');
}

bool ppu_cc_lex(const char *source, PpuCcTokens *tokens, PpuCcError *error)
{
	size_t position = 0;
	size_t line = 1;
	size_t column = 1;
	size_t length = strlen(source);

	while (position < length) {
		char character = source[position];

		if (isspace((unsigned char)character)) {
			if (character == '\n') {
				line++;
				column = 1;
			} else {
				column++;
			}
			position++;
			continue;
		}
		if (cc_skip_line_comment(source, length, &position, &column))
			continue;
		bool block_comment =
			cc_skip_block_comment(source, length, &position, &line, &column, error);

		if (block_comment) {
			if (error->msg[0])
				return false;
			continue;
		}
		PpuCcToken token = {0};
		size_t token_line = line;
		size_t token_column = column;

		token.line = line;
		token.col = column;
		if (cc_is_alpha(character)) {
			if (!cc_lex_identifier(source, length, &position, &column, &token))
				return false;
			cc_token_push(tokens, token);
			continue;
		}
		if (isdigit((unsigned char)character)) {
			if (!cc_lex_number(source, length, &position, &column, token_line,
					   token_column, &token, error))
				return false;
			cc_token_push(tokens, token);
			continue;
		}
		if (cc_is_two_character_symbol(source, length, position)) {
			strcpy(token.kind, "SYMBOL");
			token.value = ppu_cc_strndup(source + position, 2);
			cc_token_push(tokens, token);
			position += 2;
			column += 2;
			continue;
		}
		if (strchr("{}()[];,.=&*+-<>!:|", character)) {
			strcpy(token.kind, "SYMBOL");
			token.value = ppu_cc_strdup((char[]){character, 0});
			cc_token_push(tokens, token);
			position++;
			column++;
			continue;
		}
		ppu_cc_error_at(error, line, column, "unexpected character '%c'", character);
		return false;
	}
	PpuCcToken end_token = {0};

	strcpy(end_token.kind, "EOF");
	end_token.value = ppu_cc_strdup("EOF");
	end_token.line = line;
	end_token.col = column;
	cc_token_push(tokens, end_token);
	return true;
}
