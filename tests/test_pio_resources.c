/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

#include <stdio.h>
#include <string.h>

static pio_sim_t pio;
static pio_program_t program;

void setUp(void)
{
    pio_sim_init(&pio);
    TEST_ASSERT_TRUE(pio_asm_assemble(
        ".program t\n.out 1 left auto 8\nagain: out pins, 1\njmp again\n", NULL, &program));
}

void tearDown(void) {}

static void test_claims_are_per_block_and_all_or_nothing(void)
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    TEST_ASSERT_NULL(pio_chip_pio(&chip, PIO_SIM_NUM_PIO));
    TEST_ASSERT_TRUE(pio_sim_claim_sm_mask(&pio, 5));
    TEST_ASSERT_FALSE(pio_sim_claim_sm_mask(&pio, 3));
    TEST_ASSERT_FALSE(pio_sim_claim_sm_mask(&pio, 16));
    TEST_ASSERT_FALSE(pio_sim_sm_claim(&pio, 4));
    TEST_ASSERT_FALSE(pio_sim_sm_claim(&pio, 0));
    TEST_ASSERT_EQUAL_INT(1, pio_sim_claim_unused_sm(&pio));
    TEST_ASSERT_EQUAL_INT(3, pio_sim_claim_unused_sm(&pio));
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_claim_unused_sm(&pio));
    TEST_ASSERT_TRUE(pio_sim_sm_unclaim(&pio, 2));
    TEST_ASSERT_FALSE(pio_sim_sm_unclaim(&pio, 2));
    TEST_ASSERT_EQUAL_INT(2, pio_sim_claim_unused_sm(&pio));
    TEST_ASSERT_EQUAL_INT(0, pio_sim_claim_unused_sm(pio_chip_pio(&chip, 0)));
    TEST_ASSERT_EQUAL_INT(0, pio_sim_claim_unused_sm(pio_chip_pio(&chip, 1)));
}

static void test_relocation_and_reuse(void)
{
    TEST_ASSERT_TRUE(pio_sim_can_add_program(&pio, &program));
    TEST_ASSERT_EQUAL_INT(30, pio_sim_add_program(&pio, &program));
    TEST_ASSERT_EQUAL_INT(28, pio_sim_add_program(&pio, &program));
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program_at_offset(&pio, &program, 29));
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program_at_offset(&pio, &program, 31));
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 30), pio.insn[31]);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 28), pio.insn[29]);
    TEST_ASSERT_FALSE(pio_sim_remove_program(&pio, &program, 29));
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 30));
    TEST_ASSERT_FALSE(pio_sim_remove_program(&pio, &program, 30));
    TEST_ASSERT_EQUAL_INT(30, pio_sim_add_program(&pio, &program));
    uint16_t nop = pio_sim_encode_nop();
    pio_sim_load(&pio, 31, &nop, 1);
    TEST_ASSERT_FALSE(pio_sim_remove_program(&pio, &program, 30));
    TEST_ASSERT_FALSE(pio_sim_can_add_program_at_offset(&pio, &program, 30));
    pio_sim_clear_instruction_memory(&pio);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 31), pio.insn[31]);
    TEST_ASSERT_TRUE(pio_sim_can_add_program_at_offset(&pio, &program, 30));
}

static void test_fixed_origin_and_full_memory(void)
{
    program.has_origin = true;
    program.origin = 3;
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program_at_offset(&pio, &program, 2));
    TEST_ASSERT_EQUAL_INT(3, pio_sim_add_program(&pio, &program));
    TEST_ASSERT_FALSE(pio_sim_can_add_program(&pio, &program));
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program(&pio, &program));
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 3));
    program.has_origin = false;
    program.count = 32;
    program.wrap_top = 31;
    TEST_ASSERT_EQUAL_INT(0, pio_sim_add_program(&pio, &program));
    TEST_ASSERT_FALSE(pio_sim_can_add_program(&pio, &program));
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 0));
    program.count = UINT8_MAX;
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program(&pio, &program));
    TEST_ASSERT_FALSE(pio_asm_load_program(&pio, 0, 0, &program));
}

static void test_config_from_program(void)
{
    pio_sm_config c;
    TEST_ASSERT_TRUE(pio_asm_get_program_config(&program, 30, &c));
    TEST_ASSERT_EQUAL_UINT8(30, c.wrap_bottom);
    TEST_ASSERT_EQUAL_UINT8(31, c.wrap_top);
    TEST_ASSERT_TRUE(c.autopull);
    TEST_ASSERT_EQUAL_UINT8(8, c.pull_thresh);
    TEST_ASSERT_EQUAL_INT(PIO_SHIFT_LEFT, c.out_dir);
    TEST_ASSERT_FALSE(pio_asm_get_program_config(&program, 31, &c));
    TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 0, 30, &c));
    pio_sim_sm_set_status_value(&pio, 0, 9);
    pio_asm_apply_program_config(&pio, 0, &program);
    TEST_ASSERT_TRUE(pio_sim_sm_get_status_value(&pio, 0, NULL));
    TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 0, 30, NULL));
    TEST_ASSERT_FALSE(pio_sim_sm_get_status_value(&pio, 0, NULL));
}

static void test_failed_install_preserves_machine_and_instruction_memory(void)
{
    /* The assembler accepts this STATUS_N, but neither target can use it. */
    pio_program_t invalid;
    TEST_ASSERT_TRUE(pio_asm_assemble(".program invalid\n.mov_status txfifo < 31\nmov x, status\n",
                                      NULL, &invalid));
    TEST_ASSERT_TRUE(pio_sim_sm_claim(&pio, 1));
    TEST_ASSERT_EQUAL_INT(30, pio_sim_add_program(&pio, &program));
    pio_sim_sm_set_pc(&pio, 1, 30);
    pio_sim_sm_set_enabled(&pio, 1, true);
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 1, 123));
    uint16_t original = pio.insn[29];
    for (unsigned i = 0; i <= PIO_SIM_INSN_COUNT; i++) {
        TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program_and_init_sm(&pio, 1, &invalid));
        TEST_ASSERT_TRUE(pio_sim_can_add_program_at_offset(&pio, &invalid, 29));
    }
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program_and_init_sm(&pio, PIO_SIM_NUM_SM, &program));
    TEST_ASSERT_EQUAL_HEX16(original, pio.insn[29]);
    TEST_ASSERT_TRUE(pio_sim_sm_is_enabled(&pio, 1));
    TEST_ASSERT_EQUAL_UINT8(30, pio_sim_sm_get_pc(&pio, 1));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(&pio, 1));

    TEST_ASSERT_EQUAL_INT(28, pio_sim_add_program_and_init_sm(&pio, 1, &program));
    TEST_ASSERT_TRUE(pio_sim_sm_is_claimed(&pio, 1));
    TEST_ASSERT_FALSE(pio_sim_sm_is_enabled(&pio, 1));
    TEST_ASSERT_EQUAL_UINT8(28, pio_sim_sm_get_pc(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_sm_is_tx_fifo_empty(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_sm_get_config(&pio, 1).autopull);
    TEST_ASSERT_EQUAL_HEX16(pio_sim_encode_jmp(PIO_COND_ALWAYS, 28), pio.insn[29]);
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 28));
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 30));
}

static void test_install_at_origin_does_not_overwrite_existing_program(void)
{
    program.has_origin = true;
    program.origin = 0;
    TEST_ASSERT_EQUAL_INT(0, pio_sim_add_program_and_init_sm(&pio, 0, &program));
    TEST_ASSERT_FALSE(pio_sim_sm_is_claimed(&pio, 0));
    pio_sim_sm_set_pc(&pio, 1, 7);
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program_and_init_sm(&pio, 1, &program));
    TEST_ASSERT_EQUAL_UINT8(7, pio_sim_sm_get_pc(&pio, 1));
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 0));
}

static void test_validation_precedes_side_effects(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 0, 17, &c));
    TEST_ASSERT_TRUE(pio_sim_sm_put(&pio, 0, 7));
    TEST_ASSERT_FALSE(pio_sim_sm_try_init(&pio, 4, 8, &c));
    TEST_ASSERT_FALSE(pio_sim_sm_try_init(&pio, 0, 32, &c));
    TEST_ASSERT_FALSE(pio_asm_load_program(&pio, 4, 0, &program));
    c.set_count = 6;
    TEST_ASSERT_FALSE(pio_sim_sm_try_init(&pio, 0, 8, &c));
    c.set_count = 5;
    c.clkdiv_int = 0;
    c.clkdiv_frac = 1;
    TEST_ASSERT_FALSE(pio_sim_sm_try_init(&pio, 0, 8, &c));
    c.clkdiv_frac = 0;
    c.status_sel = PIO_STATUS_IRQ_SET;
    TEST_ASSERT_EQUAL_INT(PIO_SIM_PIO_VERSION, pio_sim_sm_config_is_valid(&c));
    c.status_n = 8;
    TEST_ASSERT_FALSE(pio_sim_sm_config_is_valid(&c));
    TEST_ASSERT_EQUAL_UINT8(17, pio_sim_sm_get_pc(&pio, 0));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_tx_fifo_level(&pio, 0));
}

static void test_pin_base_setters_preserve_counts(void)
{
    pio_sm_config config = pio_get_default_sm_config();
    sm_config_set_set_pins(&config, 0, 2);
    sm_config_set_out_pins(&config, 0, 8);
    sm_config_set_set_pin_base(&config, 5);
    sm_config_set_out_pin_base(&config, 7);
    sm_config_set_in_pin_base(&config, 15);
    TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 1, 0, &config));
    pio_sm_config saved = pio_sim_sm_get_config(&pio, 1);
    TEST_ASSERT_EQUAL_UINT8(5, saved.set_base);
    TEST_ASSERT_EQUAL_UINT8(2, saved.set_count);
    TEST_ASSERT_EQUAL_UINT8(7, saved.out_base);
    TEST_ASSERT_EQUAL_UINT8(8, saved.out_count);
    TEST_ASSERT_EQUAL_UINT8(15, saved.in_base);
    TEST_ASSERT_EQUAL_UINT8(32, saved.in_count);
}

static void test_read_null_keeps_queued_word(void)
{
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_push(false, true));
    TEST_ASSERT_FALSE(pio_sim_sm_get(&pio, 0, NULL));
    TEST_ASSERT_EQUAL_UINT8(1, pio_sim_sm_get_rx_fifo_level(&pio, 0));
}

#if PIO_SIM_HAS_GPIO_BASE
static void test_gpio_ranges_are_checked_before_loading(void)
{
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nwait gpio 15\nwait gpio 32\n", NULL, &program));
    TEST_ASSERT_FALSE(pio_asm_assemble(".program p\nwait gpio 47\nwait gpio 0\n", NULL, &program));
    TEST_ASSERT_TRUE(
        pio_asm_assemble(".program p\n.pio_version 1\nwait gpio 40\nwait 0 gpio 47 [3]\n"
                         "wait pin 17\nwait irq 2\njmp 0\n",
                         NULL, &program));
    TEST_ASSERT_EQUAL_UINT8(4, program.used_gpio_ranges);
    TEST_ASSERT_EQUAL_HEX16(0x2088, program.insns[0]);
    TEST_ASSERT_FALSE(pio_sim_can_add_program(&pio, &program));
    TEST_ASSERT_FALSE(pio_asm_load_program(&pio, 0, 3, &program));
    TEST_ASSERT_FALSE(pio_sim_try_set_gpio_base(&pio, 8));
    TEST_ASSERT_TRUE(pio_sim_try_set_gpio_base(&pio, 16));
    TEST_ASSERT_EQUAL_INT(3, pio_sim_add_program_at_offset(&pio, &program, 3));
    const uint16_t expected[] = {0x2098, 0x231f, 0x20b1, 0x20c2, 0x0003};
    TEST_ASSERT_EQUAL_HEX16_ARRAY(expected, &pio.insn[3], 5);
    TEST_ASSERT_FALSE(pio_sim_try_set_gpio_base(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 3));
    TEST_ASSERT_TRUE(pio_asm_assemble(".program p\nwait gpio 2\n", NULL, &program));
    TEST_ASSERT_FALSE(pio_sim_can_add_program_at_offset(&pio, &program, 3));
    TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program(&pio, &program));
    TEST_ASSERT_FALSE(pio_asm_load_program_at_origin(&pio, 0, &program));
    TEST_ASSERT_TRUE(pio_sim_try_set_gpio_base(&pio, 0));
    TEST_ASSERT_TRUE(pio_asm_load_program_at_origin(&pio, 0, &program));
}
#endif

static void check_wait_gpio(unsigned base, unsigned pin, unsigned level)
{
    pio_sim_init(&pio);
#if PIO_SIM_HAS_GPIO_BASE
    TEST_ASSERT_TRUE(pio_sim_try_set_gpio_base(&pio, (uint8_t)base));
#endif
    char source[96];
    (void)snprintf(source, sizeof(source), ".program p\nwait %u gpio %u [2]\nset x, 9\njmp 0\n",
                   level, pin);
    bool assembled = pio_asm_assemble(source, NULL, &program);
    if (pin >= PIO_SIM_NUM_PINS) {
        TEST_ASSERT_FALSE_MESSAGE(assembled, source);
        return;
    }
    TEST_ASSERT_TRUE_MESSAGE(assembled, source);
    TEST_ASSERT_EQUAL_UINT8(1U << (pin / 16U), program.used_gpio_ranges);
    if (pin < base || pin >= base + PIO_SIM_PIN_WINDOW) {
        TEST_ASSERT_FALSE(pio_asm_load_program(&pio, 0, 4, &program));
        TEST_ASSERT_EQUAL_INT(-1, pio_sim_add_program_and_init_sm(&pio, 0, &program));
        TEST_ASSERT_FALSE(pio_sim_can_add_program_at_offset(&pio, &program, 4));
        return;
    }

    TEST_ASSERT_TRUE_MESSAGE(pio_asm_load_program(&pio, 0, 4, &program), source);
    TEST_ASSERT_EQUAL_HEX16(0x2200U | (level << 7U) | (pin - base), pio.insn[4]);
    TEST_ASSERT_EQUAL_HEX16(4, pio.insn[6]);
    char text[128], expected[64];
    TEST_ASSERT_TRUE(pio_sim_disassemble(pio.insn[4], NULL, text, sizeof(text)));
    (void)snprintf(expected, sizeof(expected), "wait %u gpio %u [2]", level, pin - base);
    TEST_ASSERT_EQUAL_STRING(expected, text);

    /* Every other pin already satisfies the wait, including any possible alias. */
    for (uint8_t i = 0; i < PIO_SIM_NUM_PINS; i++) {
        pio_sim_set_pin(&pio, i, i == pin ? level == 0U : level != 0U);
    }
    pio_sim_sync_settle(&pio);
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_run(&pio, 5);
    TEST_ASSERT_TRUE_MESSAGE(pio_sim_sm_is_stalled(&pio, 0), source);
    TEST_ASSERT_TRUE(pio_sim_describe_stall(&pio, 0, text, sizeof(text)));
    (void)snprintf(expected, sizeof(expected), "wait %u gpio %u [2]", level, pin);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, expected), text);
    pio_sim_set_pin(&pio, (uint8_t)pin, level != 0U);
    pio_sim_sync_settle(&pio);
    pio_sim_run(&pio, 4);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(9, pio_sim_sm_get_x(&pio, 0), source);
    pio_sim_sm_set_enabled(&pio, 0, false);
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 4));
#if PIO_SIM_HAS_GPIO_BASE
    if (base != 0U && pin < PIO_SIM_PIN_WINDOW) {
        TEST_ASSERT_TRUE(pio_sim_try_set_gpio_base(&pio, 0));
        TEST_ASSERT_EQUAL_INT(4, pio_sim_add_program_at_offset(&pio, &program, 4));
        TEST_ASSERT_EQUAL_HEX16(0x2200U | (level << 7U) | pin, pio.insn[4]);
    }
#endif
}

static void test_wait_gpio_across_all_windows_and_polarities(void)
{
    for (unsigned base = 0; base + PIO_SIM_PIN_WINDOW <= PIO_SIM_NUM_PINS; base += 16U) {
        for (unsigned pin = 0; pin < 50U; pin++) {
            check_wait_gpio(base, pin, 0);
            check_wait_gpio(base, pin, 1);
        }
    }
}

#if PIO_SIM_HAS_RXFIFO_MOV
static void test_checked_rx_slot_access(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    uint32_t result = 41;
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_get(&pio, 0, 0, &result));
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_put(&pio, 0, 0, 42));
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX_GET);
    TEST_ASSERT_TRUE(pio_sim_sm_try_init(&pio, 0, 0, &c));
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_full(&pio, 0));
    TEST_ASSERT_TRUE(pio_sim_sm_is_rx_fifo_empty(&pio, 0));
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_put(&pio, 0, 4, 123));
    TEST_ASSERT_TRUE(pio_sim_sm_rxfifo_try_put(&pio, 0, 3, 42));
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_get(&pio, 0, 3, &result));
    TEST_ASSERT_EQUAL_UINT32(41, result);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_mov_from_rxfifo(3));
    TEST_ASSERT_EQUAL_UINT32(42, pio_sim_sm_get_osr(&pio, 0));

    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX_PUT);
    pio_sim_sm_set_config(&pio, 0, &c);
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_mov(PIO_MOV_DST_ISR, PIO_MOV_NONE, PIO_SRC_OSR));
    pio_sim_sm_exec(&pio, 0, pio_sim_encode_mov_to_rxfifo(1));
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_put(&pio, 0, 1, 9));
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_get(&pio, 0, 1, NULL));
    TEST_ASSERT_TRUE(pio_sim_sm_rxfifo_try_get(&pio, 0, 1, &result));
    TEST_ASSERT_EQUAL_UINT32(42, result);

    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX_PUTGET);
    pio_sim_sm_set_config(&pio, 0, &c);
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_get(&pio, 0, 1, &result));
    TEST_ASSERT_FALSE(pio_sim_sm_rxfifo_try_put(&pio, 0, 1, 9));
    sm_config_set_in_shift(&c, true, true, 32);
    TEST_ASSERT_FALSE(pio_sim_sm_config_is_valid(&c));
}

static void test_checked_fifo_status_depth(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_mov_status(&c, PIO_STATUS_RX_LEVEL, 8);
    TEST_ASSERT_FALSE(pio_sim_sm_config_is_valid(&c));
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    TEST_ASSERT_TRUE(pio_sim_sm_config_is_valid(&c));
    sm_config_set_mov_status(&c, PIO_STATUS_TX_LEVEL, 1);
    TEST_ASSERT_FALSE(pio_sim_sm_config_is_valid(&c));
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    TEST_ASSERT_TRUE(pio_sim_sm_config_is_valid(&c));
    sm_config_set_mov_status(&c, PIO_STATUS_TX_LEVEL, 9);
    TEST_ASSERT_FALSE(pio_sim_sm_config_is_valid(&c));
}
#endif

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pin_base_setters_preserve_counts);
    RUN_TEST(test_read_null_keeps_queued_word);
#if PIO_SIM_HAS_GPIO_BASE
    RUN_TEST(test_gpio_ranges_are_checked_before_loading);
#endif
    RUN_TEST(test_wait_gpio_across_all_windows_and_polarities);
#if PIO_SIM_HAS_RXFIFO_MOV
    RUN_TEST(test_checked_rx_slot_access);
    RUN_TEST(test_checked_fifo_status_depth);
#endif
    RUN_TEST(test_claims_are_per_block_and_all_or_nothing);
    RUN_TEST(test_relocation_and_reuse);
    RUN_TEST(test_fixed_origin_and_full_memory);
    RUN_TEST(test_config_from_program);
    RUN_TEST(test_failed_install_preserves_machine_and_instruction_memory);
    RUN_TEST(test_install_at_origin_does_not_overwrite_existing_program);
    RUN_TEST(test_validation_precedes_side_effects);
    return UNITY_END();
}
