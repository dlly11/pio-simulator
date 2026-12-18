/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"

#include "pio_sim_internal.h"

#include <stdio.h>
#include <string.h>

bool pa_uint_literal(const char *s_in, uint32_t *out)
{
    const char *s = s_in;
    if ((s == NULL) || (*s == '\0')) {
        return false;
    }
    if (pa_ieq(s, "one") || pa_ieq(s, "zero")) {
        *out = pa_ieq(s, "one") ? 1U : 0U;
        return true;
    }
    uint32_t v = 0;
    int base = 10;
    if ((s[0] == '0') && ((s[1] == 'x') || (s[1] == 'X'))) {
        base = 16;
        s = &s[2];
        if (*s == '\0') {
            return false;
        }
    } else if ((s[0] == '0') && ((s[1] == 'b') || (s[1] == 'B'))) {
        base = 2;
        s = &s[2];
        if (*s == '\0') {
            return false;
        }
    } else {
        /* decimal */
    }
    for (; *s; s++) {
        uint32_t digit;
        if ((base == 2) && ((*s == '0') || (*s == '1'))) {
            digit = (uint32_t)(*s - '0');
        } else if ((base != 2) && (*s >= '0') && (*s <= '9')) {
            digit = (uint32_t)(*s - '0');
        } else if ((base == 16) && (*s >= 'a') && (*s <= 'f')) {
            digit = (uint32_t)(*s - 'a') + 10U;
        } else if ((base == 16) && (*s >= 'A') && (*s <= 'F')) {
            digit = (uint32_t)(*s - 'A') + 10U;
        } else {
            return false;
        }
        /* Reject literals that don't fit in 32 bits rather than silently wrapping
         * into a bogus operand. */
        if (v > ((UINT32_MAX - digit) / (uint32_t)base)) {
            return false;
        }
        v = (v * (uint32_t)base) + digit;
    }
    *out = v;
    return true;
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

/* True if `name` has been DECLARED as a define, resolved or not. Used for
 * duplicate/collision checks, and to route an identifier to define resolution. */
bool pa_define_declared(const asm_ctx_t *ctx, const char *name)
{
    for (uint8_t i = 0; i < ctx->define_count; i++) {
        if (strcmp(ctx->defines[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

/* pioasm evaluates only referenced defines. Track the active chain for cycles. */
static bool resolve_define_value(asm_ctx_t *ctx, const char *name, uint32_t *out)
{
    for (uint8_t i = 0; i < ctx->define_count; i++) {
        define_t *d = &ctx->defines[i];
        if (strcmp(d->name, name) != 0) {
            continue;
        }
        if (d->resolved) {
            *out = d->value;
            return true;
        }
        if (d->visiting) {
            /* Re-entered while resolving: this define is in a reference cycle.
             * Name it and pin the error here; first-error-wins keeps this over
             * the enclosing frame's generic resolve failure as the stack unwinds. */
            char msg[PIO_ASM_ERR_LEN];
            (void)snprintf(msg, sizeof(msg), "circular .define reference: '%s'", d->name);
            ctx->line_no = d->line;
            pa_set_error(ctx, msg);
            return false;
        }
        d->visiting = true;
        bool ok = pa_resolve_uint(ctx, d->expr, &d->value);
        d->visiting = false;
        if (!ok) {
            char msg[PIO_ASM_ERR_LEN];
            (void)snprintf(msg, sizeof(msg), "unresolvable .define '%s' (undefined symbol)",
                           d->name);
            ctx->line_no = d->line;
            pa_set_error(ctx, msg);
            return false;
        }
        d->resolved = true;
        *out = d->value;
        return true;
    }
    return false;
}

/* pioasm precedence, tightest first: bitwise, product, additive (including
 * unary minus), shifts and bit reversal. Use unsigned arithmetic for wrap. */
typedef struct {
    asm_ctx_t *ctx; /* non-const: an identifier may lazily resolve+memoise a define */
    const char *p;
    bool ok;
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

static int64_t expr_reverse(expr_t *e); /* lowest-precedence entry, fwd decl */
static int64_t expr_mul(expr_t *e);     /* unary-minus operand tier, fwd decl */

static int64_t expr_primary(expr_t *e)
{
    expr_skip_ws(e);
    if (*e->p == '-') {
        e->p++;
        if (!expr_enter(e)) {
            return 0;
        }
        int64_t value = (int64_t)(0U - (uint64_t)expr_mul(e));
        e->ctx->expr_depth--;
        return value;
    }
    if (*e->p == '(') {
        e->p++;
        int64_t v = expr_reverse(e);
        expr_skip_ws(e);
        if (*e->p == ')') {
            e->p++;
        } else {
            e->ok = false;
        }
        return v;
    }
    if ((*e->p >= '0') && (*e->p <= '9')) {
        char num[35];
        size_t k = 0;
        while (((*e->p >= '0') && (*e->p <= '9')) || ((*e->p >= 'a') && (*e->p <= 'f')) ||
               ((*e->p >= 'A') && (*e->p <= 'F')) || (*e->p == 'x') || (*e->p == 'X')) {
            if (k < (sizeof(num) - 1U)) {
                num[k] = *e->p;
                k++;
            } else {
                e->ok = false;
                return 0;
            }
            e->p++;
        }
        num[k] = '\0';
        uint32_t u = 0;
        if (!pa_uint_literal(num, &u)) {
            e->ok = false;
            return 0;
        }
        return (int64_t)u;
    }
    if (((*e->p >= 'a') && (*e->p <= 'z')) || ((*e->p >= 'A') && (*e->p <= 'Z')) ||
        (*e->p == '_')) {
        char id[32];
        size_t k = 0;
        while (((*e->p >= 'a') && (*e->p <= 'z')) || ((*e->p >= 'A') && (*e->p <= 'Z')) ||
               ((*e->p >= '0') && (*e->p <= '9')) || (*e->p == '_')) {
            if (k >= (sizeof(id) - 1U)) {
                /* Refuse to silently truncate; an over-long name would otherwise
                 * alias a different symbol. Matches the ".../name too long" gate
                 * on define and label declarations. */
                e->ok = false;
                return 0;
            }
            id[k] = *e->p;
            k++;
            e->p++;
        }
        id[k] = '\0';
        /* An identifier is a define first, then a label (they share a namespace,
         * so at most one matches). A declared define resolves lazily here; if its
         * own expression is unresolvable the whole expression fails. */
        if (pa_ieq(id, "one") || pa_ieq(id, "zero")) {
            return pa_ieq(id, "one") ? 1 : 0;
        }
        if (pa_define_declared(e->ctx, id)) {
            uint32_t dv = 0;
            if (!resolve_define_value(e->ctx, id, &dv)) {
                e->ok = false;
                return 0;
            }
            return (int64_t)dv;
        }
        int lbl = pa_find_label(e->ctx, id);
        if (lbl >= 0) {
            return (int64_t)lbl;
        }
        e->ok = false;
        return 0;
    }
    e->ok = false;
    return 0;
}

static int64_t expr_bit(expr_t *e) /* & | ^, tightest binary */
{
    int64_t v = expr_primary(e);
    for (;;) {
        expr_skip_ws(e);
        char c = *e->p;
        if ((c == '&') || (c == '|') || (c == '^')) {
            e->p++;
            int64_t r = expr_primary(e);
            v = (c == '&') ? (v & r) : ((c == '|') ? (v | r) : (v ^ r));
        } else {
            break;
        }
    }
    return v;
}

static int64_t expr_mul(expr_t *e)
{
    int64_t v = expr_bit(e);
    for (;;) {
        expr_skip_ws(e);
        char c = *e->p;
        if (c == '*') {
            e->p++;
            /* Wrap in the unsigned domain so overflow is defined, not UB. */
            v = (int64_t)((uint64_t)v * (uint64_t)expr_bit(e));
        } else if (c == '/') {
            e->p++;
            int64_t r = expr_bit(e);
            if (r == 0) {
                e->ok = false;
            } else if ((v == INT64_MIN) && (r == -1)) {
                /* INT64_MIN / -1 overflows (C11 6.5.5p6 UB); the true quotient
                 * is unrepresentable. Truncated to 32 bits the answer is 0
                 * either way, and no valid program divides like this. This
                 * only keeps the pathological input defined under UBSan. */
                v = INT64_MIN;
            } else {
                v /= r;
            }
        } else {
            break;
        }
    }
    return v;
}

static int64_t expr_add(expr_t *e)
{
    int64_t v = expr_mul(e);
    for (;;) {
        expr_skip_ws(e);
        char c = *e->p;
        if (c == '+') {
            e->p++;
            v = (int64_t)((uint64_t)v + (uint64_t)expr_mul(e));
        } else if (c == '-') {
            e->p++;
            v = (int64_t)((uint64_t)v - (uint64_t)expr_mul(e));
        } else {
            break;
        }
    }
    return v;
}

/* Shift `v` by `by`, computed in the unsigned domain so a negative value or a
 * shift wider than the type is defined rather than UB. A shift count outside
 * [0,63] is a malformed expression (no real program shifts that far), so flag it
 * and yield 0. */
static int64_t expr_do_shift(expr_t *e, int64_t v, int64_t by, bool left)
{
    if ((by < 0) || (by > 63)) {
        e->ok = false;
        return 0;
    }
    uint64_t u = (uint64_t)v;
    return (int64_t)(left ? (u << by) : (u >> by));
}

static int64_t expr_shift(expr_t *e) /* << >>, loosest binary */
{
    int64_t v = expr_add(e);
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

/* `::` (32-bit reverse) binds loosest of all, matching pioasm's grammar: it
 * applies to the whole expression to its right (right-recursive). */
static int64_t expr_reverse(expr_t *e)
{
    if (!expr_enter(e)) {
        return 0;
    }
    expr_skip_ws(e);
    int64_t v;
    if ((e->p[0] == ':') && (e->p[1] == ':')) {
        e->p += 2;
        v = (int64_t)pio_reverse32((uint32_t)expr_reverse(e));
    } else {
        v = expr_shift(e);
    }
    e->ctx->expr_depth--;
    return v;
}

/* Resolve an integer operand: a full expression (literal / define / label /
 * arithmetic). Truncated to 32 bits. Non-const ctx: evaluating an identifier may
 * lazily resolve and memoise a referenced define. */
bool pa_resolve_uint(asm_ctx_t *ctx, const char *s, uint32_t *out)
{
    expr_t e = {ctx, s, true};
    int64_t v = expr_reverse(&e);
    expr_skip_ws(&e);
    if (!e.ok || (*e.p != '\0')) {
        return false;
    }
    *out = (uint32_t)((uint64_t)v & 0xFFFFFFFFU);
    return true;
}

/* Ordinary operands require parentheses around compound expressions. */
bool pa_resolve_value(asm_ctx_t *ctx, const char *s, uint32_t *out)
{
    if (*s != '(' &&
        s[strspn(s, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_")] != '\0') {
        return false;
    }
    return pa_resolve_uint(ctx, s, out);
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
    return pa_resolve_uint(ctx, buf, out);
}

/* Declare a `.define`d symbol without evaluating it: store the name and the raw
 * value expression for lazy resolution on first use (resolve_define_value).
 * Duplicate names are rejected (pioasm treats a redefinition as an error).
 * Returns false on failure (over-long name, over-long expression, duplicate, or
 * table full). */
bool pa_declare_define(asm_ctx_t *ctx, const char *name, const char *expr, int line)
{
    if ((strlen(name) >= sizeof(ctx->defines[0].name)) ||
        (strlen(expr) >= sizeof(ctx->defines[0].expr))) {
        return false;
    }
    if (pa_define_declared(ctx, name)) {
        return false;
    }
    if (ctx->define_count >= MAX_DEFINES) {
        return false;
    }
    define_t *d = &ctx->defines[ctx->define_count];
    (void)snprintf(d->name, sizeof(d->name), "%s", name);
    (void)snprintf(d->expr, sizeof(d->expr), "%s", expr);
    d->value = 0;
    d->line = line;
    d->resolved = false;
    d->visiting = false;
    ctx->define_count++;
    return true;
}
