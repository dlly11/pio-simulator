/* SPDX-License-Identifier: MIT */
#include "fixture.h"

#include <stdio.h>
#include <string.h>

/* The WS2812 example uses a spaced expression in a delay bracket. */
static void test_spaced_delay_expression(void)
{
    const char *src = ".program d\n"
                      ".define T 4\n"
                      "    nop [T - 1]\n"
                      "    nop [ T - 1 ]\n"
                      "    nop [T-1]\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    uint16_t nop_d3 = (uint16_t)(pio_sim_encode_nop() | (3U << 8)); /* delay 3 */
    TEST_ASSERT_EQUAL_HEX16(nop_d3, p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(nop_d3, p.insns[1]);
    TEST_ASSERT_EQUAL_HEX16(nop_d3, p.insns[2]);
}

static void test_signed_defines_match_inline_expressions(void)
{
    pio_program_t p;
    const char *src = ".program signed_constants\n.define NEG -6\n.define ALIAS NEG\n"
                      "set x, ((NEG / 3) & 31)\nset y, ((-6 / 3) & 31)\n"
                      "set x, ((ALIAS / 3) + 3)\nset y, ((12 / NEG) & 31)\n"
                      "set x, ((NEG >> 30) & 31)\nset y, (((NEG >> 1) / 3) & 31)\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    const uint16_t expected[] = {0xe03e, 0xe05e, 0xe021, 0xe05e, 0xe03f, 0xe05f};
    TEST_ASSERT_EQUAL_UINT8(6, p.count);
    TEST_ASSERT_EQUAL_HEX16_ARRAY(expected, p.insns, 6);
}

static void test_shift_expression_out_of_range_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n.define A 1 << -30\n set x, A\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n set x, (1 << 70)\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n set x, (1 << 32)\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\n set x, (4 >> -1)\n", NULL, &p));
    /* An in-range shift still works. */
    TEST_ASSERT_TRUE(pio_asm_assemble(".program p\n.define A 1 << 4\n set x, A\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 16), p.insns[0]);
}

static void test_expression_overflow_is_defined(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(
        ".program p\n.define A 2777777777 * 3983219825\n set x, (A & 31)\n", NULL, &p));
    TEST_ASSERT_TRUE(
        pio_asm_assemble(".program p\n set x, ((4294967295 * 4294967295) & 31)\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(0xe021, p.insns[0]);
    TEST_ASSERT_TRUE(pio_asm_assemble(".program p\n set x, ((0x80000000 / -1) & 31)\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(0xe020, p.insns[0]);
}

static void test_numeric_literal_overflow_rejected(void)
{
    pio_program_t p;
    /* Masking a value after parsing must not hide a literal wider than 32 bits. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nset x, (4294967296 & 31)\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nset x, (0x100000000 & 31)\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(
        ".program p\nset x, (0b100000000000000000000000000000000 & 31)\n", NULL, &p));

    const char *src = ".program p\n.define A 0xFFFFFFFF\n"
                      ".word (A & 0xffff)\n"
                      ".word (0B11111111111111111111111111111111 & 0xffff)\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EACH_EQUAL_HEX16(UINT16_MAX, p.insns, 2);
}

static void test_invalid_digits_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nset x, 0b102\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nset x, 1a\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nset x, 0x\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nset x, 0b\n", NULL, &p));
}

static void test_leading_zeros_do_not_change_the_literal_width(void)
{
    const char *src = ".program t\n.define A 0b000000000000000000000000000000000000000011\n"
                      ".word (A + 0x0000000000000000000000000000000000000010)\n"
                      ".word 0000000000000000000000000000000000000010\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_UINT16(19, p.insns[0]);
    TEST_ASSERT_EQUAL_UINT16(10, p.insns[1]);
    TEST_ASSERT_FALSE(pio_asm_assemble(
        ".program t\n.word (0x00000000000000000000000000100000000 & 1)\n", NULL, &p));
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

    const char *minus = ".program p\nset x, ("
                        "- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - "
                        "- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - 1)\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(minus, NULL, &p));
    TEST_ASSERT_NOT_NULL(strstr(p.error, "nesting limit"));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nset x, (----1)\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(".program p\nset x, (- - - -1)\n", NULL, &p),
                             p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 1), p.insns[0]);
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

/* A definition can refer to labels on either side of it. */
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

/* Forward references also work across a chain of definitions. */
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

static void test_define_checks_syntax_before_resolving_values(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.define A (1--1)\nnop\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.define A (1 +)\nnop\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.define A 1--1\nset x, A\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);

    /* Unused expressions need no values, even for division and shifts. */
    const char *src = ".program t\n.define Unused (1 / 0)\n.define Shift 1 << 32\n"
                      ".define Used 8 / Denominator\n.define Denominator 2\nset x, Used\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 4), p.insns[0]);
}

static void test_reverse_as_a_right_hand_operand(void)
{
    const char *src = ".program t\n.define N 1 + ::1 << 30\n"
                      "set x, N\nset y, (3 * ::1 << 30)\n";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 3), p.insns[0]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_Y, 6), p.insns[1]);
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pioasm_operator_spacing);
    RUN_TEST(test_spaced_delay_expression);
    RUN_TEST(test_signed_defines_match_inline_expressions);
    RUN_TEST(test_shift_expression_out_of_range_rejected);
    RUN_TEST(test_expression_overflow_is_defined);
    RUN_TEST(test_numeric_literal_overflow_rejected);
    RUN_TEST(test_invalid_digits_rejected);
    RUN_TEST(test_leading_zeros_do_not_change_the_literal_width);
    RUN_TEST(test_expression_deep_nesting_bounded);
    RUN_TEST(test_assemble_define);
    RUN_TEST(test_assemble_expressions);
    RUN_TEST(test_reverse_binds_loosest);
    RUN_TEST(test_define_not_leaked_from_other_program);
    RUN_TEST(test_unary_minus_precedence);
    RUN_TEST(test_define_forward_label_reference);
    RUN_TEST(test_define_forward_define_reference);
    RUN_TEST(test_define_lazy_undefined_and_cycle);
    RUN_TEST(test_define_checks_syntax_before_resolving_values);
    RUN_TEST(test_reverse_as_a_right_hand_operand);
    RUN_TEST(test_over_long_line_is_one_logical_line);
    RUN_TEST(test_word_and_config_forward_references);
    RUN_TEST(test_forward_define_does_not_shift_labels);
    return UNITY_END();
}
