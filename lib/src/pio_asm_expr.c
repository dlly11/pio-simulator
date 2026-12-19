/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"

#include "pio_sim_internal.h"

#include <stdio.h>
#include <string.h>

/* Parse directly from the expression. Leading zeros do not consume bits. */
static bool parse_digits(const char *s, size_t length, uint32_t *out)
{
    const char *end = s + length;
    uint32_t base = 10U;
    if (length >= 2U && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16U;
        s += 2;
    } else if (length >= 2U && s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
        base = 2U;
        s += 2;
    }
    if (s == end) {
        return false;
    }
    uint32_t value = 0;
    for (; s != end; s++) {
        uint32_t digit;
        if (*s >= '0' && *s <= '9') {
            digit = (uint32_t)(*s - '0');
        } else if (*s >= 'a' && *s <= 'f') {
            digit = (uint32_t)(*s - 'a') + 10U;
        } else if (*s >= 'A' && *s <= 'F') {
            digit = (uint32_t)(*s - 'A') + 10U;
        } else {
            return false;
        }
        if (digit >= base || value > (UINT32_MAX - digit) / base) {
            return false;
        }
        value = (value * base) + digit;
    }
    *out = value;
    return true;
}

static bool named_literal(const char *name, uint32_t *out)
{
    if (pa_ieq(name, "one")) {
        *out = 1U;
    } else if (pa_ieq(name, "zero")) {
        *out = 0U;
    } else {
        return false;
    }
    return true;
}

bool pa_uint_literal(const char *s, uint32_t *out)
{
    return s != NULL && (named_literal(s, out) || parse_digits(s, strlen(s), out));
}

int pa_find_label(const asm_ctx_t *ctx, const char *name)
{
    for (uint8_t i = 0; i < ctx->label_count; i++) {
        if (strcmp(ctx->labels[i].name, name) == 0) {
            return (int)ctx->labels[i].index;
        }
    }
    return -1;
}

define_t *pa_find_define(asm_ctx_t *ctx, const char *name)
{
    for (uint8_t i = 0; i < ctx->define_count; i++) {
        if (strcmp(ctx->defines[i].name, name) == 0) {
            return &ctx->defines[i];
        }
    }
    return NULL;
}

/* Resolve only referenced definitions. The active chain detects cycles. */
static bool resolve_define(asm_ctx_t *ctx, define_t *d)
{
    if (d->resolved) {
        return true;
    }
    if (d->visiting) {
        char msg[PIO_ASM_ERR_LEN];
        (void)snprintf(msg, sizeof(msg), "circular .define reference: '%s'", d->name);
        ctx->line_no = d->line;
        pa_set_error(ctx, msg);
        return false;
    }
    d->visiting = true;
    d->resolved = pa_parse_expression(ctx, d->expr, &d->value);
    d->visiting = false;
    if (!d->resolved) {
        char msg[PIO_ASM_ERR_LEN];
        (void)snprintf(msg, sizeof(msg), "unresolvable .define '%s'", d->name);
        ctx->line_no = d->line;
        pa_set_error(ctx, msg);
    }
    return d->resolved;
}

/* Keep 32-bit patterns through every operation, including cached definitions.
 * Division interprets each operand as signed. Widen first so INT32_MIN / -1
 * has a well-defined result before wrapping back to 32 bits. */
static int64_t signed_operand(uint32_t bits)
{
    return bits <= INT32_MAX ? (int64_t)bits : (int64_t)bits - (INT64_C(1) << 32U);
}

/* pioasm precedence, tightest first: bitwise, product, additive (including
 * unary minus), shifts and bit reversal. */
typedef struct {
    asm_ctx_t *ctx; /* non-const: an identifier may lazily resolve+memoise a define */
    const char *p;
    bool ok;
    bool evaluate;
} expr_t;

#define EXPR_MAX_DEPTH 64U

static bool expr_enter(expr_t *e)
{
    if (e->ctx->expr_depth >= EXPR_MAX_DEPTH) {
        pa_set_error(e->ctx, "expression nesting limit exceeded");
        e->ok = false;
        return false;
    }
    e->ctx->expr_depth++;
    return true;
}

static void expr_skip_ws(expr_t *e)
{
    while ((*e->p == ' ') || (*e->p == '\t')) {
        e->p++;
    }
}

static uint32_t expr_nested(expr_t *e);
static uint32_t expr_mul(expr_t *e);

static uint32_t expr_symbol(expr_t *e, const char *start, size_t length)
{
    char name[PIO_ASM_NAME_LEN];
    if (length == 0U || length >= sizeof(name)) {
        e->ok = false;
        return 0;
    }
    (void)memcpy(name, start, length);
    name[length] = '\0';
    uint32_t literal;
    if (named_literal(name, &literal)) {
        return literal;
    }
    if (!e->evaluate) {
        if (!pa_identifier(name)) {
            e->ok = false;
        }
        return 0;
    }
    define_t *d = pa_find_define(e->ctx, name);
    if (d != NULL) {
        if (!resolve_define(e->ctx, d)) {
            e->ok = false;
            return 0;
        }
        return d->value;
    }
    int label = pa_find_label(e->ctx, name);
    if (label >= 0) {
        return (uint32_t)label;
    }
    e->ok = false;
    return 0;
}

static uint32_t expr_primary(expr_t *e)
{
    expr_skip_ws(e);
    /* Bit reversal can start any operand and binds to the entire expression
     * to its right, up to the closing parenthesis or end of input. */
    if (e->p[0] == ':' && e->p[1] == ':') {
        e->p += 2;
        return pio_reverse32(expr_nested(e));
    }
    if (*e->p == '-') {
        e->p++;
        if (!expr_enter(e)) {
            return 0;
        }
        uint32_t value = 0U - expr_mul(e);
        e->ctx->expr_depth--;
        return value;
    }
    if (*e->p == '(') {
        e->p++;
        uint32_t v = expr_nested(e);
        expr_skip_ws(e);
        if (*e->p == ')') {
            e->p++;
        } else {
            e->ok = false;
        }
        return v;
    }

    const char *start = e->p;
    size_t length = strspn(start, PA_SYMBOL_CHARS);
    e->p += length;
    if (*start < '0' || *start > '9') {
        return expr_symbol(e, start, length);
    }
    uint32_t literal;
    if (!parse_digits(start, length, &literal)) {
        e->ok = false;
        return 0;
    }
    return literal;
}

static uint32_t expr_bit(expr_t *e) /* & | ^, tightest binary */
{
    uint32_t v = expr_primary(e);
    for (;;) {
        expr_skip_ws(e);
        char c = *e->p;
        if ((c == '&') || (c == '|') || (c == '^')) {
            e->p++;
            uint32_t r = expr_primary(e);
            v = (c == '&') ? (v & r) : ((c == '|') ? (v | r) : (v ^ r));
        } else {
            break;
        }
    }
    return v;
}

static uint32_t expr_mul(expr_t *e)
{
    uint32_t v = expr_bit(e);
    for (;;) {
        expr_skip_ws(e);
        char c = *e->p;
        if (c == '*') {
            e->p++;
            v *= expr_bit(e);
        } else if (c == '/') {
            e->p++;
            uint32_t r = expr_bit(e);
            if (!e->evaluate) {
                continue;
            }
            if (r == 0) {
                e->ok = false;
            } else {
                v = (uint32_t)(signed_operand(v) / signed_operand(r));
            }
        } else {
            break;
        }
    }
    return v;
}

static uint32_t expr_add(expr_t *e)
{
    uint32_t v = expr_mul(e);
    for (;;) {
        expr_skip_ws(e);
        char c = *e->p;
        if (c == '+') {
            e->p++;
            v += expr_mul(e);
        } else if (c == '-') {
            e->p++;
            v -= expr_mul(e);
        } else {
            break;
        }
    }
    return v;
}

static uint32_t expr_do_shift(expr_t *e, uint32_t v, uint32_t by, bool left)
{
    if (!e->evaluate) {
        return 0;
    }
    if (by >= 32U) {
        e->ok = false;
        return 0;
    }
    if (left) {
        return v << by;
    }
    /* Sign-fill without relying on a compiler's right shift of negative values. */
    return v <= INT32_MAX ? v >> by : ~(~v >> by);
}

static uint32_t expr_shift(expr_t *e) /* << >>, loosest binary */
{
    uint32_t v = expr_add(e);
    for (;;) {
        expr_skip_ws(e);
        if ((e->p[0] == '<') && (e->p[1] == '<')) {
            e->p += 2;
            v = expr_do_shift(e, v, expr_add(e), true);
        } else if ((e->p[0] == '>') && (e->p[1] == '>')) {
            e->p += 2;
            v = expr_do_shift(e, v, expr_add(e), false);
        } else {
            break;
        }
    }
    return v;
}

static uint32_t expr_nested(expr_t *e)
{
    if (!expr_enter(e)) {
        return 0;
    }
    uint32_t v = expr_shift(e);
    e->ctx->expr_depth--;
    return v;
}

bool pa_parse_expression(asm_ctx_t *ctx, const char *s, uint32_t *out)
{
    /* Two adjacent minus signs form the JMP post-decrement token. */
    if (strstr(s, "--") != NULL) {
        pa_set_error(ctx, "unexpected -- in expression");
        return false;
    }
    expr_t e = {.ctx = ctx, .p = s, .ok = true, .evaluate = out != NULL};
    uint32_t v = expr_nested(&e);
    expr_skip_ws(&e);
    if (!e.ok || (*e.p != '\0')) {
        return false;
    }
    if (out != NULL) {
        *out = v;
    }
    return true;
}

/* Ordinary operands require parentheses around compound expressions. */
bool pa_resolve_value(asm_ctx_t *ctx, const char *s, uint32_t *out)
{
    if (*s != '(' && s[strspn(s, PA_SYMBOL_CHARS)] != '\0') {
        return false;
    }
    return pa_parse_expression(ctx, s, out);
}

/* Join tokens [from, n) with single spaces into `buf` for expression parsing
 * (operands may span tokens when operators are spaced). Returns false if the
 * buffer is too small or the range is empty. */
bool pa_join_tokens(char *const tok[], uint8_t from, uint8_t n, char *buf, size_t bufsz)
{
    size_t pos = 0;
    for (uint8_t i = from; i < n; i++) {
        size_t tl = strlen(tok[i]);
        if ((pos + tl + 2U) >= bufsz) {
            return false;
        }
        if (pos > 0U) {
            buf[pos] = ' ';
            pos++;
        }
        (void)memcpy(&buf[pos], tok[i], tl);
        pos += tl;
    }
    buf[pos] = '\0';
    return pos > 0U;
}

/* Resolve an expression spanning tokens [from, n). */
bool pa_resolve_uint_join(asm_ctx_t *ctx, char *const tok[], uint8_t from, uint8_t n, uint32_t *out)
{
    char buf[MAX_LINE];
    if (!pa_join_tokens(tok, from, n, buf, sizeof(buf))) {
        return false;
    }
    return pa_parse_expression(ctx, buf, out);
}
