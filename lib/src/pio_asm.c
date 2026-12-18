/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"

#include <stdio.h>
#include <string.h>

void pa_set_error(asm_ctx_t *ctx, const char *msg)
{
    if (ctx->out->ok) {
        ctx->out->ok = false;
        ctx->out->error_line = ctx->line_no;
        (void)snprintf(ctx->out->error, PIO_ASM_ERR_LEN, "%s", msg);
    }
}

#if PIO_SIM_PIO_VERSION >= 1
/* A v1 build can still assemble a program declared for v0. */
bool pa_require_prog_version(asm_ctx_t *ctx, int need, const char *what)
{
    int eff = (ctx->out->pio_version >= 0) ? ctx->out->pio_version : PIO_SIM_PIO_VERSION;
    if (eff < need) {
        char msg[PIO_ASM_ERR_LEN];
        (void)snprintf(msg, sizeof msg, "PIO version %d is required for %s", need, what);
        pa_set_error(ctx, msg);
        return false;
    }
    return true;
}
#endif
/* Both PUBLIC and * export a label. Whitespace is already normalised. */
static char *strip_public(char *line)
{
    if (line[0] == '*') {
        return line + (line[1] == ' ' ? 2 : 1);
    }
    if (strcspn(line, " ") == 6U && line[6] == ' ') {
        line[6] = '\0';
        bool is_public = pa_ieq(line, "public");
        line[6] = ' ';
        if (is_public) {
            return line + 7;
        }
    }
    return line;
}

static bool handle_label(pa_parse_state_t *ps, char **line_io)
{
    char *orig = *line_io;
    char *line = strip_public(orig);
    bool is_public = (line != orig);
    *line_io = line;

    char *colon = strchr(line, ':');
    if (colon == NULL || colon[1] == ':') {
        if (is_public) {
            pa_set_error(ps->ctx, "expected public label");
        }
        return false;
    }
    size_t namelen = (size_t)(colon - line);
    if (namelen > 0 && line[namelen - 1U] == ' ') {
        namelen--;
    }
    asm_ctx_t *ctx = ps->ctx;
    if (ps->pass == 0) {
        if (ctx->label_count >= MAX_LABELS) {
            pa_set_error(ctx, "too many labels");
        } else if (namelen >= sizeof(ctx->labels[0].name)) {
            pa_set_error(ctx, "label name too long");
        } else {
            char *slot = ctx->labels[ctx->label_count].name;
            (void)memcpy(slot, line, namelen);
            slot[namelen] = '\0';
            if (!pa_identifier(slot)) {
                pa_set_error(ctx, "invalid or reserved label");
            } else if (pa_find_label(ctx, slot) >= 0) {
                pa_set_error(ctx, "duplicate label"); /* pioasm errors; don't shadow */
            } else if (pa_define_declared(ctx, slot)) {
                pa_set_error(ctx, "symbol already defined as a define");
            } else {
                ctx->labels[ctx->label_count].index = ps->idx;
                ctx->labels[ctx->label_count].is_public = is_public;
                ctx->label_count++;
            }
        }
    }
    char *rest = &colon[1];
    while ((*rest == ' ') || (*rest == '\t')) {
        rest++;
    }
    *line_io = rest;
    return *rest == '\0';
}

static line_result_t handle_instruction(pa_parse_state_t *ps, const char *line)
{
    if (ps->idx >= PIO_ASM_MAX_INSNS) {
        pa_set_error(ps->ctx, "program exceeds 32 instructions");
        return LINE_ERROR;
    }
    if (ps->pass == 2) {
        pa_tokens_t tokens;
        uint16_t insn = 0;
        if (!pa_tokenize(ps->ctx, line, &tokens) ||
            !pa_assemble_insn(ps->ctx, tokens.items, tokens.count, &insn)) {
            return LINE_ERROR;
        }
        ps->ctx->out->insns[ps->idx] = insn;
    }
    ps->idx++;
    return LINE_OK;
}

/* Process one cleaned, non-empty line. */
static line_result_t process_line(pa_parse_state_t *ps, char *line)
{
    if (ps->in_verbatim) {
        if (strcmp(line, "%}") == 0) {
            ps->in_verbatim = false;
        }
        return LINE_OK;
    }
    if (line[0] == '%') {
        if (line[strlen(line) - 1U] != '{') {
            pa_set_error(ps->ctx, "invalid code block");
            return LINE_ERROR;
        }
        ps->in_verbatim = true;
        return LINE_OK;
    }
    if (line[0] == '.') {
        return pa_handle_directive(ps, line);
    }
    if (!ps->seen_any_program) {
        pa_set_error(ps->ctx, "instruction or label outside a program");
        return LINE_ERROR;
    }
    if (!ps->in_program) {
        return LINE_OK;
    }
    bool label_only = handle_label(ps, &line);
    if (!ps->ctx->out->ok) {
        return LINE_ERROR; /* label table overflow / name too long */
    }
    if (label_only) {
        return LINE_OK; /* label-only line */
    }
    return handle_instruction(ps, line);
}

/* Run one pass over the source. Returns false (with error set) on failure. */
static bool run_pass(pa_parse_state_t *ps, const char *src)
{
    ps->in_program = false;
    ps->in_verbatim = false;
    ps->in_block_comment = false;
    ps->seen_any_program = false;
    ps->idx = 0;
    ps->ctx->line_no = 0;
    const char *cursor = src;
    while (*cursor != '\0') {
        char line[MAX_LINE];
        ps->ctx->line_no++;
        if (!pa_read_line(ps, &cursor, line)) {
            return false;
        }
        if (*line == '\0') {
            continue;
        }
        line_result_t r = process_line(ps, line);
        if (r != LINE_OK) {
            return r == LINE_DONE;
        }
    }
    if (ps->in_verbatim || ps->in_block_comment) {
        pa_set_error(ps->ctx, "unterminated code block or comment");
        return false;
    }
    return true;
}

bool pio_asm_assemble(const char *src, const char *name, pio_program_t *out)
{
    if (out == NULL) {
        return false;
    }
    (void)memset(out, 0, sizeof(*out));
    if (src == NULL) {
        (void)snprintf(out->error, sizeof(out->error), "missing program source");
        return false;
    }
    out->ok = true;
    out->wrap_bottom = 0;
    out->wrap_top = 0xFF;  /* sentinel: .wrap not yet seen */
    out->pio_version = -1; /* unset */

    asm_ctx_t ctx;
    (void)memset(&ctx, 0, sizeof(ctx));
    ctx.out = out;

    pa_parse_state_t ps = {.ctx = &ctx, .name = name, .pass = 0};

    /* Collect names and the target version before resolving forward references. */
    if (!run_pass(&ps, src)) {
        return false;
    }

    /* Resolve configuration before encoding instructions. */
    ps.pass = 1;
    if (!run_pass(&ps, src)) {
        return false;
    }
    out->count = ps.idx;
    if (out->wrap_top == 0xFFU) {
        out->wrap_top = (ps.idx > 0U) ? (uint8_t)(ps.idx - 1U) : 0U;
    }
    if (ps.idx == 0U) {
        pa_set_error(&ctx, "no instructions found (check program name)");
        return false;
    }
    /* `.wrap_target` sets wrap_bottom to the index at its position; == count means
     * it followed the last instruction, which pioasm rejects at assemble time. */
    if (out->wrap_bottom >= out->count) {
        pa_set_error(&ctx, ".wrap_target cannot be placed after the last instruction");
        return false;
    }

    /* Pass 2 (emit): encode instruction words. */
    ps.pass = 2;
    if (!run_pass(&ps, src)) {
        return false;
    }

    /* Expose public-label offsets (mirrors pioasm's <prog>_offset_<name>). */
    for (uint8_t i = 0; i < ctx.label_count; i++) {
        if (!ctx.labels[i].is_public) {
            continue;
        }
        if (out->public_count >= PIO_ASM_MAX_PUBLIC) {
            /* Erroring (vs silently dropping) mirrors the "too many labels" path. */
            pa_set_error(&ctx, "too many public labels");
            return false;
        }
        pio_public_label_t *pl = &out->public_labels[out->public_count];
        (void)snprintf(pl->name, sizeof(pl->name), "%s", ctx.labels[i].name);
        pl->index = ctx.labels[i].index;
        out->public_count++;
    }
    return out->ok;
}
