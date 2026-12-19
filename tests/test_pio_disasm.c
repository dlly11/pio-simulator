/* SPDX-License-Identifier: MIT */
#include "pio.h"
#include "unity.h"

#include <stdio.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

static void round_trip(uint16_t word, const pio_sm_config *config, const char *directives)
{
    char text[64];
    TEST_ASSERT_TRUE(pio_sim_disassemble(word, config, text, sizeof(text)));
    const char *fifo = "";
#if PIO_SIM_HAS_RXFIFO_MOV
    /* Indexed MOV and ordinary PUSH need different FIFO layouts. */
    if ((word >> 13U) == PIO_OP_PUSHPULL && (word & PIO_MOV_RXFIFO_BIT) != 0U) {
        fifo = ".fifo putget\n";
    }
#endif
    char src[512];
    (void)snprintf(src, sizeof(src), ".program test\n%s%s%s\n", fifo, directives, text);
    /* pioasm requires each jump target to lie inside the program. */
    uint8_t target = (word >> 13U) == PIO_OP_JMP ? (uint8_t)(word & 31U) : 0U;
    /* A raw NOP also works when side-set is mandatory. */
    const char nop[] = ".word 0xa042\n";
    const size_t width = sizeof(nop) - 1U;
    size_t used = strlen(src);
    TEST_ASSERT_TRUE(used + (width * target) < sizeof(src));
    for (uint8_t i = 0; i < target; i++) {
        (void)memcpy(src + used, nop, width);
        used += width;
    }
    src[used] = '\0';
    pio_program_t p;
    if (!pio_asm_assemble(src, NULL, &p)) {
        (void)printf("0x%04x %s\n", word, p.error);
        TEST_FAIL_MESSAGE(src);
    }
    TEST_ASSERT_EQUAL_UINT8(target + 1U, p.count);
    TEST_ASSERT_EQUAL_HEX16_MESSAGE(word, p.insns[0], src);
}

static void round_trip_all_words(const pio_sm_config *config, const char *directives)
{
    for (uint32_t word = 0; word <= UINT16_MAX; word++) {
        round_trip((uint16_t)word, config, directives);
    }
}

static void test_all_instruction_words_round_trip(void) { round_trip_all_words(NULL, ""); }

static void test_side_set_and_delay_encoders(void)
{
    TEST_ASSERT_EQUAL_HEX16(0xb842, pio_sim_encode_nop() | pio_sim_encode_sideset_opt(1, 1));
    TEST_ASSERT_EQUAL_HEX16(0x1f00, pio_sim_encode_sideset(5, 31));
    TEST_ASSERT_EQUAL_HEX16(0x1f00, pio_sim_encode_sideset_opt(4, 15));
    TEST_ASSERT_EQUAL_HEX16(0x1400, pio_sim_encode_sideset(2, 2) | pio_sim_encode_delay(4));
    TEST_ASSERT_EQUAL_HEX16(0, pio_sim_encode_sideset(0, 1));
    TEST_ASSERT_EQUAL_HEX16(0, pio_sim_encode_sideset(6, 1));
    TEST_ASSERT_EQUAL_HEX16(0, pio_sim_encode_sideset_opt(0, 1));
    TEST_ASSERT_EQUAL_HEX16(0, pio_sim_encode_sideset_opt(5, 1));
}

static void test_side_set_layouts(void)
{
    pio_sm_config c = pio_get_default_sm_config();
    for (uint8_t total = 1; total <= 5; total++) {
        for (uint8_t opt = 0; opt <= 1; opt++) {
            sm_config_set_sideset(&c, total, opt != 0U, false);
            char directives[32];
            (void)snprintf(directives, sizeof(directives), ".side_set %u%s\n", total - opt,
                           opt ? " opt" : "");
            round_trip_all_words(&c, directives);
        }
    }
}

static void test_known_mnemonics_and_bounds(void)
{
    char text[64];
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_sideset(&c, 2, true, false);
    TEST_ASSERT_TRUE(pio_sim_disassemble(0xb842, &c, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("nop side 1", text);
    TEST_ASSERT_TRUE(pio_sim_disassemble(0x8020, NULL, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("push block", text);
    TEST_ASSERT_TRUE(pio_sim_disassemble(0x80a0, NULL, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING("pull block", text);
    TEST_ASSERT_TRUE(pio_sim_disassemble(0xffff, NULL, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING(".word 0xffff", text);
    TEST_ASSERT_FALSE(pio_sim_disassemble(0xa042, NULL, text, 3));
    TEST_ASSERT_FALSE(pio_sim_disassemble(0xa042, NULL, NULL, 0));
    sm_config_set_sideset(&c, 6, true, false);
    TEST_ASSERT_FALSE(pio_sim_disassemble(0xa042, &c, text, sizeof(text)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_all_instruction_words_round_trip);
    RUN_TEST(test_side_set_and_delay_encoders);
    RUN_TEST(test_side_set_layouts);
    RUN_TEST(test_known_mnemonics_and_bounds);
    return UNITY_END();
}
