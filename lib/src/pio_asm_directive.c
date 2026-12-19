/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"
#include "pio_sim_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool parse_side_set(pa_parse_state_t *ps, char *tok[], uint8_t nt)
{
    uint32_t bits;
    if (nt < 2U || !pa_resolve_value(ps->ctx, tok[1], &bits)) {
        pa_set_error(ps->ctx, "bad .side_set");
        return false;
    }
    pio_program_t *out = ps->ctx->out;
    bool opt = false;
    bool pindirs = false;
    for (uint8_t i = 2; i < nt; i++) {
        if (!opt && !pindirs && (pa_ieq(tok[i], "opt") || pa_ieq(tok[i], "optional"))) {
            opt = true;
        } else if (!pindirs && pa_ieq(tok[i], "pindirs")) {
            pindirs = true;
        } else {
            pa_set_error(ps->ctx, "invalid side-set modifier");
            return false;
        }
    }
    /* Optional side-set reserves the high bit for enable. */
    if (bits > (opt ? 4U : 5U)) {
        pa_set_error(ps->ctx, "side-set count out of range (0..5)");
        return false;
    }
    ps->ctx->has_side_set = true;
    out->sideset_bits = (uint8_t)(bits + (opt ? 1U : 0U));
    out->sideset_opt = opt;
    out->sideset_pindirs = pindirs;
    return true;
}

/* Parse pioasm integer or decimal syntax independently of the host locale. */
static bool parse_clock_div(const char *s, double *out)
{
    uint32_t integer;
    double value;
    if (pa_uint_literal(s, &integer)) {
        value = integer;
    } else {
        size_t whole = strspn(s, "0123456789");
        if (s[whole] != '.') {
            return false;
        }
        const char *fraction = s + whole + 1;
        size_t places = strspn(fraction, "0123456789");
        if (places == 0U || fraction[places] != '\0') {
            return false;
        }
        /* Round directly to float like pioasm. Writing 2.502 as 2502e-3
         * avoids the host's decimal separator without changing its locale. */
        char literal[MAX_LINE + sizeof("e-255")];
        (void)snprintf(literal, sizeof literal, "%.*s%se-%zu", (int)whole, s, fraction, places);
        value = (double)strtof(literal, NULL);
    }
    if (pa_clock_div_fixed(value) == 0U) {
        return false;
    }
    *out = value;
    return true;
}

static bool parse_version(asm_ctx_t *ctx, char *const tok[], uint8_t nt)
{
    uint32_t value = 0;
    if (nt != 2U) {
        pa_set_error(ctx, "missing or invalid .pio_version");
        return false;
    }
    if (pa_ieq(tok[1], "rp2350")) {
        value = 1;
    } else if (!pa_ieq(tok[1], "rp2040") && !pa_uint_literal(tok[1], &value)) {
        pa_set_error(ctx, "expected a PIO version number or chip name");
        return false;
    }
    if (value > PIO_SIM_PIO_VERSION) {
        pa_set_error(ctx, "program .pio_version exceeds the build target");
        return false;
    }
    ctx->out->pio_version = (int)value;
    return true;
}

/* `.in/.out <count> [left|right] [auto|manual] [threshold]`. */
static bool parse_shift(pa_parse_state_t *ps, char *tok[], uint8_t nt, bool is_in)
{
    uint32_t count = 0;
    if ((nt < 2U) || !pa_resolve_value(ps->ctx, tok[1], &count)) {
        return false;
    }
    if (count > 32U) {
        return false; /* pin count exceeds the 32-pin SM window */
    }
    if (is_in) {
        /* PIO v0 has a fixed 32-pin input window. Only .out allows zero. */
        if (count == 0U || (pa_version(ps->ctx) == 0 && count != 32U)) {
            return false;
        }
        ps->in_line = ps->ctx->line_no;
    }
    pio_shift_dir_t dir = PIO_SHIFT_RIGHT; /* pioasm default */
    bool autoshift = false;
    uint32_t threshold = 32;
    uint8_t i = 2;
    if (i < nt && (pa_ieq(tok[i], "left") || pa_ieq(tok[i], "right"))) {
        dir = pa_ieq(tok[i++], "left") ? PIO_SHIFT_LEFT : PIO_SHIFT_RIGHT;
    }
    if (i < nt && (pa_ieq(tok[i], "auto") || pa_ieq(tok[i], "manual"))) {
        autoshift = pa_ieq(tok[i++], "auto");
    }
    if (i < nt && (i + 1U != nt || !pa_resolve_value(ps->ctx, tok[i], &threshold) ||
                   threshold == 0 || threshold > 32U)) {
        return false;
    }
    pio_program_t *out = ps->ctx->out;
    pio_asm_pin_config_t *config = is_in ? &out->in_cfg : &out->out_cfg;
    *config = (pio_asm_pin_config_t){
        .set = true,
        .count = (uint8_t)count,
        .dir = dir,
        .autoshift = autoshift,
        .threshold = (uint8_t)threshold,
    };
    return true;
}

/* `.mov_status <txfifo < N | rxfifo < N | irq [next|prev] set N>`. The number is
 * the last token; `<`/`set`/`next`/`prev` tokens are positional markers. */
static bool parse_mov_status(pa_parse_state_t *ps, char *tok[], uint8_t nt)
{
    pio_program_t *out = ps->ctx->out;
    if (nt < 4U) {
        return false;
    }
    uint32_t n;
    if (!pa_resolve_value(ps->ctx, tok[nt - 1U], &n)) {
        return false;
    }
    if (nt == 4U && pa_ieq(tok[2], "<") && n <= 31U) {
        if (pa_ieq(tok[1], "txfifo")) {
            out->mov_status_sel = PIO_STATUS_TX_LEVEL;
        } else if (pa_ieq(tok[1], "rxfifo")) {
            out->mov_status_sel = PIO_STATUS_RX_LEVEL;
        } else {
            return false;
        }
#if PIO_SIM_HAS_IRQ_STATUS
    } else if (pa_ieq(tok[1], "irq") && n <= 7U && pa_ieq(tok[nt - 2U], "set") &&
               pa_require_prog_version(ps->ctx, 1, ".mov_status irq")) {
        if (nt == 4U) {
            out->mov_status_sel = PIO_STATUS_IRQ_SET;
        } else if (nt == 5U && pa_ieq(tok[2], "next")) {
            out->mov_status_sel = PIO_STATUS_IRQ_SET_NEXT;
        } else if (nt == 5U && pa_ieq(tok[2], "prev")) {
            out->mov_status_sel = PIO_STATUS_IRQ_SET_PREV;
        } else {
            return false;
        }
#endif
    } else {
        return false;
    }
    out->mov_status_n = (uint8_t)n;
    out->has_mov_status = true;
    return true;
}

static line_result_t declare_define(pa_parse_state_t *ps, char *tok[], uint8_t nt)
{
    asm_ctx_t *ctx = ps->ctx;
    uint8_t i = 1;
    bool is_public = false;
    if (nt > 1U && (pa_ieq(tok[1], "public") || pa_ieq(tok[1], "*"))) {
        is_public = true;
        i++;
    } else if (nt > 1U && tok[1][0] == '*') {
        is_public = true;
        tok[1]++;
    }
    if (nt < i + 2U) {
        pa_set_error(ctx, "bad .define");
        return LINE_ERROR;
    }
    const char *name = tok[i];
    if (strlen(name) >= sizeof(ctx->defines[0].name)) {
        pa_set_error(ctx, "define name too long");
        return LINE_ERROR;
    }
    if (!pa_identifier(name)) {
        pa_set_error(ctx, "invalid or reserved definition name");
        return LINE_ERROR;
    }
    if (pa_find_define(ctx, name) != NULL) {
        pa_set_error(ctx, "duplicate define");
        return LINE_ERROR;
    }
    if (pa_find_label(ctx, name) >= 0) {
        pa_set_error(ctx, "symbol already defined as a label");
        return LINE_ERROR;
    }
    if (ctx->define_count >= PIO_ASM_MAX_DEFINES) {
        pa_set_error(ctx, "too many .define symbols");
        return LINE_ERROR;
    }
    define_t *d = &ctx->defines[ctx->define_count];
    if (!pa_join_tokens(tok, (uint8_t)(i + 1U), nt, d->expr, sizeof(d->expr)) ||
        !pa_parse_expression(ctx, d->expr, NULL)) {
        pa_set_error(ctx, "bad .define");
        return LINE_ERROR;
    }
    (void)snprintf(d->name, sizeof(d->name), "%s", name);
    d->line = ctx->line_no;
    d->is_public = is_public;
    d->global = !ps->seen_any_program;
    ctx->define_count++;
    return LINE_OK;
}

static line_result_t select_program(pa_parse_state_t *ps, char *tok[], uint8_t nt)
{
    if (ps->in_program) {
        return LINE_DONE;
    }
    pio_program_t *out = ps->ctx->out;
    if (nt != 2U || strlen(tok[1]) >= sizeof(out->name) || !pa_identifier(tok[1])) {
        pa_set_error(ps->ctx, "invalid or missing program name");
        return LINE_ERROR;
    }
    ps->seen_any_program = true;
    ps->in_program = ps->name == NULL || strcmp(tok[1], ps->name) == 0;
    if (ps->in_program && ps->pass == PA_CONFIG) {
        (void)snprintf(out->name, sizeof(out->name), "%s", tok[1]);
    }
    return LINE_OK;
}

static line_result_t handle_word(pa_parse_state_t *ps, char *tok[], uint8_t nt)
{
    uint32_t word = 0;
    if (ps->pass == PA_EMIT) {
        if (nt != 2U || !pa_resolve_value(ps->ctx, tok[1], &word)) {
            pa_set_error(ps->ctx, "bad .word");
            return LINE_ERROR;
        }
        if (word > UINT16_MAX) {
            pa_set_error(ps->ctx, ".word out of range (16-bit)");
            return LINE_ERROR;
        }
    }
    return pa_add_instruction(ps, (uint16_t)word);
}

static bool parse_wrap(pa_parse_state_t *ps, char *tok[], uint8_t nt)
{
    pio_program_t *out = ps->ctx->out;
    if (nt != 1U) {
        pa_set_error(ps->ctx, "wrap directive takes no operands");
        return false;
    }
    if (pa_ieq(tok[0], ".wrap_target")) {
        if (ps->wrap_target_line != 0) {
            pa_set_error(ps->ctx, "duplicate .wrap_target");
            return false;
        }
        ps->wrap_target_line = ps->ctx->line_no;
        out->wrap_bottom = ps->idx;
        return true;
    }
    if (ps->idx == 0U) {
        pa_set_error(ps->ctx, ".wrap cannot be placed before the first instruction");
        return false;
    }
    if (ps->seen_wrap) {
        pa_set_error(ps->ctx, ".wrap was already specified");
        return false;
    }
    ps->seen_wrap = true;
    out->wrap_top = (uint8_t)(ps->idx - 1U);
    return true;
}

static bool parse_origin(asm_ctx_t *ctx, char *tok[], uint8_t nt)
{
    uint32_t address;
    if (nt != 2U || !pa_resolve_value(ctx, tok[1], &address)) {
        pa_set_error(ctx, "bad .origin");
        return false;
    }
    if (address >= PIO_SIM_INSN_COUNT) {
        pa_set_error(ctx, ".origin out of range (0..31)");
        return false;
    }
    ctx->out->has_origin = true;
    ctx->out->origin = (uint8_t)address;
    return true;
}

static bool parse_set_count(asm_ctx_t *ctx, char *tok[], uint8_t nt)
{
    uint32_t count;
    if (nt != 2U || !pa_resolve_value(ctx, tok[1], &count)) {
        pa_set_error(ctx, "bad .set");
        return false;
    }
    if (count > 5U) {
        pa_set_error(ctx, ".set pin count out of range (0..5)");
        return false;
    }
    ctx->out->set_cfg.set = true;
    ctx->out->set_cfg.count = (uint8_t)count;
    return true;
}

static bool parse_fifo(asm_ctx_t *ctx, char *tok[], uint8_t nt)
{
    static const char *const names[] = {
        [PIO_FIFO_JOIN_NONE] = "txrx",
        [PIO_FIFO_JOIN_TX] = "tx",
        [PIO_FIFO_JOIN_RX] = "rx",
#if PIO_SIM_HAS_RXFIFO_MOV
        [PIO_FIFO_JOIN_RX_PUT] = "txput",
        [PIO_FIFO_JOIN_RX_GET] = "txget",
        [PIO_FIFO_JOIN_RX_PUTGET] = "putget",
#endif
    };
    int mode = nt == 2U ? pa_find_keyword(tok[1], names, sizeof(names) / sizeof(names[0])) : -1;
    if (mode < 0) {
        pa_set_error(ctx, "bad .fifo");
        return false;
    }
    pio_fifo_join_t join = (pio_fifo_join_t)mode;
#if PIO_SIM_HAS_RXFIFO_MOV
    if (pio_fifo_is_indexed(join) && !pa_require_prog_version(ctx, 1, ".fifo putget/txput/txget")) {
        return false;
    }
#endif
    ctx->out->fifo_join = join;
    ctx->out->has_fifo_join = true;
    return true;
}

/* Of the configuration directives, only wrap markers and .clock_div may follow instructions. */
static bool parse_config(pa_parse_state_t *ps, char *tok[], uint8_t nt)
{
    asm_ctx_t *ctx = ps->ctx;
    const char *directive = tok[0];
    if (pa_ieq(directive, ".wrap") || pa_ieq(directive, ".wrap_target")) {
        return parse_wrap(ps, tok, nt);
    }
    if (pa_ieq(directive, ".clock_div")) {
        if (nt != 2U || !parse_clock_div(tok[1], &ctx->out->clock_div)) {
            pa_set_error(ctx, "bad .clock_div");
            return false;
        }
        ctx->out->has_clock_div = true;
        return true;
    }
    if (ps->idx != 0U) {
        pa_set_error(ctx, "configuration directive must precede instructions");
        return false;
    }
    if (pa_ieq(directive, ".side_set")) {
        return parse_side_set(ps, tok, nt);
    }
    if (pa_ieq(directive, ".origin")) {
        return parse_origin(ctx, tok, nt);
    }
    if (pa_ieq(directive, ".fifo")) {
        return parse_fifo(ctx, tok, nt);
    }
    if (pa_ieq(directive, ".set")) {
        return parse_set_count(ctx, tok, nt);
    }
    if (pa_ieq(directive, ".mov_status")) {
        if (!parse_mov_status(ps, tok, nt)) {
            pa_set_error(ctx, "bad .mov_status");
            return false;
        }
        return true;
    }
    bool input = pa_ieq(directive, ".in");
    if (input || pa_ieq(directive, ".out")) {
        if (!parse_shift(ps, tok, nt, input)) {
            pa_set_error(ctx, input ? "bad .in" : "bad .out");
            return false;
        }
        return true;
    }
    pa_set_error(ctx, "unknown directive");
    return false;
}

line_result_t pa_handle_directive(pa_parse_state_t *ps, const char *line)
{
    pa_tokens_t tokens;
    if (!pa_tokenize(ps->ctx, line, &tokens)) {
        return LINE_ERROR;
    }
    if (tokens.comma_at != 0U) {
        pa_set_error(ps->ctx, "unexpected comma in directive");
        return LINE_ERROR;
    }
    char **tok = tokens.items;
    uint8_t nt = tokens.count;
    if (pa_ieq(tok[0], ".program")) {
        return select_program(ps, tok, nt);
    }
    if (ps->seen_any_program && !ps->in_program) {
        return LINE_OK;
    }
    /* File-level version and definitions are inherited by the selected program. */
    if (pa_ieq(tok[0], ".pio_version")) {
        if (ps->idx != 0U) {
            pa_set_error(ps->ctx, ".pio_version must precede instructions");
            return LINE_ERROR;
        }
        if (ps->pass == PA_SCAN && !parse_version(ps->ctx, tok, nt)) {
            return LINE_ERROR;
        }
        return LINE_OK;
    }
    if (pa_ieq(tok[0], ".define")) {
        return ps->pass == PA_SCAN ? declare_define(ps, tok, nt) : LINE_OK;
    }
    if (!ps->in_program) {
        pa_set_error(ps->ctx, "directive outside a program");
        return LINE_ERROR;
    }
    if (pa_ieq(tok[0], ".word")) {
        return handle_word(ps, tok, nt);
    }
    if (ps->pass != PA_CONFIG || pa_ieq(tok[0], ".lang_opt")) {
        return LINE_OK;
    }
    return parse_config(ps, tok, nt) ? LINE_OK : LINE_ERROR;
}

bool pa_finish_config(const pa_parse_state_t *ps)
{
    asm_ctx_t *ctx = ps->ctx;
    pio_program_t *out = ctx->out;
    /* Later .in and .fifo directives replace earlier settings. */
    if (!pio_fifo_shift_valid(out->fifo_join, out->in_cfg.autoshift)) {
        ctx->line_no = ps->in_line;
        pa_set_error(ctx, "autopush is incompatible with indexed RX FIFO mode");
        return false;
    }
    out->count = ps->idx;
    if (out->count == 0U) {
        pa_set_error(ctx, "no instructions found (check program name)");
        return false;
    }
    if (!ps->seen_wrap) {
        out->wrap_top = (uint8_t)(out->count - 1U);
    }
    if (out->wrap_bottom >= out->count) {
        ctx->line_no = ps->wrap_target_line;
        pa_set_error(ctx, ".wrap_target cannot be placed after the last instruction");
        return false;
    }
    return true;
}
