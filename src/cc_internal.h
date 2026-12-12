// SPDX-License-Identifier: MIT
// Internal AST, diagnostics, and generator interfaces for PPUC.

#ifndef PPU_CC_INTERNAL_H
#define PPU_CC_INTERNAL_H

#include "compiler.h"

typedef struct {
	char kind[8];
	char *value;
	size_t line;
	size_t col;
} PpuCcToken;

typedef struct {
	PpuCcToken *items;
	size_t count;
	size_t cap;
} PpuCcTokens;

typedef enum {
	PPU_CC_CONST,
	PPU_CC_VAR,
	PPU_CC_PACKET,
	PPU_CC_META,
	PPU_CC_FIELD,
	PPU_CC_BINARY,
	PPU_CC_UNARY,
	PPU_CC_CALL,
	PPU_CC_ASSIGN_EXPR
} PpuCcExprKind;

typedef struct PpuCcExpr PpuCcExpr;
typedef struct PpuCcSymbol PpuCcSymbol;
typedef struct PpuCcStmt PpuCcStmt;
typedef struct PpuCcFunction PpuCcFunction;
typedef struct PpuCcCondition PpuCcCondition;

struct PpuCcSymbol {
	char *name;
	char *type;
	PpuCcToken token;
	int reg;
	bool init;
	bool is_const;
	bool has_constant;
	uint64_t constant_value;
};

struct PpuCcCondition {
	char *kind;
	PpuCcExpr *operand;
	char *value_type;
	uint64_t immediate;
	int bit;
	int src_bit;
	int field_width;
};

struct PpuCcFunction {
	char *name;
	char *return_type;
	PpuCcSymbol *params;
	size_t param_count;
	PpuCcStmt *body;
	size_t line;
	size_t col;
};

struct PpuCcExpr {
	PpuCcExprKind kind;
	size_t line;
	size_t col;
	char *name;
	PpuCcCondition *condition;

	union {
		uint64_t value;
		PpuCcSymbol *var;

		struct {
			char *layer;
			char *type;
			PpuCcExpr *index;
		} packet;

		PpuCcExpr *offset;

		struct {
			PpuCcExpr *base;
			int msb;
			int lsb;
		} field;

		struct {
			char *op;
			PpuCcExpr *left;
			PpuCcExpr *right;
		} binary;

		struct {
			char *op;
			PpuCcExpr *operand;
		} unary;

		struct {
			char *name;
			PpuCcExpr **args;
			size_t arg_count;
			PpuCcFunction *function;
		} call;

		struct {
			PpuCcExpr *target;
			PpuCcExpr *value;
		} assign;
	} u;
};

typedef enum {
	PPU_CC_BLOCK,
	PPU_CC_DECL,
	PPU_CC_ASSIGN,
	PPU_CC_IF,
	PPU_CC_RETURN,
	PPU_CC_TRAP,
	PPU_CC_DROP,
	PPU_CC_SET_L2_TCI,
	PPU_CC_WHILE,
	PPU_CC_FOR,
	PPU_CC_DO,
	PPU_CC_BREAK,
	PPU_CC_CONTINUE,
	PPU_CC_SWITCH,
	PPU_CC_CASE
} PpuCcStmtKind;

struct PpuCcStmt {
	PpuCcStmtKind kind;
	size_t line;
	size_t col;
	PpuCcStmt *next;
	void *semantic_condition;

	union {
		struct {
			PpuCcStmt **items;
			size_t count;
		} block;

		struct {
			char *name;
			char *type;
			PpuCcExpr *initializer;
			PpuCcSymbol *symbol;
		} decl;

		struct {
			PpuCcExpr *target;
			PpuCcExpr *value;
		} assign;

		struct {
			PpuCcExpr *condition;
			PpuCcStmt *then_body;
			PpuCcStmt *else_body;
		} if_stmt;

		struct {
			PpuCcExpr *argument;
		} call;

		struct {
			PpuCcExpr *condition;
			PpuCcStmt *body;
		} while_stmt;

		struct {
			PpuCcStmt *initializer;
			PpuCcExpr *condition;
			PpuCcExpr *post;
			PpuCcStmt *body;
		} for_stmt;

		struct {
			PpuCcStmt *body;
			PpuCcExpr *condition;
		} do_stmt;

		struct {
			PpuCcExpr *selector;
			PpuCcStmt *body;
		} switch_stmt;

		struct {
			uint64_t value;
			bool is_default;
			PpuCcStmt *body;
		} case_stmt;
	} u;
};

typedef struct {
	char *hook;
	PpuCcStmt *body;
	PpuCcFunction **functions;
	size_t function_count;
	bool call_edges[64][64];
	size_t line;
	size_t col;
} PpuCcProgram;

typedef struct {
	char break_label[64];
	char continue_label[64];
	bool is_loop;
} PpuCcTarget;

typedef struct {
	int result_reg;
	char end_label[64];
} PpuCcInlineFrame;

typedef struct {
	char msg[1024];
	size_t line;
	size_t col;
	bool has_pos;
} PpuCcError;

typedef struct {
	int pool[32];
	bool avail[32];
	size_t pool_count;
	PpuBuffer lines;
	unsigned int label_counter;
	size_t instruction_count;
	uint64_t last_writes;
	PpuRegion region;
	PpuCcError *error;
	PpuCcTarget targets[32];
	size_t target_count;
	PpuCcInlineFrame inline_frames[32];
	size_t inline_count;
} PpuCcGenerator;

/* Set a diagnostic without source position. */
void ppu_cc_error(PpuCcError *error, const char *format, ...);
/* Set a diagnostic with a one-based source position. */
void ppu_cc_error_at(PpuCcError *error, size_t line, size_t column, const char *format, ...);
/* Copy a diagnostic into the public error buffer. */
void ppu_cc_copy_error(char *output, size_t output_size, const PpuCcError *error);
/* Duplicate a string for an AST node. */
char *ppu_cc_strdup(const char *text);
/* Duplicate a bounded string for an AST node. */
char *ppu_cc_strndup(const char *text, size_t len);
/* Free token storage. */
void ppu_cc_tokens_free(PpuCcTokens *tokens);
/* Recursively free a parsed program and its AST. */
void ppu_cc_program_free(PpuCcProgram *program);
void ppu_cc_stmt_free(PpuCcStmt *stmt);
void ppu_cc_function_free(PpuCcFunction *function);
void ppu_cc_expr_free(PpuCcExpr *expr);
/* Tokenize PPUC source. */
bool ppu_cc_lex(const char *source, PpuCcTokens *tokens, PpuCcError *error);
/* Parse PPUC source into an AST. */
PpuCcProgram *ppu_cc_parse(const char *source, PpuCcError *error);
/* Run type, scope, feature, and termination checks. */
bool ppu_cc_analyze(PpuCcProgram *program, PpuCcError *error);
/* Return the bit width of a PPUC scalar type. */
int ppu_cc_type_width(const char *type);
/* Infer the narrowest PPUC type for a constant. */
const char *ppu_cc_infer_type(uint64_t value);
/* Return the firmware PC for a hook name. */
int ppu_cc_hook_pc(const char *hook);
/* Generate verified assembler text from an analyzed AST. */
char *ppu_cc_generate(PpuCcGenerator *generator, PpuCcProgram *program, const char *source_name,
		      char **warnings, size_t warning_count);

#endif
