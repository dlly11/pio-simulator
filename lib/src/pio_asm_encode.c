/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"

#include "pio_operands.h"
#include "pio_sim_internal.h"

#include <string.h>

static int operand_field(const char *const names[8], const char *token)
{
    return pa_find_keyword(token, names, 8U);
}

static bool is_side(const char *s)
{
    return pa_ieq(s, "side") || pa_ieq(s, "sideset") || pa_ieq(s, "side_set");
}

static bool extract_side_delay(asm_ctx_t *ctx, char *tok[], uint8_t *n, uint32_t *side,
                               bool *has_side, uint32_t *delay)
{
    bool has_delay = false;
    while (*n > 1U) {
        char *last = tok[*n - 1U];
        const char *prev = tok[*n - 2U];
        if (last[0] == '[' && !pa_ieq(prev, "rxfifo")) {
            size_t len = strlen(last);
            if (has_delay || len < 3U || last[len - 1U] != ']') {
                pa_set_error(ctx, "invalid or duplicate delay");
                return false;
            }
            last[len - 1U] = '\0';
            if (!pa_parse_expression(ctx, last + 1, delay)) {
                pa_set_error(ctx, "bad delay value");
                return false;
            }
            has_delay = true;
            (*n)--;
        } else if (*n > 2U && is_side(prev)) {
            if (*has_side || !pa_resolve_value(ctx, last, side)) {
                pa_set_error(ctx, "invalid or duplicate side-set value");
                return false;
            }
            *has_side = true;
            *n = (uint8_t)(*n - 2U);
        } else {
            break;
        }
    }
    return true;
}

/* Combine the decoded delay/side-set into the [12:8] field. */
static bool pack_delay_sideset(asm_ctx_t *ctx, uint32_t delay, uint32_t side, bool has_side,
                               uint16_t *field)
{
    const pio_program_t *p = ctx->out;
    uint8_t total = p->sideset_bits;
    if (total > 5U || delay >= (1U << (5U - total))) {
        pa_set_error(ctx, "delay too large for side-set width");
        return false;
    }
    if (ctx->has_side_set && !p->sideset_opt && !has_side) {
        pa_set_error(ctx, "instruction missing required side-set");
        return false;
    }
    *field = pio_sim_encode_delay((uint8_t)delay);
    if (!has_side) {
        return true;
    }
    if (!ctx->has_side_set) {
        pa_set_error(ctx, "side-set used but .side_set not declared");
        return false;
    }
    uint8_t bits = (uint8_t)(total - (p->sideset_opt ? 1U : 0U));
    if (bits > 5U || side >= (1U << bits)) {
        pa_set_error(ctx, "side-set value out of range");
        return false;
    }
    if (p->sideset_opt) {
        /* pioasm accepts a zero-width optional field with only the enable bit. */
        *field |= bits == 0U ? 0x1000U : pio_sim_encode_sideset_opt(bits, (uint8_t)side);
    } else {
        *field |= pio_sim_encode_sideset(bits, (uint8_t)side);
    }
    return true;
}

/* ── Instruction assembly ──────────────────────────────────────────────────── */

/* An optional comma belongs just before the indicated operand. A zero
 * position means this instruction has no separator. */
static bool check_comma(asm_ctx_t *ctx, const pa_tokens_t *tokens, uint8_t before)
{
    if (tokens->comma_at != 0U && tokens->comma_at != before) {
        pa_set_error(ctx, "unexpected comma");
        return false;
    }
    return true;
}

/* Each mnemonic encoder fills *base with the opcode+operand word (no
 * delay/side-set field) and returns true, or sets an error and returns false. */

static bool enc_jmp(asm_ctx_t *ctx, const pa_tokens_t *tokens, uint16_t *base)
{
    char *const *tok = tokens->items;
    uint8_t n = tokens->count;
    if (n < 2U) {
        pa_set_error(ctx, "jmp needs a target");
        return false;
    }
    uint8_t cond = PIO_COND_ALWAYS;
    uint8_t target_from = 1U;
    const char *c = tok[1];
    if (n >= 3U && (pa_ieq(c, "!") || pa_ieq(c, "~"))) {
        target_from = 3U;
        if (pa_ieq(tok[2], "x")) {
            cond = PIO_COND_NOTX;
        } else if (pa_ieq(tok[2], "y")) {
            cond = PIO_COND_NOTY;
        } else if (pa_ieq(tok[2], "osre")) {
            cond = PIO_COND_NOTOSRE;
        } else {
            pa_set_error(ctx, "invalid jmp condition");
            return false;
        }
    } else if (n >= 3U && pa_ieq(tok[2], "--") && (pa_ieq(c, "x") || pa_ieq(c, "y"))) {
        cond = pa_ieq(c, "x") ? PIO_COND_XDEC : PIO_COND_YDEC;
        target_from = 3U;
    } else if (n >= 4U && pa_ieq(c, "x") && pa_ieq(tok[2], "!=") && pa_ieq(tok[3], "y")) {
        cond = PIO_COND_XNEY;
        target_from = 4U;
    } else if (pa_ieq(c, "pin")) {
        cond = PIO_COND_PIN;
        target_from = 2U;
    }
    if (!check_comma(ctx, tokens, target_from)) {
        return false;
    }
    uint32_t addr;
    if (!pa_resolve_uint_join(ctx, tok, target_from, n, &addr)) {
        pa_set_error(ctx, "unknown jmp target/label");
        return false;
    }
    if (addr >= ctx->out->count) {
        pa_set_error(ctx, "jmp target outside this program");
        return false;
    }
    *base = pio_sim_encode_jmp(cond, (uint8_t)addr);
    return true;
}

typedef struct {
    uint8_t field; /* IRQ flag plus addressing mode. */
    bool clear;
    bool wait;
} irq_operand_t;

/* WAIT IRQ and IRQ share their addressing modes. Only IRQ accepts an
 * action between the optional neighbour and the flag number. */
static bool parse_irq(asm_ctx_t *ctx, const pa_tokens_t *tokens, uint8_t i, bool allow_action,
                      irq_operand_t *irq)
{
    char *const *tok = tokens->items;
    uint8_t n = tokens->count;
    uint8_t mode = 0;
#if PIO_SIM_HAS_IRQ_PREVNEXT
    if (i < n && (pa_ieq(tok[i], "prev") || pa_ieq(tok[i], "next"))) {
        if (!pa_require_prog_version(ctx, 1, "irq prev/next")) {
            return false;
        }
        mode = pa_ieq(tok[i++], "prev") ? PIO_IRQ_PREV : PIO_IRQ_NEXT;
    }
#endif
    if (!check_comma(ctx, tokens, allow_action ? 0U : i)) {
        return false;
    }
    if (allow_action && i < n) {
        irq->clear = pa_ieq(tok[i], "clear");
        irq->wait = pa_ieq(tok[i], "wait");
        if (irq->clear || irq->wait || pa_ieq(tok[i], "set") || pa_ieq(tok[i], "nowait")) {
            i++;
        }
    }
    if (i < n && pa_ieq(tok[n - 1U], "rel")) {
        if (mode != 0U) {
            pa_set_error(ctx, "irq rel cannot combine with prev/next");
            return false;
        }
        mode = PIO_IRQ_REL;
        n--;
    }
    uint32_t index;
    if (i + 1U != n || !pa_resolve_value(ctx, tok[i], &index) || index >= PIO_SIM_NUM_IRQ) {
        pa_set_error(ctx, "bad irq index (0..7)");
        return false;
    }
    irq->field = (uint8_t)(mode | index);
    return true;
}

static int wait_source(const char *name)
{
    static const char *const names[] = {
        [PIO_WAIT_GPIO] = "gpio",
        [PIO_WAIT_PIN] = "pin",
        [PIO_WAIT_IRQ] = "irq",
#if PIO_SIM_HAS_WAIT_JMPPIN
        [PIO_WAIT_JMPPIN] = "jmppin",
#endif
    };
    return pa_find_keyword(name, names, sizeof(names) / sizeof(names[0]));
}

static bool record_gpio(asm_ctx_t *ctx, uint32_t index)
{
    unsigned limit = pa_version(ctx) == 0 ? PIO_SIM_PIN_WINDOW : PIO_SIM_NUM_PINS;
    if (index >= limit) {
        pa_set_error(ctx, "absolute GPIO outside target range");
        return false;
    }
    /* Only the low five bits fit in the instruction. Track the 16-pin
     * ranges separately so the loader can select a compatible window. */
    ctx->out->used_gpio_ranges |= (uint8_t)(1U << (index / 16U));
    if ((ctx->out->used_gpio_ranges & 5U) == 5U) {
        pa_set_error(ctx, "WAIT GPIO references require different GPIO windows");
        return false;
    }
    return true;
}

static bool enc_wait(asm_ctx_t *ctx, const pa_tokens_t *tokens, uint16_t *base)
{
    char *const *tok = tokens->items;
    uint8_t n = tokens->count;
    if (n < 2U) {
        pa_set_error(ctx, "wait needs a source");
        return false;
    }
    /* Polarity defaults to 1 when the source follows WAIT directly. */
    uint32_t pol = 1;
    uint8_t i = 2U;
    int source = wait_source(tok[1]);
    if (source < 0) {
        if (!pa_resolve_value(ctx, tok[1], &pol) || pol > 1U) {
            pa_set_error(ctx, "bad wait polarity (0..1)");
            return false;
        }
        source = i < n ? wait_source(tok[i]) : -1;
        if (source < 0) {
            pa_set_error(ctx, "bad wait source");
            return false;
        }
        i++;
    }
    if (source == PIO_WAIT_IRQ) {
        irq_operand_t irq = {0};
        if (!parse_irq(ctx, tokens, i, false, &irq)) {
            return false;
        }
        *base = pio_sim_encode_wait((uint8_t)pol, PIO_WAIT_IRQ, irq.field);
        return true;
    }
    uint32_t index = 0;
#if PIO_SIM_HAS_WAIT_JMPPIN
    if (source == PIO_WAIT_JMPPIN) {
        if (!check_comma(ctx, tokens, 0) || !pa_require_prog_version(ctx, 1, "wait jmppin")) {
            return false;
        }
        if (i < n && (i + 2U != n || !pa_ieq(tok[i], "+") ||
                      !pa_resolve_value(ctx, tok[i + 1U], &index) || index > 3U)) {
            pa_set_error(ctx, "bad jmppin offset (0..3)");
            return false;
        }
        *base = pio_sim_encode_wait_jmppin((uint8_t)pol, (uint8_t)index);
        return true;
    }
#endif
    if (!check_comma(ctx, tokens, i) || i + 1U != n || !pa_resolve_value(ctx, tok[i], &index)) {
        pa_set_error(ctx, "bad wait index");
        return false;
    }
    if (source == PIO_WAIT_GPIO) {
        if (!record_gpio(ctx, index)) {
            return false;
        }
    } else if (index >= PIO_SIM_PIN_WINDOW) {
        pa_set_error(ctx, "wait pin index out of range (0..31)");
        return false;
    }
    *base = pio_sim_encode_wait((uint8_t)pol, (uint8_t)source, (uint8_t)index);
    return true;
}

static bool enc_shift(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base, bool input)
{
    /* Like pioasm, accept IN STATUS using the MOV source encoding. */
    int field = n == 3U ? operand_field(input ? pio_sources : pio_out_destinations, tok[1]) : -1;
    uint32_t count;
    if (field < 0 || !pa_resolve_value(ctx, tok[2], &count)) {
        pa_set_error(ctx, input ? "bad in operands" : "bad out operands");
        return false;
    }
    if (count == 0U || count > 32U) {
        pa_set_error(ctx,
                     input ? "in count out of range (1..32)" : "out count out of range (1..32)");
        return false;
    }
    *base = input ? pio_sim_encode_in((uint8_t)field, (uint8_t)count)
                  : pio_sim_encode_out((uint8_t)field, (uint8_t)count);
    return true;
}

static bool enc_fifo(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base, bool push)
{
    pio_fifo_join_t join = ctx->out->fifo_join;
    if (push && join != PIO_FIFO_JOIN_NONE && join != PIO_FIFO_JOIN_RX) {
        pa_set_error(ctx, "push requires .fifo txrx or rx");
        return false;
    }
    bool conditional = n > 1U && pa_ieq(tok[1], push ? "iffull" : "ifempty");
    uint8_t i = conditional ? 2U : 1U;
    bool block = true;
    if (i < n) {
        if (i + 1U != n || (!pa_ieq(tok[i], "block") && !pa_ieq(tok[i], "noblock"))) {
            pa_set_error(ctx, "bad push/pull qualifier");
            return false;
        }
        block = pa_ieq(tok[i], "block");
    }
    *base =
        push ? pio_sim_encode_push(conditional, block) : pio_sim_encode_pull(conditional, block);
    return true;
}

#if PIO_SIM_HAS_RXFIFO_MOV
static bool enc_rxfifo(asm_ctx_t *ctx, char *tok[], uint16_t *base)
{
    bool put = pa_ieq(tok[1], "rxfifo") && pa_ieq(tok[3], "isr");
    bool get = pa_ieq(tok[1], "osr") && pa_ieq(tok[2], "rxfifo");
    char *index = tok[put ? 2 : 3];
    size_t len = strlen(index);
    if ((!put && !get) || len < 3U || index[0] != '[' || index[len - 1U] != ']') {
        pa_set_error(ctx, "invalid indexed FIFO move");
        return false;
    }
    if (!pa_require_prog_version(ctx, 1, "mov rxfifo[]")) {
        return false;
    }
    if (!pio_fifo_allows_indexed_mov(ctx->out->fifo_join, get)) {
        pa_set_error(ctx, "FIFO mode incompatible with indexed move");
        return false;
    }
    index[len - 1U] = '\0';
    index++;
    index += strspn(index, " ");
    len = strlen(index);
    while (len != 0U && index[len - 1U] == ' ') {
        index[--len] = '\0';
    }
    if (pa_ieq(index, "y")) {
        *base = put ? pio_sim_encode_mov_to_rxfifo_y() : pio_sim_encode_mov_from_rxfifo_y();
        return true;
    }
    uint32_t idx;
    if (!pa_resolve_value(ctx, index, &idx) || idx > 3U) {
        pa_set_error(ctx, "rxfifo index out of range (0..3)");
        return false;
    }
    *base = put ? pio_sim_encode_mov_to_rxfifo((uint8_t)idx)
                : pio_sim_encode_mov_from_rxfifo((uint8_t)idx);
    return true;
}
#endif

static bool enc_mov(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    if (n < 3U || n > 4U) {
        pa_set_error(ctx, "mov needs <dest>, <src>");
        return false;
    }
#if PIO_SIM_HAS_RXFIFO_MOV
    if (n == 4U && (pa_ieq(tok[1], "rxfifo") || pa_ieq(tok[2], "rxfifo"))) {
        return enc_rxfifo(ctx, tok, base);
    }
#endif
    int dest = operand_field(pio_mov_destinations, tok[1]);
#if PIO_SIM_HAS_MOV_PINDIRS
    if (dest == (int)PIO_MOV_DST_PINDIRS && !pa_require_prog_version(ctx, 1, "mov pindirs")) {
        return false;
    }
#endif
    uint8_t op = PIO_MOV_NONE;
    if (n == 4U) {
        if (pa_ieq(tok[2], "::")) {
            op = PIO_MOV_REVERSE;
        } else if (pa_ieq(tok[2], "!") || pa_ieq(tok[2], "~")) {
            op = PIO_MOV_INVERT;
        } else {
            pa_set_error(ctx, "unknown mov operator");
            return false;
        }
    }
    int src = operand_field(pio_sources, tok[n - 1U]);
    if (dest < 0 || src < 0) {
        pa_set_error(ctx, "bad mov operands");
        return false;
    }
    *base = pio_sim_encode_mov((uint8_t)dest, op, (uint8_t)src);
    return true;
}

static bool enc_irq(asm_ctx_t *ctx, const pa_tokens_t *tokens, uint16_t *base)
{
    irq_operand_t irq = {0};
    if (!parse_irq(ctx, tokens, 1, true, &irq)) {
        return false;
    }
    *base = pio_sim_encode_irq(irq.clear, irq.wait, irq.field);
    return true;
}

static bool enc_set(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    if (n < 3U) {
        pa_set_error(ctx, "set needs <dest>, <value>");
        return false;
    }
    int dest = operand_field(pio_set_destinations, tok[1]);
    uint32_t val;
    if ((dest < 0) || n != 3U || !pa_resolve_value(ctx, tok[2], &val)) {
        pa_set_error(ctx, "bad set operands");
        return false;
    }
    if (val > 31U) {
        pa_set_error(ctx, "set value out of range (0..31)");
        return false;
    }
    *base = pio_sim_encode_set((uint8_t)dest, (uint8_t)(val & 0x1FU));
    return true;
}

static bool encode_mnemonic(asm_ctx_t *ctx, pa_tokens_t *tokens, uint16_t *base)
{
    char **tok = tokens->items;
    uint8_t n = tokens->count;
    const char *m = tok[0];
    if (pa_ieq(m, "jmp")) {
        return enc_jmp(ctx, tokens, base);
    }
    if (pa_ieq(m, "wait")) {
        return enc_wait(ctx, tokens, base);
    }
    if (pa_ieq(m, "irq")) {
        return enc_irq(ctx, tokens, base);
    }
    if (pa_ieq(m, "in")) {
        return check_comma(ctx, tokens, 2) && enc_shift(ctx, tok, n, base, true);
    }
    if (pa_ieq(m, "out")) {
        return check_comma(ctx, tokens, 2) && enc_shift(ctx, tok, n, base, false);
    }
    if (pa_ieq(m, "set")) {
        return check_comma(ctx, tokens, 2) && enc_set(ctx, tok, n, base);
    }
    if (pa_ieq(m, "mov")) {
        uint8_t source = n > 1U && pa_ieq(tok[1], "rxfifo") ? 3U : 2U;
        return check_comma(ctx, tokens, source) && enc_mov(ctx, tok, n, base);
    }
    if (!check_comma(ctx, tokens, 0)) {
        return false;
    }
    if (pa_ieq(m, "push")) {
        return enc_fifo(ctx, tok, n, base, true);
    }
    if (pa_ieq(m, "pull")) {
        return enc_fifo(ctx, tok, n, base, false);
    }
    if (pa_ieq(m, "nop")) {
        if (n != 1U) {
            pa_set_error(ctx, "nop takes no operands");
            return false;
        }
        *base = pio_sim_encode_nop();
        return true;
    }
    pa_set_error(ctx, "unknown mnemonic");
    return false;
}

bool pa_assemble_insn(asm_ctx_t *ctx, pa_tokens_t *tokens, uint16_t *out)
{
    uint32_t delay = 0;
    uint32_t side = 0;
    bool has_side = false;
    if (!extract_side_delay(ctx, tokens->items, &tokens->count, &side, &has_side, &delay)) {
        return false;
    }
    uint16_t base = 0;
    if (!encode_mnemonic(ctx, tokens, &base)) {
        return false;
    }
    uint16_t ds = 0;
    if (!pack_delay_sideset(ctx, delay, side, has_side, &ds)) {
        return false;
    }
    *out = (uint16_t)(base | ds);
    return true;
}
