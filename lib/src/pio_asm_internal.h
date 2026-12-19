/* SPDX-License-Identifier: MIT */
#ifndef PIO_ASM_INTERNAL_H
#define PIO_ASM_INTERNAL_H

#include "pio_asm.h"
#include <stddef.h>

#define MAX_LABELS 32U
#define MAX_DEFINES 32U
#define MAX_LINE 256U
#define MAX_TOKENS 32U
#define PA_SYMBOL_CHARS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"

typedef struct {
    char name[PIO_ASM_NAME_LEN];
    uint8_t index;
    bool is_public;
} label_t;

typedef struct {
    char name[PIO_ASM_NAME_LEN];
    char expr[MAX_LINE]; /* raw value expression (joined tokens); evaluated lazily
                          * on first use, so forward symbol references resolve */
    uint32_t value;
    int line;      /* source line of the declaration (for a resolve error) */
    bool resolved; /* value memoised (evaluated on first reference) */
    bool visiting; /* on the current resolution stack; detects a cyclic define */
} define_t;

typedef struct {
    pio_program_t *out;
    label_t labels[MAX_LABELS];
    uint8_t label_count;
    define_t defines[MAX_DEFINES];
    uint8_t define_count;
    int line_no;
    bool has_side_set;
    unsigned expr_depth; /* shared by nested expressions and definitions */
} asm_ctx_t;

typedef enum {
    PA_SCAN,   /* Collect symbols and the target version. */
    PA_CONFIG, /* Resolve directives and count instruction slots. */
    PA_EMIT,   /* Encode the words once the layout is known. */
} pa_pass_t;

/* Mutable per-pass parser state. */
typedef struct {
    asm_ctx_t *ctx;
    const char *name; /* selected program, or NULL for first */
    pa_pass_t pass;
    bool in_program;
    bool seen_wrap;
    bool in_verbatim;
    bool in_block_comment;
    bool seen_any_program;
    int wrap_target_line; /* Zero if absent. */
    int in_line;          /* Effective .in directive, for cross-directive diagnostics. */
    uint8_t idx;          /* instruction index within the program */
} pa_parse_state_t;

typedef enum {
    LINE_OK,    /* processed, continue */
    LINE_DONE,  /* stop scanning (next program reached) */
    LINE_ERROR, /* error set on ctx */
} line_result_t;

typedef struct {
    char buf[MAX_LINE + MAX_TOKENS]; /* source bytes plus one NUL per token */
    char *items[MAX_TOKENS];
    uint8_t count;
    uint8_t comma_at; /* Index of the token after the optional comma, or zero. */
} pa_tokens_t;

/* Lexing */
bool pa_ieq(const char *a, const char *b);
int pa_find_keyword(const char *token, const char *const names[], size_t count);
bool pa_identifier(const char *name);
bool pa_tokenize(asm_ctx_t *ctx, const char *line, pa_tokens_t *tokens);
bool pa_read_line(pa_parse_state_t *ps, const char **cursor, char buf[MAX_LINE]);

/* Expressions and symbols */
bool pa_uint_literal(const char *s, uint32_t *out);
bool pa_resolve_value(asm_ctx_t *ctx, const char *s, uint32_t *out);
/* With a NULL result, validate syntax without resolving symbol values. */
bool pa_parse_expression(asm_ctx_t *ctx, const char *s, uint32_t *out);
bool pa_join_tokens(char *const tok[], uint8_t from, uint8_t n, char *buf, size_t bufsz);
bool pa_resolve_uint_join(asm_ctx_t *ctx, char *const tok[], uint8_t from, uint8_t n,
                          uint32_t *out);
int pa_find_label(const asm_ctx_t *ctx, const char *name);
define_t *pa_find_define(asm_ctx_t *ctx, const char *name);

/* Assembly passes */
void pa_set_error(asm_ctx_t *ctx, const char *msg);
line_result_t pa_add_instruction(pa_parse_state_t *ps, uint16_t word);
bool pa_assemble_insn(asm_ctx_t *ctx, pa_tokens_t *tokens, uint16_t *out);
line_result_t pa_handle_directive(pa_parse_state_t *ps, const char *line);
bool pa_finish_config(const pa_parse_state_t *ps);

static inline int pa_version(const asm_ctx_t *ctx)
{
    return ctx->out->pio_version < 0 ? PIO_SIM_PIO_VERSION : ctx->out->pio_version;
}

#if PIO_SIM_PIO_VERSION >= 1
bool pa_require_prog_version(asm_ctx_t *ctx, int need, const char *what);
#endif

#endif
