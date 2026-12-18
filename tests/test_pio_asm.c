/* SPDX-License-Identifier: MIT */
#include "invalid_cases.h"
#include "unity.h"

#include "pio_asm.h"
#include "pio_sim.h"

#include <stdio.h>
#include <string.h>

/* SWD fixtures exercise both encoding and execution. */
static const char *SWD_WRITE = ".program swd_write\n"
                               ".side_set 1\n"
                               ".wrap_target\n"
                               "    pull block          side 0\n"
                               "    mov  x, osr         side 0\n"
                               "    pull block          side 0\n"
                               "bitloop:\n"
                               "    out  pins, 1        side 0\n"
                               "    jmp  x-- bitloop    side 1\n"
                               ".wrap\n";

static const char *SWD_READ = ".program swd_read\n"
                              ".side_set 1\n"
                              ".wrap_target\n"
                              "    pull block          side 0\n"
                              "    mov  x, osr         side 0\n"
                              "    nop                 side 0\n"
                              "bitloop:\n"
                              "    in   pins, 1        side 1\n"
                              "    jmp  x-- bitloop    side 0\n"
                              "    push                side 0\n"
                              ".wrap\n";

static pio_sim_t pio;

void setUp(void) { pio_sim_init(&pio); }
void tearDown(void) { (void)0; }

/* ── Encoding ──────────────────────────────────────────────────────────────── */

static void test_assemble_swd_write_encoding(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(SWD_WRITE, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(5U, p.count);
    TEST_ASSERT_EQUAL_UINT8(1U, p.sideset_bits);
    TEST_ASSERT_FALSE(p.sideset_opt);
    TEST_ASSERT_EQUAL_UINT8(0U, p.wrap_bottom);
    TEST_ASSERT_EQUAL_UINT8(4U, p.wrap_top);

    /* Hand-derived from the PIO encoding (1 side-set bit, no opt). */
    TEST_ASSERT_EQUAL_HEX16(0x80A0U, p.insns[0]); /* pull block      side 0 */
    TEST_ASSERT_EQUAL_HEX16(0xA027U, p.insns[1]); /* mov x, osr      side 0 */
    TEST_ASSERT_EQUAL_HEX16(0x80A0U, p.insns[2]); /* pull block      side 0 */
    TEST_ASSERT_EQUAL_HEX16(0x6001U, p.insns[3]); /* out pins, 1     side 0 */
    TEST_ASSERT_EQUAL_HEX16(0x1043U, p.insns[4]); /* jmp x-- bitloop side 1 */
}

static void test_assemble_swd_read_encoding(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(SWD_READ, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(6U, p.count);

    TEST_ASSERT_EQUAL_HEX16(0x80A0U, p.insns[0]); /* pull block   side 0 */
    TEST_ASSERT_EQUAL_HEX16(0xA027U, p.insns[1]); /* mov x, osr   side 0 */
    TEST_ASSERT_EQUAL_HEX16(0xA042U, p.insns[2]); /* nop          side 0 */
    TEST_ASSERT_EQUAL_HEX16(0x5001U, p.insns[3]); /* in pins, 1   side 1 */
    TEST_ASSERT_EQUAL_HEX16(0x0043U, p.insns[4]); /* jmp x-- bitloop side 0 */
    TEST_ASSERT_EQUAL_HEX16(0x8020U, p.insns[5]); /* push         side 0 */
}

/* ── Label relocation across a load offset ─────────────────────────────────── */

static void test_jmp_relocated_by_offset(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(SWD_WRITE, NULL, &p));
    /* Load at offset 10: the jmp's bitloop target (index 3) must become 13. */
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 10, &p));
    uint16_t jmp = pio.insn[10 + 4];
    TEST_ASSERT_EQUAL_UINT8(13U, (uint8_t)(jmp & 0x1FU));
}

/* ── Behavioural: run swd_write and watch the pads ─────────────────────────── */

#define PIN_SWCLK 2U
#define PIN_SWDIO 3U

static void config_swd_write(const pio_program_t *p)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_out_pins(&c, PIN_SWDIO, 1);
    sm_config_set_sideset_pins(&c, PIN_SWCLK);
    sm_config_set_out_shift(&c, true, false, 32); /* LSB first */
    pio_sim_sm_set_config(&pio, 0, &c);
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 0, p)); /* overlays wrap/side-set/pc */
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, PIN_SWCLK, 1, true);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, PIN_SWDIO, 1, true);
    pio_sim_sm_set_enabled(&pio, 0, true);
}

static void test_swd_write_clocks_out_lsb_first(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(SWD_WRITE, NULL, &p));
    config_swd_write(&p);

    /* Shift out 4 bits 0b1010 (LSB first → 0,1,0,1). TX protocol: count-1, data. */
    pio_sim_sm_put(&pio, 0, 3U);   /* bit_count - 1 */
    pio_sim_sm_put(&pio, 0, 0x0A); /* data */

    /* Sample SWDIO on each rising SWCLK edge (the jmp side 1 cycle), as the
     * target would. Expected sequence LSB-first: 0,1,0,1. */
    bool prev_clk = false;
    uint8_t captured = 0;
    uint8_t nbits = 0;
    for (int i = 0; i < 200 && nbits < 4U; i++) {
        pio_sim_tick(&pio);
        bool clk = pio_sim_get_pin(&pio, PIN_SWCLK);
        if (clk && !prev_clk) { /* rising edge */
            bool dio = pio_sim_get_pin(&pio, PIN_SWDIO);
            captured |= (uint8_t)((dio ? 1U : 0U) << nbits);
            nbits++;
        }
        prev_clk = clk;
    }
    TEST_ASSERT_EQUAL_UINT8(4U, nbits);
    TEST_ASSERT_EQUAL_HEX8(0x0AU, captured);
}

/* ── Behavioural: swd_read samples SWDIO into the RX FIFO ───────────────────── */

static void test_swd_read_captures_bits(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(SWD_READ, NULL, &p));
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_in_pins(&c, PIN_SWDIO);
    sm_config_set_sideset_pins(&c, PIN_SWCLK);
    sm_config_set_in_shift(&c, true, false, 32);
    pio_sim_sm_set_config(&pio, 0, &c);
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 0, &p));
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, PIN_SWCLK, 1, true);
    pio_sim_sm_set_consecutive_pindirs(&pio, 0, PIN_SWDIO, 1, false); /* input */
    pio_sim_sm_set_enabled(&pio, 0, true);

    /* Hold SWDIO high; capture 3 bits → ISR collects 0b111, pushed right-shifted
     * so bit 0 lands at position (32 - 3). */
    pio_sim_set_pin(&pio, PIN_SWDIO, true);
    pio_sim_sm_put(&pio, 0, 2U); /* 3 bits, count-1 */

    pio_sim_run_until_rx(&pio, 0, 200);
    TEST_ASSERT_FALSE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    uint32_t w = 0;
    TEST_ASSERT_TRUE(pio_sim_sm_get(&pio, 0, &w));
    TEST_ASSERT_EQUAL_HEX32(0x7U << 29, w); /* 3 ones, right-shifted into MSBs */
}

/* ── Error reporting ───────────────────────────────────────────────────────── */

static void test_unknown_mnemonic_reports_line(void)
{
    pio_program_t p;
    const char *bad = ".program t\n"
                      "    set x, 1\n"
                      "    frobnicate y\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(bad, NULL, &p));
    TEST_ASSERT_EQUAL_INT(3, p.error_line);
}

/* ── SM-relative IRQ syntax ─────────────────────────────────────────────────── */

static void test_assemble_irq_rel(void)
{
    pio_program_t p;
    const char *src = ".program relative_irq\n"
                      "    irq set 0 rel\n"
                      "    wait 1 irq 2 rel\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_irq_rel(false, false, 0), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_wait_irq_rel(1, 2), p.insns[1]);
    /* The rel bit (0x10) must be present in the index field of both. */
    TEST_ASSERT_TRUE((p.insns[0] & PIO_IRQ_REL) != 0U);
    TEST_ASSERT_TRUE((p.insns[1] & PIO_IRQ_REL) != 0U);
}

#if PIO_SIM_HAS_RXFIFO_MOV
static void test_assemble_mov_rxfifo(void)
{
    pio_program_t p;
    const char *src = ".program indexed_rx\n"
                      ".fifo putget\n" /* pioasm requires an RX put/get join for rxfifo[] */
                      "    mov rxfifo[1], isr\n"
                      "    mov osr, rxfifo[2]\n"
                      "    mov rxfifo[y], isr\n"
                      "    mov osr, rxfifo[y]\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(4U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov_to_rxfifo(1), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov_from_rxfifo(2), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov_to_rxfifo_y(), p.insns[2]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov_from_rxfifo_y(), p.insns[3]);
}
#endif /* PIO_SIM_HAS_RXFIFO_MOV */

#if PIO_SIM_HAS_WAIT_JMPPIN
static void test_assemble_wait_jmppin(void)
{
    /* pioasm syntax: `jmppin` (index 0) or `jmppin + <n>`. */
    pio_program_t p;
    const char *src = ".program wj\n"
                      "    wait 1 jmppin\n"
                      "    wait 0 jmppin + 3\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_wait_jmppin(1, 0), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_wait_jmppin(0, 3), p.insns[1]);
}
#endif /* PIO_SIM_HAS_WAIT_JMPPIN */

static void test_assemble_rel_rejected_on_wait_pin(void)
{
    pio_program_t p;
    const char *bad = ".program t\n"
                      "    wait 1 pin 0 rel\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(bad, NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
}

/* The side-set count (data bits + the optional enable bit) shares a 5-bit field
 * with the delay, so it must be 0..5; pioasm rejects anything wider. */
static void test_assemble_side_set_count_range(void)
{
    pio_program_t p;
    /* Six data bits overflow the field. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set 6\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    /* Five data bits plus the optional enable bit is also six. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set 5 opt\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    /* A wrapping expression must not slip through as a huge count. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set 0-1\n", NULL, &p));
    /* Exactly five bits is the legal maximum: five data bits (side mandatory)... */
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program t\n.side_set 5\nnop side 0\n", NULL, &p),
                             p.error);
    /* ...or four data bits plus the optional enable bit. */
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program t\n.side_set 4 opt\nnop\n", NULL, &p),
                             p.error);
}

/* A label may not start with a digit: the reference grammar (expr_primary) never
 * starts an identifier on one, so such a label could never be used. */
static void test_assemble_label_rejects_leading_digit(void)
{
    pio_program_t p;
    const char *bad = ".program t\n"
                      "3foo:\n"
                      "    nop\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(bad, NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
}

/* A duplicate label is an error (pioasm rejects it) rather than being silently
 * shadowed by the first definition. */
static void test_assemble_duplicate_label_rejected(void)
{
    pio_program_t p;
    const char *bad = ".program t\n"
                      "loop:\n"
                      "    nop\n"
                      "loop:\n"
                      "    nop\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(bad, NULL, &p));
    TEST_ASSERT_EQUAL_INT(4, p.error_line);
}

/* .pio_version must not exceed the build target (features it can't encode). */
static void test_assemble_pio_version_vs_target(void)
{
    pio_program_t p;
#if PIO_SIM_PIO_VERSION < 1
    /* v0 build: declaring rp2350 exceeds the target. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.pio_version rp2350\nnop\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
#else
    /* v1 build: rp2350 is within the target. */
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program t\n.pio_version rp2350\nnop\n", NULL, &p),
                             p.error);
#endif
    /* Declaring the base version is always within range. */
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program t\n.pio_version rp2040\nnop\n", NULL, &p),
                             p.error);
}

#if PIO_SIM_HAS_IRQ_PREVNEXT
/* `rel` and `prev`/`next` are mutually exclusive in the encoding; `wait irq`
 * must reject the combination just as `irq` does (it used to drop it silently). */
static void test_assemble_wait_irq_rel_rejects_prev_next(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 irq prev 2 rel\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
}
#endif

static void test_select_program_by_name(void)
{
    /* A file with both programs; select swd_read explicitly. */
    char combined[1024];
    (void)snprintf(combined, sizeof(combined), "%s%s", SWD_WRITE, SWD_READ);
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(combined, "swd_read", &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(6U, p.count);         /* swd_read is 6 instructions */
    TEST_ASSERT_EQUAL_HEX16(0x8020U, p.insns[5]); /* trailing push */
}

/* ── Mnemonic operand coverage ─────────────────────────────────────────────── */

/* Every jmp condition (and the bare always form) encodes to the right opcode. */
static void test_jmp_conditions(void)
{
    const char *src = ".program j\n"
                      "t:\n"
                      "    jmp t\n"
                      "    jmp !x t\n"
                      "    jmp x-- t\n"
                      "    jmp !y t\n"
                      "    jmp y-- t\n"
                      "    jmp x!=y t\n"
                      "    jmp pin t\n"
                      "    jmp !osre t\n"
                      "    jmp 8\n"; /* final instruction */
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(9U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 0), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_NOTX, 0), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_XDEC, 0), p.insns[2]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_NOTY, 0), p.insns[3]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_YDEC, 0), p.insns[4]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_XNEY, 0), p.insns[5]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_PIN, 0), p.insns[6]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_NOTOSRE, 0), p.insns[7]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 8), p.insns[8]);
}

/* wait gpio / pin / irq sources all encode. */
static void test_wait_sources(void)
{
    const char *src = ".program w\n"
                      "    wait 0 gpio 5\n"
                      "    wait 1 pin 3\n"
                      "    wait 1 irq 2\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_wait(0, PIO_WAIT_GPIO, 5), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_wait(1, PIO_WAIT_PIN, 3), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_wait(1, PIO_WAIT_IRQ, 2), p.insns[2]);
}

/* in/out destination fields beyond the SWD subset. */
static void test_in_out_variants(void)
{
    const char *src = ".program io\n"
                      "    in x, 5\n"
                      "    out pc, 32\n" /* count 32 wraps to 0 */
                      "    out pindirs, 8\n"
                      "    out exec, 16\n"
                      "    out isr, 1\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_in(PIO_SRC_X, 5), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_out(5, 0), p.insns[1]);  /* pc */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_out(4, 8), p.insns[2]);  /* pindirs */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_out(7, 16), p.insns[3]); /* exec */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_out(6, 1), p.insns[4]);  /* isr */
}

/* push/pull qualifiers (iffull/ifempty/block/noblock). */
static void test_push_pull_qualifiers(void)
{
    const char *src = ".program pp\n"
                      "    push iffull noblock\n"
                      "    pull ifempty noblock\n"
                      "    push block\n"
                      "    pull block\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_push(true, false), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_pull(true, false), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_push(false, true), p.insns[2]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_pull(false, true), p.insns[3]);
}

/* mov invert/reverse source ops, extra dest fields, and set destinations. */
static void test_mov_ops_and_set(void)
{
    const char *src = ".program ms\n"
                      "    mov x, !y\n"
                      "    mov osr, ::isr\n"
                      "    mov pins, x\n"
                      "    set pindirs, 3\n"
                      "    set x, 31\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(1, PIO_MOV_INVERT, PIO_SRC_Y), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(7, PIO_MOV_REVERSE, PIO_SRC_ISR), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(0, PIO_MOV_NONE, PIO_SRC_X), p.insns[2]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(4, 3), p.insns[3]); /* pindirs */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(1, 31), p.insns[4]);
}

/* ── Delay / side-set encoding ─────────────────────────────────────────────── */

/* A required (non-opt) side-set packs the delay and side bits into [12:8]. */
static void test_delay_and_required_sideset(void)
{
    const char *src = ".program d\n"
                      ".side_set 1\n"
                      "    nop side 0 [2]\n"
                      "    nop side 1 [1]\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
    uint16_t nop = pio_sim_encode_nop();
    /* 1 side-set bit → 4 delay bits. [2] side 0 → field 0x02; [1] side 1 → 0x11. */
    TEST_ASSERT_EQUAL_HEX16((uint16_t)(nop | (0x02U << 8)), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16((uint16_t)(nop | (0x11U << 8)), p.insns[1]);
}

/* A delay bracket may hold a spaced expression ("[T3 - 1]"), which tokenizes
 * into several tokens. pioasm accepts it, so we must too (the ws2812 corpus
 * program uses exactly this). All spacings encode identically. */
static void test_spaced_delay_expression(void)
{
    const char *src = ".program d\n"
                      ".define T 4\n"
                      "    nop [T - 1]\n"   /* spaced: tokens "[T","-","1]" */
                      "    nop [ T - 1 ]\n" /* brackets split off too        */
                      "    nop [T-1]\n";    /* glued (already worked)        */
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    uint16_t nop_d3 = (uint16_t)(pio_sim_encode_nop() | (3U << 8)); /* delay 3 */
    TEST_ASSERT_EQUAL_HEX16(nop_d3, p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(nop_d3, p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(nop_d3, p.insns[2]);
}

/* A shift by a negative or out-of-range count is a malformed expression: it
 * must be rejected, not evaluated with undefined behaviour (found by fuzzing).
 * The sanitizer CI build turns any residual UB here into a failure. */
static void test_shift_expression_out_of_range_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n.define A 1 << -30\n set x, A\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n set x, (1 << 70)\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n set x, (4 >> -1)\n", NULL, &p));
    /* An in-range shift still works. */
    TEST_ASSERT_TRUE(pio_asm_assemble(".program p\n.define A 1 << 4\n set x, A\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 16), p.insns[0]);
}

/* Arithmetic in a constant expression must not invoke signed-overflow UB: a
 * product of two valid 32-bit operands overflows int64 and wraps in the
 * unsigned domain (found by fuzzing; the sanitizer CI build turns any residual
 * UB here into a failure). The result is masked to the instruction field, so
 * wrapping is observationally fine. */
static void test_expression_overflow_is_defined(void)
{
    pio_program_t p;
    /* The overflow happens during expression evaluation; the `& 31` only brings
     * the (now in-range) result into the set operand's 0..31 field so the check
     * added for out-of-range immediates doesn't mask the real thing under test. */
    TEST_ASSERT_TRUE(pio_asm_assemble(
        ".program p\n.define A 2777777777 * 3983219825\n set x, (A & 31)\n", NULL, &p));
    /* 0xFFFFFFFF * 0xFFFFFFFF ~= 1.8e19 > INT64_MAX, so it wraps, no UB. */
    TEST_ASSERT_TRUE(
        pio_asm_assemble(".program p\n set x, ((4294967295 * 4294967295) & 31)\n", NULL, &p));
}

/* A numeric literal that overflows 32 bits is rejected, not silently wrapped
 * into a bogus operand (hardening; sanitizer build guards the arithmetic). */
static void test_numeric_literal_overflow_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n set x, 99999999999999999999\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n set x, 0x1FFFFFFFF\n", NULL, &p));
    TEST_ASSERT_TRUE(pio_asm_assemble(".program p\n.define A 0xFFFFFFFF\n set x, 1\n", NULL, &p));
}

static void test_expression_deep_nesting_bounded(void)
{
    pio_program_t p;
    const char *definitions =
        ".program p\n"
        ".define A (((((((((((((((((((((((((((((((((((1)))))))))))))))))))))))))))))))))))\n"
        ".define B (((((((((((((((((((((((((((((((((((A)))))))))))))))))))))))))))))))))))\n"
        "set x, B\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(definitions, NULL, &p));
    TEST_ASSERT_NOT_NULL(strstr(p.error, "nesting limit"));

    const char *minus =
        ".program p\nset x, (----------------------------------------------------------------1)\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(minus, NULL, &p));
    TEST_ASSERT_NOT_NULL(strstr(p.error, "nesting limit"));
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program p\nset x, (----1)\n", NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 1), p.insns[0]);
}

/* Loading a program at an offset where it would not fit in the 32-word
 * instruction memory is rejected rather than corrupting the wrap window / PC. */
static void test_load_past_instruction_memory_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program p\n set x, 1\n set y, 2\n set x, 3\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_load_program(&pio, 0, 30, &p)); /* 30 + 3 > 32 */
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 29, &p));  /* 29 + 3 == 32, fits */
}

/* An optional side-set sets the enable bit only on instructions that name one. */
static void test_optional_sideset(void)
{
    const char *src = ".program o\n"
                      ".side_set 2 opt pindirs\n"
                      "    nop side 1 [2]\n"
                      "    nop [1]\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_TRUE(p.sideset_opt);
    TEST_ASSERT_TRUE(p.sideset_pindirs);
    TEST_ASSERT_EQUAL_UINT8(3U, p.sideset_bits); /* 2 data + 1 opt */
    /* Enable bit is 0x10 in the [12:8] field → 0x1000 in the word. */
    TEST_ASSERT_TRUE((p.insns[0] & 0x1000U) != 0U);
    TEST_ASSERT_TRUE((p.insns[1] & 0x1000U) == 0U);
}

/* ── Public labels, verbatim blocks, program selection ─────────────────────── */

static void test_public_labels_and_verbatim(void)
{
    const char *src = ".program p\n"
                      "% c-sdk {\n"
                      "  int ignored = 1\n"
                      "%}\n"
                      "public entry:\n"
                      "    nop\n"
                      "    jmp entry\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
    TEST_ASSERT_EQUAL_UINT8(1U, p.public_count);
    TEST_ASSERT_EQUAL_STRING("entry", p.public_labels[0].name);
    TEST_ASSERT_EQUAL_UINT8(0U, p.public_labels[0].index);
}

/* Hex literals, ';' comments, and upper-case mnemonics all parse. */
static void test_hex_comments_and_case(void)
{
    const char *src = ".program h\n"
                      "    set x, 0x1F   ; a trailing comment\n"
                      "    JMP 0x2\n"
                      "    nop\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(1, 31), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 2), p.insns[1]);
}

/* .define symbols substitute for integer operands (value, count, side, delay). */
static void test_assemble_define(void)
{
    const char *src = ".define COUNT 5\n"
                      ".define DLY 0x02\n"
                      ".program d\n"
                      ".side_set 1\n"
                      "    set x, COUNT     side 0\n"
                      "    out pins, COUNT  side 1 [DLY]\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
    /* set x, 5 (side 0); out pins, 5 (side 1, delay 2). */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(1, 5), p.insns[0]);
    uint16_t out5 = pio_sim_encode_out(0, 5);
    TEST_ASSERT_EQUAL_HEX16((uint16_t)(out5 | (0x12U << 8)), p.insns[1]);
}

/* Slash-slash and slash-star block comments, plus binary literals. */
static void test_assemble_comments_and_binary(void)
{
    const char *src = ".program cb\n"
                      "    set x, 0b00101   // line comment\n"
                      "    set y, 0b11000   ; semicolon comment\n"
                      "    /* a block\n"
                      "       comment spanning lines */\n"
                      "    set x, 7\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(3U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 5), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 24), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 7), p.insns[2]);
}

/* Arithmetic in operands and `.define`s, plus label arithmetic. */
static void test_assemble_expressions(void)
{
    const char *src = ".define BASE 4\n"
                      ".define N (BASE * 2 + 1)\n" /* 9 */
                      ".program ex\n"
                      "top:\n"
                      "    set x, N\n"              /* 9                    */
                      "    set y, ((1 << 4) - 1)\n" /* 15                   */
                      "    set x, (0x0F & 6)\n"     /* 6                    */
                      "    set y, (BASE | 3)\n"     /* 7                    */
                      "    jmp top + 1\n";          /* target 1 (bare expr) */
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(5U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 9), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 15), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 6), p.insns[2]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 7), p.insns[3]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 1), p.insns[4]);
}

/* Program-config directives are captured into pio_program_t and applied to an SM
 * by pio_asm_apply_program_config. .word emits a raw instruction word. */
static void test_assemble_directives_and_apply(void)
{
    const char *src = ".program cfg\n"
                      ".origin 4\n"
                      ".clock_div 2.5\n"
                      ".fifo tx\n"
                      ".mov_status rxfifo < 2\n"
                      ".out 6 left auto 16\n"
                      ".in 32 right 8\n"
                      ".set 5\n"
                      "    nop\n"
                      ".word 0x1234\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_STRING("cfg", p.name);
    TEST_ASSERT_TRUE(p.has_origin);
    TEST_ASSERT_EQUAL_UINT8(4U, p.origin);
    TEST_ASSERT_TRUE(p.has_clock_div);
    TEST_ASSERT_TRUE(p.has_fifo_join);
    TEST_ASSERT_EQUAL_INT(PIO_FIFO_JOIN_TX, p.fifo_join);
    TEST_ASSERT_TRUE(p.has_mov_status);
    TEST_ASSERT_EQUAL_INT(PIO_STATUS_RX_LEVEL, p.mov_status_sel);
    TEST_ASSERT_EQUAL_UINT8(2U, p.mov_status_n);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count); /* nop + .word */
    TEST_ASSERT_EQUAL_HEX16(0x1234, p.insns[1]);

    pio_sim_init(&pio); /* the file-scope pio, freshly inited for this apply */
    pio_asm_apply_program_config(&pio, 0, &p);
    TEST_ASSERT_EQUAL_INT(PIO_SHIFT_LEFT, pio_sim_sm_get_config(&pio, 0).out_dir);
    TEST_ASSERT_TRUE(pio_sim_sm_get_config(&pio, 0).autopull);
    TEST_ASSERT_EQUAL_UINT8(16U, pio_sim_sm_get_config(&pio, 0).pull_thresh);
    TEST_ASSERT_EQUAL_INT(PIO_SHIFT_RIGHT, pio_sim_sm_get_config(&pio, 0).in_dir);
    TEST_ASSERT_FALSE(pio_sim_sm_get_config(&pio, 0).autopush);
    TEST_ASSERT_EQUAL_UINT8(8U, pio_sim_sm_get_config(&pio, 0).push_thresh);
    TEST_ASSERT_EQUAL_UINT16(2U, pio_sim_sm_get_config(&pio, 0).clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(128U, pio_sim_sm_get_config(&pio, 0).clkdiv_frac);
    /* .out / .set carry pin counts (sm_config_set_{out,set}_pin_count). */
    TEST_ASSERT_EQUAL_UINT8(6U, pio_sim_sm_get_config(&pio, 0).out_count);
    TEST_ASSERT_EQUAL_UINT8(5U, pio_sim_sm_get_config(&pio, 0).set_count);
#if PIO_SIM_HAS_IN_PIN_COUNT
    TEST_ASSERT_EQUAL_UINT8(32U, pio_sim_sm_get_config(&pio, 0).in_count); /* .in 32 → unmasked */
#endif
}

/* pioasm 2.1 emits sm_config_set_clkdiv_int_frac(&c, 2, 128). */
static void test_clock_div_uses_pioasm_fraction(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program s\n.clock_div 2.502\nnop\n", NULL, &p),
                             p.error);
    pio_asm_apply_program_config(&pio, 0, &p);
    TEST_ASSERT_EQUAL_UINT16(2U, pio_sim_sm_get_config(&pio, 0).clkdiv_int);
    TEST_ASSERT_EQUAL_UINT8(128U, pio_sim_sm_get_config(&pio, 0).clkdiv_frac);
}

#if PIO_SIM_HAS_IRQ_STATUS && PIO_SIM_HAS_IRQ_PREVNEXT
/* `.mov_status irq next|prev set N` selects the neighbouring block's flag. */
static void test_mov_status_irq_next_prev_directive(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program s\n.mov_status irq next set 3\n    nop\n", NULL, &p), p.error);
    TEST_ASSERT_TRUE(p.has_mov_status);
    TEST_ASSERT_EQUAL_INT(PIO_STATUS_IRQ_SET_NEXT, p.mov_status_sel);
    TEST_ASSERT_EQUAL_UINT8(3U, p.mov_status_n);

    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program s\n.mov_status irq prev set 5\n    nop\n", NULL, &p), p.error);
    TEST_ASSERT_EQUAL_INT(PIO_STATUS_IRQ_SET_PREV, p.mov_status_sel);
    TEST_ASSERT_EQUAL_UINT8(5U, p.mov_status_n);

    /* Plain `irq set N` stays local. */
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program s\n.mov_status irq set 1\n    nop\n", NULL, &p), p.error);
    TEST_ASSERT_EQUAL_INT(PIO_STATUS_IRQ_SET, p.mov_status_sel);

    /* Applied config lands on the SM. */
    pio_sim_init(&pio); /* the file-scope pio, freshly inited for this apply */
    TEST_ASSERT_TRUE(
        pio_asm_assemble(".program s\n.mov_status irq next set 3\n    nop\n", NULL, &p));
    pio_asm_apply_program_config(&pio, 0, &p);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)PIO_STATUS_IRQ_SET_NEXT,
                            pio_sim_sm_get_config(&pio, 0).status_sel);
    TEST_ASSERT_EQUAL_UINT8(3U, pio_sim_sm_get_config(&pio, 0).status_n);
}
#endif

/* A line with more tokens than the assembler holds is rejected, not silently
 * truncated (which would drop a trailing side-set / delay and mis-encode). */
static void test_too_many_tokens_errors(void)
{
    /* Far more than MAX_TOKENS comma/space-separated tokens. */
    const char *src = ".program t\n"
                      "    jmp 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 side 1\n";
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
}

/* An undefined symbol in an operand is still an error (not silently zero). */
static void test_undefined_symbol_errors(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    set x, NOPE\n", NULL, &p));
}

/* pio_asm_load_program_at_origin loads at the program's .origin (relocating jmp
 * targets and the PC), or at 0 when no .origin was given. */
static void test_load_program_at_origin(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program o\n.origin 5\n  set x, 1\n  jmp 0\n", NULL, &p));
    TEST_ASSERT_TRUE(p.has_origin);
    TEST_ASSERT_TRUE(pio_asm_load_program_at_origin(&pio, 0, &p));
    TEST_ASSERT_EQUAL_UINT8(5U, pio_sim_sm_get_pc(&pio, 0)); /* PC at the origin */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 1), pio.insn[5]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 5), pio.insn[6]); /* jmp 0 -> 5 */
}

/* `::` (reverse) binds loosest of all, as in pioasm's grammar: `::2 >> 27` is
 * ::(2 >> 27) = 0, not (::2) >> 27 = 8. */
static void test_reverse_binds_loosest(void)
{
    const char *src = ".program r\n"
                      ".define E (::2 >> 27) & 0x1F\n"
                      ".define F (::E + 4) >> 27\n"
                      "    set x, E\n"
                      "    set y, F\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 0), p.insns[0]);
    /* F = ::(0 + 4) >> 27 = 0x20000000 >> 27 = 4 (old precedence gave 0). */
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 4), p.insns[1]);
}

/* `in status, <n>` is accepted, matching real pioasm (which emits 0x40a8): IN
 * source encoding 101 is documented reserved, but pioasm accepts it and the
 * simulator reads STATUS as an IN source, so parity requires we accept it too. */
static void test_in_status_accepted(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program t\n    in status, 8\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_in(PIO_SRC_STATUS, 8), p.insns[0]);
    /* …and mov from status stays accepted. */
    TEST_ASSERT_TRUE(pio_asm_assemble(".program t\n    mov x, status\n", NULL, &p));
}

/* pio_asm_load_program starts the SM at the program's first instruction (the
 * SDK's pio_sm_init convention), so a preamble before .wrap_target runs once. */
static void test_load_program_pc_starts_at_offset(void)
{
    const char *src = ".program pre\n"
                      "    set x, 5\n" /* preamble: must execute */
                      ".wrap_target\n"
                      "    set y, 1\n"
                      ".wrap\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(1U, p.wrap_bottom);
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 2, &p));
    TEST_ASSERT_EQUAL_UINT8(2U, pio_sim_sm_get_pc(&pio, 0)); /* offset, not wrap */
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_run(&pio, 1);
    TEST_ASSERT_EQUAL_UINT32(5U, pio.sm[0].x); /* preamble ran */
}

#if PIO_SIM_HAS_RXFIFO_MOV
/* `.fifo putget` selects the combined put+get mode (both FJOIN_RX bits), not
 * plain PUT; txput/txget map to their single-direction modes. */
static void test_fifo_putget_maps_to_putget(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program f\n.fifo putget\n    nop\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(PIO_FIFO_JOIN_RX_PUTGET, p.fifo_join);
    TEST_ASSERT_TRUE(pio_asm_assemble(".program f\n.fifo txput\n    nop\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(PIO_FIFO_JOIN_RX_PUT, p.fifo_join);
    TEST_ASSERT_TRUE(pio_asm_assemble(".program f\n.fifo txget\n    nop\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(PIO_FIFO_JOIN_RX_GET, p.fifo_join);
}
#endif

/* Non-public defines are local to their program (pioasm scoping): one from a
 * non-selected program must not leak into the selected program's symbols. */
static void test_define_not_leaked_from_other_program(void)
{
    const char *src = ".program a\n.define LOCAL 7\n    set x, LOCAL\n"
                      ".program b\n    set x, LOCAL\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, "a", &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 7), p.insns[0]);
    TEST_ASSERT_FALSE(pio_asm_assemble(src, "b", &p)); /* LOCAL is a's alone */
    /* Only top-level defines are global. */
    const char *src2 = ".define TOP 3\n"
                       ".program a\n.define public SHARED 5\n    set x, SHARED\n"
                       ".program b\n    set x, (SHARED + TOP)\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(src2, "b", &p));
    const char *src3 = ".define TOP 3\n"
                       ".program a\n.define public SHARED 7\nnop\n"
                       ".program b\n.define public SHARED 5\nset x, (SHARED + TOP)\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src3, "b", &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 8), p.insns[0]);
}

/* irq in absolute (non-rel) set/wait/clear forms. */
static void test_irq_absolute(void)
{
    const char *src = ".program i\n"
                      "    irq set 3\n"
                      "    irq wait 4\n"
                      "    irq clear 5\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_irq(false, false, 3), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_irq(false, true, 4), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_irq(true, false, 5), p.insns[2]);
}

/* The remaining out/mov/set destination and mov source fields. */
static void test_more_dest_src_fields(void)
{
    const char *src = ".program d2\n"
                      "    out x, 1\n"
                      "    out y, 1\n"
                      "    out null, 1\n"
                      "    mov y, x\n"
                      "    mov pc, x\n"
                      "    mov isr, x\n"
                      "    mov x, null\n"
                      "    mov x, status\n"
                      "    set y, 1\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_out(1, 1), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_out(2, 1), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_out(3, 1), p.insns[2]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(2, PIO_MOV_NONE, PIO_SRC_X), p.insns[3]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(5, PIO_MOV_NONE, PIO_SRC_X), p.insns[4]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(6, PIO_MOV_NONE, PIO_SRC_X), p.insns[5]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(1, PIO_MOV_NONE, PIO_SRC_NULL), p.insns[6]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(1, PIO_MOV_NONE, PIO_SRC_STATUS), p.insns[7]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(2, 1), p.insns[8]);
}

/* Each mnemonic rejects a too-short operand list. */
static void test_arity_errors(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    jmp\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    in x\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    out x\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    mov x\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    set x\n", NULL, &p));
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n    wait 9 gpio z\n", NULL, &p)); /* bad index */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait z gpio 0\n", NULL, &p)); /* bad pol */
}

/* ── Error paths ───────────────────────────────────────────────────────────── */

/* Overflowing the 32-instruction program is reported, not silently truncated. */
static void test_program_too_long_reports_error(void)
{
    char src[512];
    int k = snprintf(src, sizeof(src), ".program big\n");
    for (int i = 0; i < 33; i++) {
        k += snprintf(&src[k], sizeof(src) - (size_t)k, "nop\n");
    }
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "exceeds") != NULL);
}

/* Config directives reject out-of-range values instead of silently truncating
 * them into their (narrow) hardware fields. */
static void test_directive_range_errors(void)
{
    pio_program_t p;
    /* .origin addresses the 32-word instruction memory (0..31). */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.origin 32\n    nop\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, ".origin") != NULL);
    /* Value that would truncate to a valid-looking origin (288 & 0xFF == 32). */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.origin 288\n    nop\n", NULL, &p));
    /* .set pin count is bounded by the 32-pin window. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.set 33\n    nop\n", NULL, &p));
    /* .in/.out pin count and shift threshold are field-bounded. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.in 33\n    nop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.out 8 left auto 33\n    nop\n", NULL, &p));
    /* .mov_status level/index is a 5-bit field. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.mov_status txfifo < 40\n    nop\n", NULL, &p));
    /* In-range values still assemble. */
    TEST_ASSERT_TRUE(pio_asm_assemble(".program t\n.origin 31\n.set 5\n.in 32\n"
                                      ".out 8 left auto 32\n.mov_status txfifo < 4\n    nop\n",
                                      NULL, &p));
}

/* Instruction operands reject out-of-range values instead of silently
 * truncating them into their (narrow) opcode fields. An oversized IRQ index is
 * especially dangerous: the mode bits [4:3] would flip it into a rel/prev/next
 * variant rather than the intended absolute flag. */
static void test_instruction_operand_range_errors(void)
{
    pio_program_t p;
    /* jmp target is the 5-bit address field (0..31). */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    jmp 32\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "jmp target") != NULL);
    /* wait polarity is a single bit. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 2 gpio 0\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "polarity") != NULL);
    /* wait gpio/pin index is a 5-bit pin number. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 gpio 32\n", NULL, &p));
    /* wait irq index is only 3-bit; 8 would corrupt the mode bits. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 irq 8\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "irq index") != NULL);
    /* irq instruction index is likewise 3-bit. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    irq 8\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "irq index") != NULL);
    /* Numeric .pio_version is only 0 or 1. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.pio_version 2\n    nop\n", NULL, &p));
#if PIO_SIM_HAS_WAIT_JMPPIN
    /* jmppin offset is a 5-bit index. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 jmppin + 32\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "jmppin") != NULL);
#endif
    /* set data is a 5-bit literal (0..31); an over-range value is an error, not
     * a silently masked low-5-bits operand. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    set x, 32\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "set value out of range") != NULL);
    /* in/out bit counts are 1..32 (the field encodes 32 as 0); 0 and >32 error. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    in pins, 33\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "in count out of range") != NULL);
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    out pins, 0\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "out count out of range") != NULL);
    /* In-range operands still assemble, including count 32 (encoded as field 0). */
    TEST_ASSERT_TRUE(pio_asm_assemble(".program t\n.pio_version 0\n    jmp 6\n    wait 1 gpio 31\n"
                                      "    wait 0 irq 7\n    irq 7\n    set x, 31\n"
                                      "    in pins, 32\n    out pins, 1\n",
                                      NULL, &p));
}

/* More labels than the table holds is reported distinctly, not silently dropped
 * (which would surface later as a confusing "unknown label"). */
static void test_too_many_labels_error(void)
{
    char src[1024];
    int k = snprintf(src, sizeof(src), ".program big\n");
    /* 33 label-only lines exceeds MAX_LABELS (32). */
    for (int i = 0; i < 33; i++) {
        k += snprintf(&src[k], sizeof(src) - (size_t)k, "l%d:\n", i);
    }
    (void)snprintf(&src[k], sizeof(src) - (size_t)k, "    nop\n");
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "too many labels") != NULL);
}

/* An over-long symbol name is rejected rather than silently truncated. The
 * symbol table stores names in a fixed 32-byte buffer (31 chars + NUL); a define
 * or a reference longer than that must error, not collide with a distinct symbol
 * that shares its first 31 characters. Label declarations already error this way
 * ("label name too long"), so defines and expression references match. */
static void test_symbol_name_too_long_rejected(void)
{
    pio_program_t p;
    /* 40-char define name (> 31): rejected at the declaration. */
    TEST_ASSERT_FALSE(pio_asm_assemble(
        ".program t\n.define AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA 1\n nop\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "define name too long") != NULL);
    /* A 40-char identifier *referenced* in an expression is rejected too, rather
     * than truncated to 31 chars and matched against a shorter symbol. */
    TEST_ASSERT_FALSE(pio_asm_assemble(
        ".program t\n set x, BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB\n", NULL, &p));
    /* A name exactly at the 31-char limit still works. */
    TEST_ASSERT_TRUE(pio_asm_assemble(".program t\n.define CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC 5\n set "
                                      "x, CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC\n",
                                      NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 5), p.insns[0]);
}

/* Config directives reject malformed operands (each error branch is distinct
 * from a generic parse failure). */
static void test_config_directive_errors(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program a\n.clock_div xyz\n nop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program a\n.clock_div -3\n nop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program a\n.fifo bogus\n nop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program a\n.pio_version zzz\n nop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program a\n.word\n", NULL, &p)); /* no operand */
    /* Instruction words are 16-bit: a wider .word is rejected, not truncated. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program a\n.word 0x1FFFF\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, ".word") != NULL);
    /* A 16-bit .word still assembles. */
    TEST_ASSERT_TRUE(pio_asm_assemble(".program a\n.word 0xC020\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(0xC020U, p.insns[0]);
}

/* MOV accepts both `~` and `!` for the invert operator. */
static void test_mov_invert_operand_forms(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program a\n mov x, ~y\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(PIO_DST_X, PIO_MOV_INVERT, PIO_SRC_Y), p.insns[0]);
    TEST_ASSERT_TRUE(pio_asm_assemble(".program a\n mov x, !y\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(PIO_DST_X, PIO_MOV_INVERT, PIO_SRC_Y), p.insns[0]);
}

/* Selecting the first (empty) program reports "no instructions". */
static void test_empty_program_body_error(void)
{
    pio_program_t p;
    /* Default selection picks program `a`, which has no instructions. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program a\n.program b\n nop\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "no instructions") != NULL);
}

/* Selecting a program name that isn't present yields no instructions. */
static void test_no_instructions_error(void)
{
    pio_program_t p;
    const char *src = ".program a\n    nop\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(src, "nonexistent", &p));
    TEST_ASSERT_TRUE(strstr(p.error, "no instructions") != NULL);
}

/* A representative malformed operand for each mnemonic is rejected. */
static void test_operand_errors(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    jmp !z foo\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line); /* unknown jmp condition */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    out badd, 1\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    in bad, 1\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    mov x, bogus\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    set badx, 1\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    push bogus\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    pull bogus\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 bogus 0\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    irq\n", NULL, &p)); /* needs index */
}

/* Side-set and delay constraint violations are all reported. */
static void test_sideset_and_delay_errors(void)
{
    pio_program_t p;
    /* side used but no .side_set declared */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    nop side 1\n", NULL, &p));
    /* required side-set missing on an instruction */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set 1\n    nop\n", NULL, &p));
    /* side value out of range for the declared width */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set 1\n    nop side 5\n", NULL, &p));
    /* delay too large for the remaining bits (5 side-set bits → 0 delay bits) */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set 5\n    nop side 0 [1]\n", NULL, &p));
    /* malformed .side_set directive */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set\n    nop\n", NULL, &p));
    /* non-numeric delay */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    nop [xx]\n", NULL, &p));
    /* non-numeric side value (rejected during side/delay extraction) */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    nop side z\n", NULL, &p));
    /* optional side value out of range for the data width */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.side_set 2 opt\n    nop side 9\n", NULL, &p));
}

/* ── pioasm-parity regressions ──────────────────────────────────────────────
 * These pin behaviours the bit-exact differential can't see: it only compares
 * pioasm-*accepted* valid programs, so error-parity and rare-construct
 * divergences (unary-minus precedence, symbol-namespace collisions, comment
 * lexing, out-of-range indices) are structurally invisible to it. */

/* Unary minus binds at pioasm's additive precedence, looser than `& | ^`, so
 * `-1 & 6` is `-(1 & 6)` = 0, not `(-1) & 6` = 6. It still parses as a binary
 * operand (`5 & -1`) and after `/` (`12 / -3`), matching pioasm. */
static void test_unary_minus_precedence(void)
{
    pio_program_t p;
    const char *src = ".define D (12 / -3)\n" /* -4: divide-by-negative still parses */
                      ".program um\n"
                      "    set x, (-1 & 6)\n" /* -(1 & 6) = 0, NOT 6 */
                      "    set y, (5 & -1)\n" /* 5 & 0xFFFFFFFF = 5   */
                      "    set x, (D & 7)\n"; /* -4 & 7 = 4           */
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(3U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 0), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 5), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 4), p.insns[2]);
}

/* pioasm rejects a redefined symbol; a silent override would mask a typo and
 * diverge from the bit-exact contract. */
static void test_duplicate_define_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.define A 1\n.define A 2\n    nop\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.define A 1\n.define B 2\n    nop\n", NULL, &p), p.error);
}

/* pioasm keeps one symbol namespace: a label and a define may not share a name,
 * in either declaration order. Without the cross-check the name would silently
 * resolve to the define value, ignoring the label. */
static void test_label_define_name_collision_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.define foo 5\nfoo:\n    nop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\nfoo:\n    nop\n.define foo 5\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.define foo 5\nbar:\n    nop\n", NULL, &p), p.error);
}

#if PIO_SIM_HAS_RXFIFO_MOV
/* RP2350 11.4.8 and 11.4.9 specify four valid register indices. */
static void test_rxfifo_index_out_of_range_rejected(void)
{
    pio_program_t p;
    /* .fifo putget so the ONLY reason to reject is the out-of-range index. */
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.fifo putget\n    mov rxfifo[4], isr\n", NULL, &p));
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.fifo putget\n    mov osr, rxfifo[7]\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.fifo putget\n    mov rxfifo[3], isr\n", NULL, &p), p.error);
}
#endif /* PIO_SIM_HAS_RXFIFO_MOV */

static void test_error_parity_directives(void)
{
    pio_program_t p;
    /* .set caps SET pin count at 5 (SET drives at most 5 pins). */
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program t\n.set 5\n    nop\n", NULL, &p), p.error);
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.set 6\n    nop\n", NULL, &p));

    /* .in rejects a zero pin count (and, on v0, requires exactly 32). */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.in 0\n    nop\n", NULL, &p));

    /* .wrap placement + duplicate validation. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.wrap\n    nop\n", NULL, &p)); /* before 1st */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    nop\n.wrap\n.wrap\n", NULL, &p)); /* dup */
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n    nop\n.wrap_target\n", NULL, &p)); /* after last */
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.wrap_target\n    nop\n.wrap\n", NULL, &p), p.error);

    /* .mov_status requires the positional `<` marker for a FIFO level. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.mov_status txfifo 4\n    nop\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.mov_status txfifo < 4\n    nop\n", NULL, &p), p.error);

    /* More than PIO_ASM_MAX_PUBLIC (8) public labels now errors (was silently dropped). */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n"
                                       "public l0:\npublic l1:\npublic l2:\npublic l3:\n"
                                       "public l4:\npublic l5:\npublic l6:\npublic l7:\n"
                                       "public l8:\n    nop\n",
                                       NULL, &p));
}

#if PIO_SIM_PIO_VERSION >= 1
/* v1-only error-parity: jmppin offset cap, and v1 constructs gated on the
 * program's declared .pio_version and on a matching .fifo mode. */
static void test_error_parity_v1(void)
{
    pio_program_t p;
    /* jmppin offset caps at 3 (was 31). */
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program t\n    wait 1 jmppin + 3\n", NULL, &p),
                             p.error);
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 jmppin + 4\n", NULL, &p));

    /* v1 constructs are rejected when the program declares .pio_version 0. */
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.pio_version 0\n    wait 1 jmppin\n", NULL, &p));
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.pio_version 0\n    mov pindirs, x\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.pio_version 0\n    irq 0 next\n", NULL, &p));
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.pio_version 0\n.fifo putget\n    nop\n", NULL, &p));

    /* mov rxfifo[] requires a matching .fifo mode. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    mov rxfifo[0], isr\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.fifo txput\n    mov rxfifo[0], isr\n", NULL, &p), p.error);

    /* .mov_status irq requires the `set` marker. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.mov_status irq 3\n    nop\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.mov_status irq set 3\n    nop\n", NULL, &p), p.error);
}
#endif /* PIO_SIM_PIO_VERSION >= 1 */

/* pioasm 2.1 accepts these forms, but they cannot express the requested
 * operation on the selected hardware. See docs/assembler.md. */
static void test_unsupported_operands_are_diagnosed(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\nnop side 0\n", NULL, &p));
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.pio_version 0\n.mov_status irq set 0\nnop\n", NULL, &p));
#if PIO_SIM_HAS_RXFIFO_MOV
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.fifo putget\nmov osr, !rxfifo[1]\n", NULL, &p));
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.fifo putget\nmov rxfifo[y], ::isr\n", NULL, &p));
#endif
    TEST_ASSERT_TRUE(pio_asm_assemble(".program t\n.word 0x001f\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 31), p.insns[0]);
}

static void test_public_symbol_spellings(void)
{
    pio_program_t p;
    const char *source = ".pio_version rp2040\n"
                         ".define *Width 4\n"
                         ".program t\n"
                         ".define * Number 1\n"
                         "PuBliC\tFoo: set x, Width\n"
                         "*Loop: in pins, Number\n"
                         "jmp Loop\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(source, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2, p.public_count);
    TEST_ASSERT_EQUAL_STRING("Foo", p.public_labels[0].name);
    TEST_ASSERT_EQUAL_STRING("Loop", p.public_labels[1].name);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 4), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_in(PIO_SRC_PINS, 1), p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 1), p.insns[2]);
}

/* A block-comment open/close sequence inside a ';' or '//' line comment is inert:
 * the line comment wins, so the following instructions are not swallowed. The C
 * strings below embed literal slash-star / star-slash inside the comment text. */
static void test_line_comment_hides_block_comment_marker(void)
{
    pio_program_t p;
    const char *semi = ".program t\n    nop ; note /* not a block open\n    nop\n    nop\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(semi, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(3U, p.count);
    const char *slash = ".program t\n    nop // note */ not a block close\n    nop\n    nop\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(slash, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(3U, p.count);
    /* a genuine multi-line block comment still works */
    const char *block = ".program t\n    nop\n/* line one\n   line two */\n    nop\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(block, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
}

static void test_lang_opt_ignored_and_unknown_directive_rejected(void)
{
    pio_program_t p;
    const char *src = ".program t\n"
                      ".lang_opt c sm_config = foo\n"
                      "    set x, 1\n"
                      "    set y, 2\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.some_future_directive 1\nnop\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 1), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 2), p.insns[1]);
}

/* ── Full symbol-order parity for `.define` ─────────────────────────────────
 * pioasm builds the whole symbol table before evaluating, so a define may
 * reference a label or another define declared further down. The assembler
 * collects all symbols in a scan pass, then resolves each define lazily on first
 * use (memoised, cycle-detecting), matching pioasm. */

/* A define may reference a label declared LATER (the round-10 finding). */
static void test_define_forward_label_reference(void)
{
    pio_program_t p;
    const char *src = ".program t\n"
                      ".define J (target + 1)\n"
                      "    set x, J\n" /* idx 0: target(2) + 1 = 3 */
                      "    nop\n"      /* idx 1 */
                      "target:\n"      /* idx 2 */
                      "    nop\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 3), p.insns[0]);
    /* backward-label reference still works */
    const char *bwd = ".program t\n"
                      "loop:\n"
                      "    nop\n"
                      ".define K (loop)\n"
                      "    set x, K\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(bwd, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 0), p.insns[1]);
}

/* A define may reference another define declared LATER, including a chain. */
static void test_define_forward_define_reference(void)
{
    pio_program_t p;
    /* B references A, declared after it; both before use. */
    const char *fwd = ".program t\n.define B (A + 1)\n.define A 5\n    set x, B\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(fwd, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 6), p.insns[0]);
    /* a forward chain C -> B -> A resolves */
    const char *chain =
        ".program t\n.define C (B + 1)\n.define B (A + 1)\n.define A 3\n    set x, C\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(chain, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 5), p.insns[0]);
    /* backward define-to-define still works */
    const char *bwd = ".program t\n.define A 5\n.define B (A + 1)\n    set x, B\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(bwd, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 6), p.insns[0]);
}

/* Defines are evaluated lazily (as pioasm does): a define on an undefined symbol
 * or in a reference cycle errors only when it is USED. An UNUSED such define is
 * accepted, because it is never evaluated. (Verified against real pioasm 2.1.0
 * and 2.2.0.) */
static void test_define_lazy_undefined_and_cycle(void)
{
    pio_program_t p;
    /* USED undefined symbol -> rejected; the error names the define and pins to
     * its declaration line (J on line 2). */
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\n.define J (nosuch + 1)\n    set x, J\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    TEST_ASSERT_NOT_NULL(strstr(p.error, "unresolvable"));
    TEST_ASSERT_NOT_NULL(strstr(p.error, "'J'"));
    /* USED cycle -> rejected as a distinct "circular" error, named + pinned to
     * the cycle anchor (the used define A, line 2). */
    TEST_ASSERT_FALSE(pio_asm_assemble(
        ".program t\n.define A (B + 1)\n.define B (A + 1)\n    set x, A\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    TEST_ASSERT_NOT_NULL(strstr(p.error, "circular"));
    TEST_ASSERT_NOT_NULL(strstr(p.error, "'A'"));
    /* UNUSED undefined symbol / UNUSED cycle -> accepted (never evaluated) */
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.define J (nosuch + 1)\n    set x, 1\n", NULL, &p), p.error);
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.define A (B + 1)\n.define B (A + 1)\n    set x, 1\n", NULL,
                         &p),
        p.error);
}

/* A physical source line longer than the internal line buffer must still map to
 * exactly one logical line. An over-long comment (its own line, or trailing an
 * instruction) must not be chopped into phantom lines that desync line numbers
 * or emit spurious errors. (pioasm accepts these; verified against it.) */
static void test_over_long_line_is_one_logical_line(void)
{
    char cmt[320];
    (void)memset(cmt, 'x', sizeof(cmt) - 1U);
    cmt[sizeof(cmt) - 1U] = '\0';
    char src[512];
    pio_program_t p;
    /* an over-long comment on its own line, between two instructions */
    (void)snprintf(src, sizeof(src), ".program t\n    nop\n; %s\n    nop\n", cmt);
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
    /* an over-long comment trailing a valid instruction */
    (void)snprintf(src, sizeof(src), ".program t\n    nop ; %s\n    nop\n", cmt);
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(2U, p.count);
}

/* `.word` and config directives resolve after all symbols are known, so they may
 * reference a forward label / define too. */
static void test_word_and_config_forward_references(void)
{
    pio_program_t p;
    /* .word referencing a forward label */
    const char *w = ".program t\n    nop\n.word (tgt)\ntgt:\n    nop\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(w, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(2U, p.insns[1]);
    /* .word referencing a backward define */
    const char *wd = ".program t\n.define W 0x1234\n    nop\n.word W\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(wd, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(0x1234U, p.insns[1]);
    /* a config directive (.set) whose count is a forward define */
    const char *cfg = ".program t\n.set N\n.define N 5\n    set pindirs, 0\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(cfg, NULL, &p), p.error);
    TEST_ASSERT_TRUE(p.set_cfg.set);
    TEST_ASSERT_EQUAL_UINT8(5U, p.set_cfg.count);
}

/* Invariant: a forward-referencing define does not shift instruction indices.
 * label positions and the program length are independent of define values. */
static void test_forward_define_does_not_shift_labels(void)
{
    pio_program_t with_def;
    pio_program_t without;
    const char *a = ".program t\n"
                    ".define J (end + 1)\n"
                    "    nop\n"
                    "public end:\n"
                    "    nop\n"
                    "    set x, J\n";
    const char *b = ".program t\n"
                    "    nop\n"
                    "public end:\n"
                    "    nop\n"
                    "    nop\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(a, NULL, &with_def), with_def.error);
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(b, NULL, &without), without.error);
    TEST_ASSERT_EQUAL_UINT8(without.count, with_def.count);
    TEST_ASSERT_EQUAL_UINT8(1U, with_def.public_count);
    TEST_ASSERT_EQUAL_UINT8(without.public_labels[0].index, with_def.public_labels[0].index);
}

static void test_invalid_sources_are_rejected(void)
{
    for (size_t i = 0; i < sizeof(invalid_cases) / sizeof(invalid_cases[0]); i++) {
        pio_program_t p;
        TEST_ASSERT_FALSE_MESSAGE(pio_asm_assemble(invalid_cases[i].source, NULL, &p),
                                  invalid_cases[i].name);
        TEST_ASSERT_FALSE(p.ok);
        TEST_ASSERT_TRUE(p.error[0] != '\0');
        TEST_ASSERT_GREATER_THAN_INT(0, p.error_line);
    }
}

static void test_pioasm_operator_spacing(void)
{
    const char *src = ".program aliases\n.side_set 1 optional\nset x, one[2]\n"
                      "set y, ZERO\njmp ! x 0\njmp x -- 0\njmp x != y 0\n"
                      "mov x, ~ y\nmov osr, :: isr\nnop side 1\nnop[1] sideset zero\n"
                      "nop side_set 1[2]\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    const uint16_t expected[] = {0xE221, 0xE040, 0x0020, 0x0040, 0x00A0,
                                 0xA02A, 0xA0F6, 0xB842, 0xB142, 0xBA42};
    TEST_ASSERT_EQUAL_UINT8(sizeof(expected) / sizeof(expected[0]), p.count);
    TEST_ASSERT_EQUAL_HEX16_ARRAY(expected, p.insns, p.count);
}

static void test_long_lines_and_unterminated_blocks(void)
{
    pio_program_t p;
    char src[512];
    (void)snprintf(src, sizeof(src), ".program t\nnop /*%0300d*/ [2]\n", 1);
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(0xA242U, p.insns[0]);
    (void)snprintf(src, sizeof(src), ".program t\nset x, %0300d\n", 1);
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\nnop\n/*", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\nnop\n% c-sdk {\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(NULL, NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_invalid_sources_are_rejected);
    RUN_TEST(test_pioasm_operator_spacing);
    RUN_TEST(test_long_lines_and_unterminated_blocks);
    RUN_TEST(test_assemble_swd_write_encoding);
    RUN_TEST(test_assemble_swd_read_encoding);
    RUN_TEST(test_jmp_relocated_by_offset);
    RUN_TEST(test_swd_write_clocks_out_lsb_first);
    RUN_TEST(test_swd_read_captures_bits);
    RUN_TEST(test_unknown_mnemonic_reports_line);
    RUN_TEST(test_assemble_irq_rel);
#if PIO_SIM_HAS_RXFIFO_MOV
    RUN_TEST(test_assemble_mov_rxfifo);
    RUN_TEST(test_fifo_putget_maps_to_putget);
#endif
#if PIO_SIM_HAS_WAIT_JMPPIN
    RUN_TEST(test_assemble_wait_jmppin);
#endif
    RUN_TEST(test_assemble_rel_rejected_on_wait_pin);
    RUN_TEST(test_assemble_side_set_count_range);
    RUN_TEST(test_assemble_label_rejects_leading_digit);
    RUN_TEST(test_assemble_duplicate_label_rejected);
    RUN_TEST(test_assemble_pio_version_vs_target);
#if PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_assemble_wait_irq_rel_rejects_prev_next);
#endif
    RUN_TEST(test_select_program_by_name);
    RUN_TEST(test_jmp_conditions);
    RUN_TEST(test_wait_sources);
    RUN_TEST(test_in_out_variants);
    RUN_TEST(test_push_pull_qualifiers);
    RUN_TEST(test_mov_ops_and_set);
    RUN_TEST(test_delay_and_required_sideset);
    RUN_TEST(test_spaced_delay_expression);
    RUN_TEST(test_shift_expression_out_of_range_rejected);
    RUN_TEST(test_expression_overflow_is_defined);
    RUN_TEST(test_numeric_literal_overflow_rejected);
    RUN_TEST(test_expression_deep_nesting_bounded);
    RUN_TEST(test_load_past_instruction_memory_rejected);
    RUN_TEST(test_optional_sideset);
    RUN_TEST(test_public_labels_and_verbatim);
    RUN_TEST(test_hex_comments_and_case);
    RUN_TEST(test_assemble_define);
    RUN_TEST(test_assemble_comments_and_binary);
    RUN_TEST(test_assemble_expressions);
    RUN_TEST(test_assemble_directives_and_apply);
    RUN_TEST(test_clock_div_uses_pioasm_fraction);
#if PIO_SIM_HAS_IRQ_STATUS && PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_mov_status_irq_next_prev_directive);
#endif
    RUN_TEST(test_too_many_tokens_errors);
    RUN_TEST(test_undefined_symbol_errors);
    RUN_TEST(test_load_program_at_origin);
    RUN_TEST(test_reverse_binds_loosest);
    RUN_TEST(test_define_not_leaked_from_other_program);
    RUN_TEST(test_in_status_accepted);
    RUN_TEST(test_load_program_pc_starts_at_offset);
    RUN_TEST(test_irq_absolute);
    RUN_TEST(test_more_dest_src_fields);
    RUN_TEST(test_arity_errors);
    RUN_TEST(test_program_too_long_reports_error);
    RUN_TEST(test_directive_range_errors);
    RUN_TEST(test_instruction_operand_range_errors);
    RUN_TEST(test_too_many_labels_error);
    RUN_TEST(test_symbol_name_too_long_rejected);
    RUN_TEST(test_config_directive_errors);
    RUN_TEST(test_mov_invert_operand_forms);
    RUN_TEST(test_empty_program_body_error);
    RUN_TEST(test_no_instructions_error);
    RUN_TEST(test_operand_errors);
    RUN_TEST(test_sideset_and_delay_errors);
    RUN_TEST(test_unary_minus_precedence);
    RUN_TEST(test_duplicate_define_rejected);
    RUN_TEST(test_label_define_name_collision_rejected);
#if PIO_SIM_HAS_RXFIFO_MOV
    RUN_TEST(test_rxfifo_index_out_of_range_rejected);
#endif
    RUN_TEST(test_error_parity_directives);
#if PIO_SIM_PIO_VERSION >= 1
    RUN_TEST(test_error_parity_v1);
#endif
    RUN_TEST(test_unsupported_operands_are_diagnosed);
    RUN_TEST(test_public_symbol_spellings);
    RUN_TEST(test_line_comment_hides_block_comment_marker);
    RUN_TEST(test_lang_opt_ignored_and_unknown_directive_rejected);
    RUN_TEST(test_define_forward_label_reference);
    RUN_TEST(test_define_forward_define_reference);
    RUN_TEST(test_define_lazy_undefined_and_cycle);
    RUN_TEST(test_over_long_line_is_one_logical_line);
    RUN_TEST(test_word_and_config_forward_references);
    RUN_TEST(test_forward_define_does_not_shift_labels);
    return UNITY_END();
}
