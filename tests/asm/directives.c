/* SPDX-License-Identifier: MIT */
#include "fixture.h"

#include <stdio.h>
#include <string.h>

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

static void check_clock_div(const char *literal, uint16_t integer, uint8_t fraction)
{
    char source[96];
    (void)snprintf(source, sizeof source, ".program s\n.clock_div %s\nnop\n", literal);
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(source, NULL, &p), literal);
    pio_sm_config fresh;
    TEST_ASSERT_TRUE(pio_asm_get_program_config(&p, 0, &fresh));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(integer, fresh.clkdiv_int, literal);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(fraction, fresh.clkdiv_frac, literal);

    pio_sm_config existing = pio_get_default_sm_config();
    sm_config_set_clkdiv_int_frac(&existing, 8, 128);
    pio_sim_sm_set_config(&pio, 0, &existing);
    pio_asm_apply_program_config(&pio, 0, &p);
    pio_sm_config applied = pio_sim_sm_get_config(&pio, 0);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(integer, applied.clkdiv_int, literal);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(fraction, applied.clkdiv_frac, literal);
}

static void test_clock_div_uses_pioasm_fraction(void)
{
    check_clock_div("2.502", 2, 128);
    /* Just below and above the rounding threshold for the first 1/256 step. */
    check_clock_div("1.0039061903953552", 1, 0);
    check_clock_div("1.0039061903953553", 1, 1);
}

static void test_clock_div_checks_single_precision_limits(void)
{
    check_clock_div("0.99999999", 1, 0);
    check_clock_div("65535.9980468749999", 65535, 255);
    pio_program_t p;
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program s\n.clock_div 0.9999999701976776\nnop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program s\n.clock_div 65535.998046875\nnop\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program s\n.clock_div 65536\nnop\n", NULL, &p));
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

static void test_autopush_accepts_ordinary_fifo_modes(void)
{
    static const struct {
        const char *name;
        pio_fifo_join_t join;
    } cases[] = {{"txrx", PIO_FIFO_JOIN_NONE}, {"tx", PIO_FIFO_JOIN_TX}, {"rx", PIO_FIFO_JOIN_RX}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char src[128];
        (void)snprintf(src, sizeof(src), ".program f\n.in 32 auto 1\n.fifo %s\nin pins, 1\n",
                       cases[i].name);
        pio_program_t p;
        pio_sm_config c;
        TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
        TEST_ASSERT_TRUE(pio_asm_get_program_config(&p, 0, &c));
        TEST_ASSERT_TRUE(c.autopush);
        TEST_ASSERT_EQUAL_INT(cases[i].join, c.fifo_join);
        TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 0, 0, &c));
    }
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

static void test_indexed_fifo_rejects_autopush_in_either_order(void)
{
    static const char *const modes[] = {"txput", "txget", "putget"};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        char src[128];
        pio_program_t p;
        (void)snprintf(src, sizeof(src), ".program f\n.fifo %s\n.in 32 right auto 1\nnop\n",
                       modes[i]);
        TEST_ASSERT_FALSE_MESSAGE(pio_asm_assemble(src, NULL, &p), src);
        TEST_ASSERT_EQUAL_INT(3, p.error_line);
        TEST_ASSERT_NOT_NULL(strstr(p.error, "autopush"));
        (void)snprintf(src, sizeof(src), ".program f\n.in 32 auto\n.fifo %s\nnop\n", modes[i]);
        TEST_ASSERT_FALSE_MESSAGE(pio_asm_assemble(src, NULL, &p), src);
        TEST_ASSERT_EQUAL_INT(2, p.error_line);
    }
}

static void test_fifo_compatibility_uses_final_directives(void)
{
    pio_program_t p;
    pio_sm_config c;
    const char *manual = ".program f\n.fifo putget\n.in 32 auto\n.in 32 manual\n"
                         ".out 4 left auto 8\nmov rxfifo[y], isr\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(manual, NULL, &p), p.error);
    TEST_ASSERT_TRUE(pio_asm_get_program_config(&p, 0, &c));
    TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 0, 0, &c));
    TEST_ASSERT_FALSE(c.autopush);
    TEST_ASSERT_TRUE(c.autopull);

    const char *joined = ".program f\n.in 32 auto\n.fifo txput\n.fifo rx\npush\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(joined, NULL, &p), p.error);
    TEST_ASSERT_TRUE(pio_asm_get_program_config(&p, 0, &c));
    TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 0, 0, &c));
    TEST_ASSERT_TRUE(c.autopush);
    TEST_ASSERT_EQUAL_INT(PIO_FIFO_JOIN_RX, c.fifo_join);
}
#endif

static void test_raw_words_share_instruction_slots_and_wrap_addresses(void)
{
    const char *src = ".program skipped\n.word 0xffff\n"
                      ".program mixed\n.word last\n.wrap_target\n"
                      "public loop: nop\nlast:\n.word 0xe021\n.wrap\n"
                      ".program next_program\n.word 0xffff\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, "mixed", &p), p.error);
    const uint16_t words[] = {2, pio_sim_encode_nop(), 0xe021};
    TEST_ASSERT_EQUAL_UINT8(3, p.count);
    TEST_ASSERT_EQUAL_HEX16_ARRAY(words, p.insns, 3);
    TEST_ASSERT_EQUAL_UINT8(1, p.wrap_bottom);
    TEST_ASSERT_EQUAL_UINT8(2, p.wrap_top);
    TEST_ASSERT_EQUAL_UINT8(1, p.public_count);
    TEST_ASSERT_EQUAL_UINT8(1, p.public_labels[0].index);
}

static void test_mixed_program_fills_exactly_32_slots(void)
{
    char src[512];
    int used = snprintf(src, sizeof(src), ".program full\n");
    for (unsigned i = 0; i < 16U; i++) {
        used += snprintf(src + used, sizeof(src) - (size_t)used, "nop\n.word 0x1234\n");
    }
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(32, p.count);
    TEST_ASSERT_EQUAL_HEX16(0x1234, p.insns[31]);
    (void)snprintf(src + used, sizeof(src) - (size_t)used, ".word 0\n");
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_EQUAL_INT(34, p.error_line);
    TEST_ASSERT_NOT_NULL(strstr(p.error, "exceeds"));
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

static void test_comment_on_next_program_does_not_affect_selected_program(void)
{
    const char *source = ".program first\n.wrap_target\nnop\n.wrap\n"
                         ".program second /* a comment\nspanning lines */\nset y, 2\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(source, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(1, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_nop(), p.insns[0]);
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(source, "second", &p), p.error);
    TEST_ASSERT_EQUAL_UINT8(1, p.count);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 2), p.insns[0]);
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_autopush_accepts_ordinary_fifo_modes);
#if PIO_SIM_HAS_RXFIFO_MOV
    RUN_TEST(test_fifo_putget_maps_to_putget);
    RUN_TEST(test_indexed_fifo_rejects_autopush_in_either_order);
    RUN_TEST(test_fifo_compatibility_uses_final_directives);
#endif
    RUN_TEST(test_assemble_side_set_count_range);
    RUN_TEST(test_assemble_pio_version_vs_target);
    RUN_TEST(test_public_labels_and_verbatim);
    RUN_TEST(test_hex_comments_and_case);
    RUN_TEST(test_assemble_comments_and_binary);
    RUN_TEST(test_assemble_directives_and_apply);
    RUN_TEST(test_clock_div_uses_pioasm_fraction);
    RUN_TEST(test_clock_div_checks_single_precision_limits);
#if PIO_SIM_HAS_IRQ_STATUS && PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_mov_status_irq_next_prev_directive);
#endif
    RUN_TEST(test_load_program_at_origin);
    RUN_TEST(test_load_program_pc_starts_at_offset);
    RUN_TEST(test_raw_words_share_instruction_slots_and_wrap_addresses);
    RUN_TEST(test_mixed_program_fills_exactly_32_slots);
    RUN_TEST(test_public_symbol_spellings);
    RUN_TEST(test_line_comment_hides_block_comment_marker);
    RUN_TEST(test_comment_on_next_program_does_not_affect_selected_program);
    RUN_TEST(test_lang_opt_ignored_and_unknown_directive_rejected);
    return UNITY_END();
}
