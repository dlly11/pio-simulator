/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"

#include <stdio.h>
#include <string.h>

/* IN/MOV source name → field; returns -1 on unknown. */
static int src_field(const char *s)
{
    if (pa_ieq(s, "pins")) {
        return PIO_SRC_PINS;
    }
    if (pa_ieq(s, "x")) {
        return PIO_SRC_X;
    }
    if (pa_ieq(s, "y")) {
        return PIO_SRC_Y;
    }
    if (pa_ieq(s, "null")) {
        return PIO_SRC_NULL;
    }
    if (pa_ieq(s, "status")) {
        return PIO_SRC_STATUS;
    }
    if (pa_ieq(s, "isr")) {
        return PIO_SRC_ISR;
    }
    if (pa_ieq(s, "osr")) {
        return PIO_SRC_OSR;
    }
    return -1;
}

/* OUT destination name → field. */
static int out_dest_field(const char *s)
{
    if (pa_ieq(s, "pins")) {
        return (int)PIO_OUT_DST_PINS;
    }
    if (pa_ieq(s, "x")) {
        return (int)PIO_OUT_DST_X;
    }
    if (pa_ieq(s, "y")) {
        return (int)PIO_OUT_DST_Y;
    }
    if (pa_ieq(s, "null")) {
        return (int)PIO_OUT_DST_NULL;
    }
    if (pa_ieq(s, "pindirs")) {
        return (int)PIO_OUT_DST_PINDIRS;
    }
    if (pa_ieq(s, "pc")) {
        return (int)PIO_OUT_DST_PC;
    }
    if (pa_ieq(s, "isr")) {
        return (int)PIO_OUT_DST_ISR;
    }
    if (pa_ieq(s, "exec")) {
        return (int)PIO_OUT_DST_EXEC;
    }
    return -1;
}

/* MOV destination name → field. (MOV's table differs from OUT/SET: pindirs=3.) */
static int mov_dest_field(const char *s)
{
    if (pa_ieq(s, "pins")) {
        return (int)PIO_MOV_DST_PINS;
    }
    if (pa_ieq(s, "x")) {
        return (int)PIO_MOV_DST_X;
    }
    if (pa_ieq(s, "y")) {
        return (int)PIO_MOV_DST_Y;
    }
#if PIO_SIM_HAS_MOV_PINDIRS
    if (pa_ieq(s, "pindirs")) {
        return (int)PIO_MOV_DST_PINDIRS;
    }
#endif
    if (pa_ieq(s, "exec")) {
        return (int)PIO_MOV_DST_EXEC;
    }
    if (pa_ieq(s, "pc")) {
        return (int)PIO_MOV_DST_PC;
    }
    if (pa_ieq(s, "isr")) {
        return (int)PIO_MOV_DST_ISR;
    }
    if (pa_ieq(s, "osr")) {
        return (int)PIO_MOV_DST_OSR;
    }
    return -1;
}

/* SET destination name → field (same numbering as OUT for the valid subset). */
static int set_dest_field(const char *s)
{
    if (pa_ieq(s, "pins")) {
        return (int)PIO_DST_PINS;
    }
    if (pa_ieq(s, "x")) {
        return (int)PIO_DST_X;
    }
    if (pa_ieq(s, "y")) {
        return (int)PIO_DST_Y;
    }
    if (pa_ieq(s, "pindirs")) {
        return (int)PIO_DST_PINDIRS;
    }
    return -1;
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
            if (!pa_resolve_uint(ctx, last + 1, delay)) {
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

/* Each mnemonic encoder fills *base with the opcode+operand word (no
 * delay/side-set field) and returns true, or sets an error and returns false. */

static bool enc_jmp(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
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

static bool is_wait_source(const char *t)
{
    if (pa_ieq(t, "gpio") || pa_ieq(t, "pin") || pa_ieq(t, "irq")) {
        return true;
    }
#if PIO_SIM_HAS_WAIT_JMPPIN
    if (pa_ieq(t, "jmppin")) {
        return true;
    }
#endif
    return false;
}

static bool enc_wait(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    if (n < 2U) {
        pa_set_error(ctx, "wait needs <src> <index>");
        return false;
    }
    /* Polarity is optional (pioasm defaults it to 1): `wait <pol> <src> …` or
     * `wait <src> …`. */
    uint32_t pol = 1;
    uint8_t si; /* token index of the source keyword */
    if (is_wait_source(tok[1])) {
        si = 1U;
    } else {
        if (!pa_resolve_value(ctx, tok[1], &pol)) {
            pa_set_error(ctx, "bad wait polarity");
            return false;
        }
        if (pol > 1U) {
            pa_set_error(ctx, "wait polarity out of range (0..1)");
            return false;
        }
        si = 2U;
    }
    if (si >= n) {
        pa_set_error(ctx, "wait needs a source");
        return false;
    }
    const char *srctok = tok[si];
    uint8_t source;
    if (pa_ieq(srctok, "gpio")) {
        source = PIO_WAIT_GPIO;
    } else if (pa_ieq(srctok, "pin")) {
        source = PIO_WAIT_PIN;
    } else if (pa_ieq(srctok, "irq")) {
        source = PIO_WAIT_IRQ;
#if PIO_SIM_HAS_WAIT_JMPPIN
    } else if (pa_ieq(srctok, "jmppin")) {
        source = PIO_WAIT_JMPPIN;
#endif
    } else {
        pa_set_error(ctx, "bad wait source");
        return false;
    }

#if PIO_SIM_HAS_WAIT_JMPPIN
    if (source == PIO_WAIT_JMPPIN) {
        /* `jmppin` (index 0) or `jmppin + <expr>`. */
        uint32_t idx = 0;
        if (n > (uint8_t)(si + 1U)) {
            uint8_t from = (uint8_t)(si + 1U);
            if (!pa_ieq(tok[from], "+") || n != from + 2U ||
                !pa_resolve_value(ctx, tok[from + 1U], &idx)) {
                pa_set_error(ctx, "bad jmppin index");
                return false;
            }
        }
        if (!pa_require_prog_version(ctx, 1, "wait jmppin")) {
            return false;
        }
        if (idx > 3U) {
            pa_set_error(ctx, "jmppin index out of range (0..3)");
            return false;
        }
        *base = pio_sim_encode_wait_jmppin((uint8_t)pol, (uint8_t)idx);
        return true;
    }
#endif

    /* For irq: optional `prev`/`next` precede the index; optional `rel` trails. */
    uint8_t idx_from = (uint8_t)(si + 1U);
    uint8_t idx_to = n;
    bool rel = false;
    bool prev = false;
    bool next = false;
    if (source == PIO_WAIT_IRQ) {
#if PIO_SIM_HAS_IRQ_PREVNEXT
        if ((idx_from < n) && pa_ieq(tok[idx_from], "prev")) {
            prev = true;
            idx_from++;
        } else if ((idx_from < n) && pa_ieq(tok[idx_from], "next")) {
            next = true;
            idx_from++;
        } else {
            /* absolute or rel */
        }
#endif
        if ((n > idx_from) && pa_ieq(tok[n - 1U], "rel")) {
            rel = true;
            idx_to = (uint8_t)(n - 1U);
        }
    }
    if (idx_from >= idx_to) {
        pa_set_error(ctx, "wait needs an index");
        return false;
    }
    uint32_t idx;
    if (idx_from + 1U != idx_to || !pa_resolve_value(ctx, tok[idx_from], &idx)) {
        pa_set_error(ctx, "bad wait index");
        return false;
    }
    /* An IRQ index is 3-bit (0..7): mode bits [4:3] select rel/prev/next and a
     * larger value would corrupt them. GPIO/PIN indices are 5-bit pin numbers. */
    if (source == PIO_WAIT_IRQ) {
        if (idx > 7U) {
            pa_set_error(ctx, "wait irq index out of range (0..7)");
            return false;
        }
    } else if (idx > 31U) {
        pa_set_error(ctx, "wait index out of range (0..31)");
        return false;
    }
    if (rel && (prev || next)) {
        pa_set_error(ctx, "wait irq rel cannot combine with prev/next");
        return false;
    }
    if (rel) {
        *base = pio_sim_encode_wait_irq_rel((uint8_t)pol, (uint8_t)idx);
        return true;
    }
    uint8_t field = (uint8_t)(idx & 0x1FU);
#if PIO_SIM_HAS_IRQ_PREVNEXT
    if ((prev || next) && !pa_require_prog_version(ctx, 1, "wait irq prev/next")) {
        return false;
    }
    if (prev) {
        field = (uint8_t)((idx & 0x7U) | PIO_IRQ_PREV);
    } else if (next) {
        field = (uint8_t)((idx & 0x7U) | PIO_IRQ_NEXT);
    } else {
        /* absolute index */
    }
#else
    (void)prev;
    (void)next;
#endif
    *base = pio_sim_encode_wait((uint8_t)pol, source, field);
    return true;
}

static bool enc_in(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    if (n < 3U) {
        pa_set_error(ctx, "in needs <src>, <count>");
        return false;
    }
    /* `in status, <n>` encodes source 101 (0x40a8). Hardware documents IN
     * source 101 as reserved (STATUS is nominally a MOV source), but real pioasm
     * accepts it, so for bit-exact parity we do too. src_field maps "status" to
     * PIO_SRC_STATUS and read_source() already reads it as an IN source. */
    int src = src_field(tok[1]);
    uint32_t cnt;
    if ((src < 0) || n != 3U || !pa_resolve_value(ctx, tok[2], &cnt)) {
        pa_set_error(ctx, "bad in operands");
        return false;
    }
    if ((cnt < 1U) || (cnt > 32U)) {
        pa_set_error(ctx, "in count out of range (1..32)");
        return false;
    }
    /* The 5-bit bit-count field encodes 32 as 0. */
    *base = pio_sim_encode_in((uint8_t)src, (uint8_t)(cnt & 0x1FU));
    return true;
}

static bool enc_out(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    if (n < 3U) {
        pa_set_error(ctx, "out needs <dest>, <count>");
        return false;
    }
    int dest = out_dest_field(tok[1]);
    uint32_t cnt;
    if ((dest < 0) || n != 3U || !pa_resolve_value(ctx, tok[2], &cnt)) {
        pa_set_error(ctx, "bad out operands");
        return false;
    }
    if ((cnt < 1U) || (cnt > 32U)) {
        pa_set_error(ctx, "out count out of range (1..32)");
        return false;
    }
    /* The 5-bit bit-count field encodes 32 as 0. */
    *base = pio_sim_encode_out((uint8_t)dest, (uint8_t)(cnt & 0x1FU));
    return true;
}

static bool enc_fifo(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base, bool push)
{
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
    if (ctx->out->fifo_join != PIO_FIFO_JOIN_RX_PUTGET &&
        ctx->out->fifo_join != (put ? PIO_FIFO_JOIN_RX_PUT : PIO_FIFO_JOIN_RX_GET)) {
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
    int dest = mov_dest_field(tok[1]);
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
    int src = src_field(tok[n - 1U]);
    if (dest < 0 || src < 0) {
        pa_set_error(ctx, "bad mov operands");
        return false;
    }
    *base = pio_sim_encode_mov((uint8_t)dest, op, (uint8_t)src);
    return true;
}

static bool enc_irq(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    uint8_t i = 1U;
    uint8_t mode = 0;
#if PIO_SIM_HAS_IRQ_PREVNEXT
    if (i < n && (pa_ieq(tok[i], "prev") || pa_ieq(tok[i], "next"))) {
        if (!pa_require_prog_version(ctx, 1, "irq prev/next")) {
            return false;
        }
        mode = pa_ieq(tok[i++], "prev") ? PIO_IRQ_PREV : PIO_IRQ_NEXT;
    }
#endif
    bool clear = i < n && pa_ieq(tok[i], "clear");
    bool wait = i < n && pa_ieq(tok[i], "wait");
    if (i < n && (clear || wait || pa_ieq(tok[i], "set") || pa_ieq(tok[i], "nowait"))) {
        i++;
    }
    bool rel = i < n && pa_ieq(tok[n - 1U], "rel");
    if (rel && mode != 0U) {
        pa_set_error(ctx, "irq rel cannot combine with prev/next");
        return false;
    }
    uint32_t idx;
    if (n != i + (rel ? 2U : 1U) || !pa_resolve_value(ctx, tok[i], &idx) || idx > 7U) {
        pa_set_error(ctx, "bad irq index (0..7)");
        return false;
    }
    *base = rel ? pio_sim_encode_irq_rel(clear, wait, (uint8_t)idx)
                : pio_sim_encode_irq(clear, wait, (uint8_t)(mode | idx));
    return true;
}

static bool enc_set(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    if (n < 3U) {
        pa_set_error(ctx, "set needs <dest>, <value>");
        return false;
    }
    int dest = set_dest_field(tok[1]);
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

/* Encode the opcode word for the mnemonic in tok[0]. */
static bool encode_mnemonic(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *base)
{
    const char *m = tok[0];
    if (pa_ieq(m, "nop")) {
        if (n != 1U) {
            pa_set_error(ctx, "nop takes no operands");
            return false;
        }
        *base = pio_sim_encode_nop();
        return true;
    }
    if (pa_ieq(m, "jmp")) {
        return enc_jmp(ctx, tok, n, base);
    }
    if (pa_ieq(m, "wait")) {
        return enc_wait(ctx, tok, n, base);
    }
    if (pa_ieq(m, "in")) {
        return enc_in(ctx, tok, n, base);
    }
    if (pa_ieq(m, "out")) {
        return enc_out(ctx, tok, n, base);
    }
    if (pa_ieq(m, "push")) {
        return enc_fifo(ctx, tok, n, base, true);
    }
    if (pa_ieq(m, "pull")) {
        return enc_fifo(ctx, tok, n, base, false);
    }
    if (pa_ieq(m, "mov")) {
        return enc_mov(ctx, tok, n, base);
    }
    if (pa_ieq(m, "irq")) {
        return enc_irq(ctx, tok, n, base);
    }
    if (pa_ieq(m, "set")) {
        return enc_set(ctx, tok, n, base);
    }
    pa_set_error(ctx, "unknown mnemonic");
    return false;
}

bool pa_assemble_insn(asm_ctx_t *ctx, char *tok[], uint8_t n, uint16_t *out)
{
    uint32_t delay = 0;
    uint32_t side = 0;
    bool has_side = false;
    if (!extract_side_delay(ctx, tok, &n, &side, &has_side, &delay)) {
        return false;
    }
    uint16_t base = 0;
    if (!encode_mnemonic(ctx, tok, n, &base)) {
        return false;
    }
    uint16_t ds = 0;
    if (!pack_delay_sideset(ctx, delay, side, has_side, &ds)) {
        return false;
    }
    *out = (uint16_t)(base | ds);
    return true;
}
