/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"

#include <string.h>

static char lower_ascii(char c)
{
    if ((c >= 'A') && (c <= 'Z')) {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

bool pa_ieq(const char *a_in, const char *b_in)
{
    const char *a = a_in;
    const char *b = b_in;
    while (*a && *b) {
        if (lower_ascii(*a) != lower_ascii(*b)) {
            return false;
        }
        a++;
        b++;
    }
    return (*a == '\0') && (*b == '\0');
}

bool pa_identifier(const char *name)
{
    static const char *const keywords[] = {
        "jmp",     "wait",   "in",     "out",      "push",   "pull",    "mov",     "irq",
        "set",     "nop",    "public", "optional", "opt",    "side",    "sideset", "side_set",
        "pin",     "gpio",   "osre",   "pins",     "null",   "pindirs", "x",       "y",
        "pc",      "exec",   "isr",    "osr",      "status", "block",   "noblock", "iffull",
        "ifempty", "rel",    "clear",  "nowait",   "jmppin", "next",    "prev",    "txrx",
        "tx",      "rx",     "txput",  "txget",    "putget", "one",     "zero",    "rp2040",
        "rp2350",  "rxfifo", "txfifo", "left",     "right",  "auto",    "manual",
    };
    const char *allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
    if (*name == '\0' || (*name >= '0' && *name <= '9') || name[strspn(name, allowed)] != '\0') {
        return false;
    }
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
        if (pa_ieq(name, keywords[i])) {
            return false;
        }
    }
    return true;
}

/* Consume a whole physical line, counting only source text against MAX_LINE.
 * The end of a long block comment can appear beyond the line buffer. */
bool pa_read_line(pa_parse_state_t *ps, const char **cursor, char buf[MAX_LINE])
{
    const char *s = *cursor;
    size_t n = 0;
    bool space = false;
    while (*s != '\0' && *s != '\n') {
        if (ps->in_block_comment) {
            if (s[0] == '*' && s[1] == '/') {
                ps->in_block_comment = false;
                s += 2;
            } else {
                s++;
            }
        } else if (!ps->in_verbatim && (s[0] == ';' || (s[0] == '/' && s[1] == '/'))) {
            s += strcspn(s, "\n");
        } else if (!ps->in_verbatim && s[0] == '/' && s[1] == '*') {
            ps->in_block_comment = true;
            space = n != 0;
            s += 2;
        } else if (*s == ' ' || *s == '\t' || *s == '\r') {
            space = n != 0;
            s++;
        } else {
            if (n + (space ? 2U : 1U) >= MAX_LINE) {
                if (!ps->in_verbatim) {
                    pa_set_error(ps->ctx, "source line too long");
                    return false;
                }
                s += strcspn(s, "\n");
                break;
            }
            if (space) {
                buf[n++] = ' ';
                space = false;
            }
            buf[n++] = *s++;
        }
    }
    buf[n] = '\0';
    *cursor = *s == '\n' ? s + 1 : s;
    return true;
}

/* Keep bracketed expressions intact. Treat operators as tokens even when the
 * adjoining operands have no spaces, e.g. x!=y, jmppin+1 or nop[3]. */
static const char *token_end(const char *s)
{
    if (*s == '(' || *s == '[') {
        char close = *s == '(' ? ')' : ']';
        unsigned depth = 1;
        const char *p = s + 1;
        while (*p != '\0' && depth != 0) {
            if (*p == *s) {
                depth++;
            } else if (*p == close) {
                depth--;
            }
            p++;
        }
        return p;
    }
    if ((s[0] == '!' && s[1] == '=') || (s[0] == ':' && s[1] == ':') ||
        (s[0] == '-' && s[1] == '-') || (s[0] == '<' && s[1] == '<')) {
        return s + 2;
    }
    const char *p = s;
    while (*p != '\0' && strchr(" ,([!~:<+", *p) == NULL && !(p[0] == '-' && p[1] == '-')) {
        p++;
    }
    return p == s ? s + 1 : p;
}

/* Commas separate specific operands. They are never general whitespace. */
static bool comma_allowed(char *const tok[], uint8_t n)
{
    if (n == 0U) {
        return false;
    }
    const char *op = tok[0];
    const char *last = tok[n - 1U];
    if (pa_ieq(op, "jmp")) {
        return n == 1U || (n == 2U && pa_ieq(last, "pin")) ||
               (n == 3U && (pa_ieq(last, "--") || pa_ieq(last, "x") || pa_ieq(last, "y") ||
                            pa_ieq(last, "osre"))) ||
               (n == 4U && pa_ieq(last, "y"));
    }
    if (pa_ieq(op, "wait")) {
        return pa_ieq(last, "gpio") || pa_ieq(last, "pin") || pa_ieq(last, "irq") ||
               pa_ieq(last, "prev") || pa_ieq(last, "next");
    }
    if (pa_ieq(op, "mov")) {
        return n > 1U && n == (pa_ieq(tok[1], "rxfifo") ? 3U : 2U);
    }
    return n == 2U && (pa_ieq(op, "in") || pa_ieq(op, "out") || pa_ieq(op, "set"));
}

bool pa_tokenize(asm_ctx_t *ctx, const char *line, pa_tokens_t *tokens)
{
    const char *s = line;
    char *dst = tokens->buf;
    uint8_t n = 0;
    uint8_t comma_at = 0;
    while (*s != '\0') {
        if (*s == ' ') {
            s++;
            continue;
        }
        if (*s == ',') {
            if (comma_at != 0U || !comma_allowed(tokens->items, n)) {
                pa_set_error(ctx, "unexpected comma");
                return false;
            }
            comma_at = n;
            s++;
            continue;
        }
        if (n == MAX_TOKENS) {
            pa_set_error(ctx, "too many tokens");
            return false;
        }
        const char *end = token_end(s);
        size_t size = (size_t)(end - s);
        tokens->items[n++] = dst;
        memcpy(dst, s, size);
        dst += size;
        *dst++ = '\0';
        s = end;
    }
    if (comma_at == n) {
        pa_set_error(ctx, "missing operand");
        return false;
    }
    tokens->count = n;
    return true;
}
