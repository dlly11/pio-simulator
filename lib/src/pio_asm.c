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
    if (pa_version(ctx) < need) {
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

static void declare_label(pa_parse_state_t *ps, const char *name, bool is_public)
{
    asm_ctx_t *ctx = ps->ctx;
    if (ctx->label_count >= PIO_ASM_MAX_LABELS) {
        pa_set_error(ctx, "too many labels");
    } else if (strlen(name) >= PIO_ASM_NAME_LEN) {
        pa_set_error(ctx, "label name too long");
    } else if (!pa_identifier(name)) {
        pa_set_error(ctx, "invalid or reserved label");
    } else if (pa_find_label(ctx, name) >= 0) {
        pa_set_error(ctx, "duplicate label");
    } else if (pa_find_define(ctx, name) != NULL) {
        pa_set_error(ctx, "symbol already defined as a define");
    } else {
        pio_source_label_t *label = &ctx->labels[ctx->label_count++];
        label->line = (uint32_t)ctx->line_no;
        (void)snprintf(label->name, sizeof(label->name), "%s", name);
        label->index = ps->idx;
        label->is_public = is_public;
    }
}

/* Skip a label prefix without mistaking the bit-reversal operator for a colon. */
static char *skip_label(pa_parse_state_t *ps, char *line)
{
    char *name = strip_public(line);
    bool is_public = name != line;
    char *colon = strchr(name, ':');
    if (colon == NULL || colon[1] == ':') {
        if (is_public) {
            pa_set_error(ps->ctx, "expected public label");
        }
        return line;
    }
    if (ps->pass == PA_SCAN) {
        char *end = (colon > name && colon[-1] == ' ') ? colon - 1 : colon;
        *end = '\0';
        declare_label(ps, name, is_public);
    }
    char *rest = colon + 1;
    return rest + strspn(rest, " \t");
}

/* Mnemonics and .word occupy one slot in every pass. Earlier passes only
 * need the index, so the value may still reference a forward label. */
line_result_t pa_add_instruction(pa_parse_state_t *ps, uint16_t word)
{
    if (ps->idx >= PIO_ASM_MAX_INSNS) {
        pa_set_error(ps->ctx, "program exceeds 32 instructions");
        return LINE_ERROR;
    }
    if (ps->pass == PA_EMIT) {
        ps->ctx->out->insns[ps->idx] = word;
        if (ps->ctx->map != NULL) {
            ps->ctx->map->line[ps->idx] = (uint32_t)ps->ctx->line_no;
        }
    }
    ps->idx++;
    return LINE_OK;
}

static line_result_t handle_instruction(pa_parse_state_t *ps, const char *line)
{
    uint16_t word = 0;
    if (ps->pass == PA_EMIT) {
        pa_tokens_t tokens;
        if (!pa_tokenize(ps->ctx, line, &tokens) || !pa_assemble_insn(ps->ctx, &tokens, &word)) {
            return LINE_ERROR;
        }
    }
    return pa_add_instruction(ps, word);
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
    line = skip_label(ps, line);
    if (!ps->ctx->out->ok) {
        return LINE_ERROR;
    }
    return *line == '\0' ? LINE_OK : handle_instruction(ps, line);
}

/* Run one pass over the source. Returns false (with error set) on failure. */
static bool run_pass(asm_ctx_t *ctx, const char *src, const char *name, pa_pass_t pass)
{
    pa_parse_state_t ps = {.ctx = ctx, .name = name, .pass = pass};
    ctx->line_no = 0;
    const char *cursor = src;
    line_result_t result = LINE_OK;
    while (*cursor != '\0' && result == LINE_OK) {
        char line[MAX_LINE];
        ctx->line_no++;
        if (!pa_read_line(&ps, &cursor, line)) {
            return false;
        }
        if (*line != '\0') {
            result = process_line(&ps, line);
        }
    }
    if (result == LINE_ERROR) {
        return false;
    }
    /* A block comment on the next .program line belongs to that program. */
    if (result != LINE_DONE && (ps.in_verbatim || ps.in_block_comment)) {
        pa_set_error(ctx, "unterminated code block or comment");
        return false;
    }
    return pass != PA_CONFIG || pa_finish_config(&ps);
}

bool pio_asm_assemble(const char *src, const char *name, pio_program_t *out)
{
    return pio_asm_assemble_ex(src, name, out, NULL, NULL);
}

bool pio_asm_assemble_ex(const char *src, const char *name, pio_program_t *out,
                         pio_source_map_t *map, pio_asm_constants_t *constants)
{
    if (map != NULL) {
        *map = (pio_source_map_t){0};
    }
    if (constants != NULL) {
        *constants = (pio_asm_constants_t){0};
    }
    if (out == NULL) {
        return false;
    }
    (void)memset(out, 0, sizeof(*out));
    if (src == NULL) {
        (void)snprintf(out->error, sizeof(out->error), "missing program source");
        return false;
    }
    out->ok = true;
    out->pio_version = -1; /* unset */

    asm_ctx_t ctx = {.out = out, .map = map};
    if (!run_pass(&ctx, src, name, PA_SCAN) || !run_pass(&ctx, src, name, PA_CONFIG) ||
        !run_pass(&ctx, src, name, PA_EMIT)) {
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
    if (constants != NULL) {
        uint8_t count = 0;
        for (uint8_t i = 0; i < ctx.define_count; i++) {
            define_t *d = &ctx.defines[i];
            if (!d->is_public) {
                continue;
            }
            if (!pa_resolve_define(&ctx, d)) {
                return false;
            }
            pio_asm_constant_t *entry = &constants->entries[count++];
            (void)memcpy(entry->name, d->name, sizeof entry->name);
            entry->value = d->value;
            entry->line = (uint32_t)d->line;
            entry->global = d->global;
        }
        constants->count = count;
    }
    if (map != NULL) {
        (void)memcpy(map->labels, ctx.labels, sizeof ctx.labels);
        map->label_count = ctx.label_count;
        map->count = out->count;
    }
    return true;
}

bool pio_asm_get_constant(const pio_asm_constants_t *constants, const char *name, uint32_t *value)
{
    if (constants == NULL || constants->count > PIO_ASM_MAX_DEFINES || name == NULL ||
        value == NULL) {
        return false;
    }
    for (uint8_t i = 0; i < constants->count; i++) {
        const pio_asm_constant_t *entry = &constants->entries[i];
        if (strcmp(name, entry->name) == 0) {
            *value = entry->value;
            return true;
        }
    }
    return false;
}
