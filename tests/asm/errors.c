/* SPDX-License-Identifier: MIT */
#include "fixture.h"
#include "invalid_cases.h"

#include <stdio.h>
#include <string.h>

static void test_unknown_mnemonic_reports_line(void)
{
    pio_program_t p;
    const char *bad = ".program t\n"
                      "    set x, 1\n"
                      "    frobnicate y\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(bad, NULL, &p));
    TEST_ASSERT_EQUAL_INT(3, p.error_line);
}

static void test_assemble_rel_rejected_on_wait_pin(void)
{
    pio_program_t p;
    const char *bad = ".program t\n"
                      "    wait 1 pin 0 rel\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(bad, NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
}

static void test_assemble_label_rejects_leading_digit(void)
{
    pio_program_t p;
    const char *bad = ".program t\n"
                      "3foo:\n"
                      "    nop\n";
    TEST_ASSERT_FALSE(pio_asm_assemble(bad, NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
}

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

#if PIO_SIM_HAS_IRQ_PREVNEXT
/* WAIT IRQ and IRQ share the same two bits for rel, prev and next. */
static void test_assemble_wait_irq_rel_rejects_prev_next(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 irq prev 2 rel\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
}
#endif

/* Loading a program at an offset where it would not fit in the 32-word
 * instruction memory is rejected rather than corrupting the wrap window / PC. */
static void test_load_past_instruction_memory_rejected(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program p\n set x, 1\n set y, 2\n set x, 3\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_load_program(&pio, 0, 30, &p)); /* 30 + 3 > 32 */
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 29, &p));  /* 29 + 3 == 32, fits */
}

static void test_too_many_tokens_errors(void)
{
    /* JMP and a 31-token expression fill the line's 32 token slots. */
    char src[128] = ".program t\njmp 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0"
                    " + 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0";
    pio_program_t p;
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    size_t end = strlen(src);
    (void)snprintf(src + end, sizeof(src) - end, " [1]\n");
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_EQUAL_INT(2, p.error_line);
    TEST_ASSERT_NOT_NULL(strstr(p.error, "too many tokens"));
}

/* An undefined symbol in an operand is still an error (not silently zero). */
static void test_undefined_symbol_errors(void)
{
    pio_program_t p;
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    set x, NOPE\n", NULL, &p));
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
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 pin 32\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.pio_version 0\nwait 1 gpio 32\n", NULL, &p));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\nwait 1 gpio 48\n", NULL, &p));
    /* wait irq index is only 3-bit; 8 would corrupt the mode bits. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 irq 8\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "irq index") != NULL);
    /* irq instruction index is likewise 3-bit. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    irq 8\n", NULL, &p));
    TEST_ASSERT_TRUE(strstr(p.error, "irq index") != NULL);
    /* Numeric .pio_version is only 0 or 1. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.pio_version 2\n    nop\n", NULL, &p));
#if PIO_SIM_HAS_WAIT_JMPPIN
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n    wait 1 jmppin + 4\n", NULL, &p));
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

static void test_symbol_name_too_long_rejected(void)
{
    pio_program_t p;
    char name[PIO_ASM_NAME_LEN];
    (void)memset(name, 'A', sizeof(name) - 1U);
    name[sizeof(name) - 1U] = '\0';
    char src[256];

    (void)snprintf(src, sizeof(src), ".program t\n.define %s 5\nset x, %s\n", name, name);
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_set(PIO_DST_X, 5), p.insns[0]);

    /* One extra character must not alias the existing symbol. */
    (void)snprintf(src, sizeof(src), ".program t\n.define %s 5\nset x, %sB\n", name, name);
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_EQUAL_INT(3, p.error_line);

    (void)snprintf(src, sizeof(src), ".program t\n.define %sB 5\nnop\n", name);
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_NOT_NULL(strstr(p.error, "define name too long"));

    (void)snprintf(src, sizeof(src), ".program %s\npublic %s : nop\njmp %s\n", name, name, name);
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble(src, NULL, &p), p.error);
    TEST_ASSERT_EQUAL_STRING(name, p.name);
    TEST_ASSERT_EQUAL_STRING(name, p.public_labels[0].name);
    (void)snprintf(src, sizeof(src), ".program t\n%sB: nop\n", name);
    TEST_ASSERT_FALSE(pio_asm_assemble(src, NULL, &p));
    TEST_ASSERT_NOT_NULL(strstr(p.error, "label name too long"));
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
    TEST_ASSERT_FALSE(
        pio_asm_assemble(".program t\nnop\n.wrap_target\n\n.program other\nnop\n", NULL, &p));
    TEST_ASSERT_EQUAL_INT(3, p.error_line);
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.wrap_target\n    nop\n.wrap\n", NULL, &p), p.error);

    /* .mov_status requires the positional `<` marker for a FIFO level. */
    TEST_ASSERT_FALSE(pio_asm_assemble(".program t\n.mov_status txfifo 4\n    nop\n", NULL, &p));
    TEST_ASSERT_TRUE_MESSAGE(
        pio_asm_assemble(".program t\n.mov_status txfifo < 4\n    nop\n", NULL, &p), p.error);

    /* The public label table holds eight entries. */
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
    /* JMPPIN has a two-bit offset. */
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

static void test_misplaced_commas_are_rejected(void)
{
    static const char *const lines[] = {
        "jmp, !x 0",
        "jmp, x-- 0",
        "jmp x, != y 0",
        "jmp pin 0, + 0",
        "jmp, 0, [1]",
        "set x,, 0",
        "set x,",
        ",nop",
        "in pins 1, side 0",
        "mov x !, y",
        "wait irq 2, rel",
        "wait, pin 3",
        "irq, 0",
        "push, block",
        ".word, 0",
        ".define Foo, 1",
        ".define Foo (1, 2)",
#if PIO_SIM_HAS_IRQ_PREVNEXT
        "wait irq, prev 2",
        "wait 1 irq, next 2",
        "wait jmppin, + 1",
#endif
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        char src[128];
        pio_program_t p;
        (void)snprintf(src, sizeof(src), ".program t\n.side_set 1 opt\n%s\nnop\n", lines[i]);
        TEST_ASSERT_FALSE_MESSAGE(pio_asm_assemble(src, NULL, &p), src);
        TEST_ASSERT_EQUAL_INT_MESSAGE(3, p.error_line, src);
    }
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
    RUN_TEST(test_misplaced_commas_are_rejected);
    RUN_TEST(test_long_lines_and_unterminated_blocks);
    RUN_TEST(test_unknown_mnemonic_reports_line);
    RUN_TEST(test_assemble_rel_rejected_on_wait_pin);
    RUN_TEST(test_assemble_label_rejects_leading_digit);
    RUN_TEST(test_assemble_duplicate_label_rejected);
#if PIO_SIM_HAS_IRQ_PREVNEXT
    RUN_TEST(test_assemble_wait_irq_rel_rejects_prev_next);
#endif
    RUN_TEST(test_load_past_instruction_memory_rejected);
    RUN_TEST(test_too_many_tokens_errors);
    RUN_TEST(test_undefined_symbol_errors);
    RUN_TEST(test_arity_errors);
    RUN_TEST(test_program_too_long_reports_error);
    RUN_TEST(test_directive_range_errors);
    RUN_TEST(test_instruction_operand_range_errors);
    RUN_TEST(test_too_many_labels_error);
    RUN_TEST(test_symbol_name_too_long_rejected);
    RUN_TEST(test_config_directive_errors);
    RUN_TEST(test_empty_program_body_error);
    RUN_TEST(test_no_instructions_error);
    RUN_TEST(test_operand_errors);
    RUN_TEST(test_sideset_and_delay_errors);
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
    return UNITY_END();
}
