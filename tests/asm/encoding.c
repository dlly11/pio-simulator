/* SPDX-License-Identifier: MIT */
#include "fixture.h"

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

static void test_jmp_relocated_by_offset(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(SWD_WRITE, NULL, &p));
    /* Load at offset 10: the jmp's bitloop target (index 3) must become 13. */
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 10, &p));
    uint16_t jmp = pio.insn[10 + 4];
    TEST_ASSERT_EQUAL_UINT8(13U, (uint8_t)(jmp & 0x1FU));
}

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

/* MOV accepts both `~` and `!` for the invert operator. */
static void test_mov_invert_operand_forms(void)
{
    pio_program_t p;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program a\n mov x, ~y\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(PIO_DST_X, PIO_MOV_INVERT, PIO_SRC_Y), p.insns[0]);
    TEST_ASSERT_TRUE(pio_asm_assemble(".program a\n mov x, !y\n", NULL, &p));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_mov(PIO_DST_X, PIO_MOV_INVERT, PIO_SRC_Y), p.insns[0]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_assemble_swd_write_encoding);
    RUN_TEST(test_assemble_swd_read_encoding);
    RUN_TEST(test_jmp_relocated_by_offset);
    RUN_TEST(test_swd_write_clocks_out_lsb_first);
    RUN_TEST(test_swd_read_captures_bits);
    RUN_TEST(test_assemble_irq_rel);
#if PIO_SIM_HAS_RXFIFO_MOV
    RUN_TEST(test_assemble_mov_rxfifo);
#endif
#if PIO_SIM_HAS_WAIT_JMPPIN
    RUN_TEST(test_assemble_wait_jmppin);
#endif
    RUN_TEST(test_select_program_by_name);
    RUN_TEST(test_jmp_conditions);
    RUN_TEST(test_wait_sources);
    RUN_TEST(test_in_out_variants);
    RUN_TEST(test_push_pull_qualifiers);
    RUN_TEST(test_mov_ops_and_set);
    RUN_TEST(test_delay_and_required_sideset);
    RUN_TEST(test_optional_sideset);
    RUN_TEST(test_in_status_accepted);
    RUN_TEST(test_irq_absolute);
    RUN_TEST(test_more_dest_src_fields);
    RUN_TEST(test_mov_invert_operand_forms);
    return UNITY_END();
}
