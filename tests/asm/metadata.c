/* SPDX-License-Identifier: MIT */
#include "fixture.h"
#include "pio_source.h"

#include <stdio.h>

static pio_program_t program;
static pio_source_map_t map;
static pio_asm_constants_t constants;

static void test_constants_and_scope(void)
{
    const char *src = ".define * WIDTH 4\n"
                      ".program other\n.define public LOCAL 1\nnop\n"
                      ".program chosen\n.define public LOCAL (later + 1)\n"
                      ".define *NEG (-private_val)\n.define private_val (WIDTH + 2)\n"
                      ".define public ZEROVAL 0\n.define unused BAD\n"
                      "nop\npublic later: jmp later\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble_ex(src, "chosen", &program, &map, &constants),
                             program.error);
    TEST_ASSERT_EQUAL_UINT8(4, constants.count);
    TEST_ASSERT_EQUAL_STRING("WIDTH", constants.entries[0].name);
    TEST_ASSERT_TRUE(constants.entries[0].global);
    TEST_ASSERT_FALSE(constants.entries[1].global);
    TEST_ASSERT_EQUAL_UINT32(6, constants.entries[1].line);
    uint32_t value = 99;
    TEST_ASSERT_TRUE(pio_asm_get_constant(&constants, "LOCAL", &value));
    TEST_ASSERT_EQUAL_UINT32(2, value);
    TEST_ASSERT_TRUE(pio_asm_get_constant(&constants, "ZEROVAL", &value));
    TEST_ASSERT_EQUAL_UINT32(0, value);
    TEST_ASSERT_TRUE(pio_asm_get_constant(&constants, "NEG", &value));
    TEST_ASSERT_EQUAL_HEX32(0xfffffffa, value);
    TEST_ASSERT_FALSE(pio_asm_get_constant(&constants, "zeroval", &value));
    TEST_ASSERT_FALSE(pio_asm_get_constant(&constants, "later", &value));
    TEST_ASSERT_FALSE(pio_asm_get_constant(&constants, "private_val", &value));
    TEST_ASSERT_FALSE(pio_asm_get_constant(NULL, "ZEROVAL", &value));
    TEST_ASSERT_FALSE(pio_asm_get_constant(&constants, NULL, &value));
    TEST_ASSERT_FALSE(pio_asm_get_constant(&constants, "ZEROVAL", NULL));
    TEST_ASSERT_EQUAL_HEX32(0xfffffffa, value);
    TEST_ASSERT_TRUE(pio_asm_assemble_ex(src, NULL, &program, NULL, &constants));
    TEST_ASSERT_EQUAL_UINT8(2, constants.count);
    TEST_ASSERT_TRUE(pio_asm_get_constant(&constants, "LOCAL", &value));
    TEST_ASSERT_EQUAL_UINT32(1, value);
}

static void test_exports_are_optional_and_atomic(void)
{
    const char *src = ".program chosen\n.define public GOOD 1\n.define *BAD BAD\nhere: nop\n";
    TEST_ASSERT_TRUE(pio_asm_assemble(src, NULL, &program));
    TEST_ASSERT_TRUE(pio_asm_assemble_ex(src, NULL, &program, &map, NULL));
    TEST_ASSERT_EQUAL_UINT8(1, map.label_count);
    TEST_ASSERT_FALSE(pio_asm_assemble_ex(src, NULL, &program, &map, &constants));
    TEST_ASSERT_EQUAL_INT(3, program.error_line);
    TEST_ASSERT_FALSE(program.ok);
    TEST_ASSERT_EQUAL_UINT8(0, constants.count);
    TEST_ASSERT_EQUAL_UINT8(0, map.count);
    TEST_ASSERT_EQUAL_UINT8(0, map.label_count);
    TEST_ASSERT_FALSE(pio_asm_assemble_ex(NULL, NULL, &program, &map, &constants));
    TEST_ASSERT_FALSE(pio_asm_assemble_ex(src, NULL, NULL, &map, &constants));
    char text[1500];
    size_t len = (size_t)snprintf(text, sizeof text, ".program many\nnop\n");
    for (unsigned i = 0; i < PIO_ASM_MAX_DEFINES; i++) {
        len += (size_t)snprintf(text + len, sizeof text - len, ".define *DEF%u %u\n", i, i);
    }
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble_ex(text, NULL, &program, &map, &constants),
                             program.error);
    TEST_ASSERT_EQUAL_UINT8(PIO_ASM_MAX_DEFINES, constants.count);
    (void)snprintf(text + len, sizeof text - len, ".define private_val 1\n");
    TEST_ASSERT_FALSE(pio_asm_assemble_ex(text, NULL, &program, &map, &constants));
    TEST_ASSERT_EQUAL_UINT8(0, constants.count);
}

static void test_source_lines_and_allocations(void)
{
    const char *src = ".program a1\r\nnop\r\n.program chosen\r\n; comment\r\n\r\n"
                      "% c-sdk {\r\nignored\r\n%}\r\npublic top:\r\n"
                      "alias:\r\n.word 0xa042\r\nagain: jmp top\r\nendlabel:\r\n";
    TEST_ASSERT_TRUE_MESSAGE(pio_asm_assemble_ex(src, "chosen", &program, &map, NULL),
                             program.error);
    TEST_ASSERT_EQUAL_UINT8(2, map.count);
    TEST_ASSERT_EQUAL_UINT8(4, map.label_count);
    TEST_ASSERT_TRUE(map.labels[0].is_public);
    TEST_ASSERT_EQUAL_UINT32(9, map.labels[0].line);
    TEST_ASSERT_FALSE(map.labels[1].is_public);
    pio_source_view_t a = {&pio, &program, &map, 0};
    pio_source_view_t b = {&pio, &program, &map, 30};
    TEST_ASSERT_EQUAL_INT(0, pio_sim_add_program_at_offset(&pio, &program, 0));
    TEST_ASSERT_EQUAL_INT(30, pio_sim_add_program(&pio, &program));
    uint32_t line = 0;
    TEST_ASSERT_TRUE(pio_source_line(&a, 0, &line));
    TEST_ASSERT_EQUAL_UINT32(11, line);
    TEST_ASSERT_TRUE(pio_source_line(&b, 31, &line));
    TEST_ASSERT_EQUAL_UINT32(12, line);
    TEST_ASSERT_FALSE(pio_source_line(&b, 29, &line));
    TEST_ASSERT_FALSE(pio_source_line(&a, 2, &line));
    TEST_ASSERT_FALSE(pio_source_line(NULL, 2, &line));
    TEST_ASSERT_EQUAL_UINT32(12, line);
    pio_breakpoint_t bp;
    TEST_ASSERT_TRUE(pio_source_break_line(&b, 1, 11, &bp));
    TEST_ASSERT_EQUAL_UINT8(30, bp.value);
    TEST_ASSERT_TRUE(pio_source_break_label(&b, 2, "alias", &bp));
    TEST_ASSERT_EQUAL_UINT8(30, bp.value);
    TEST_ASSERT_TRUE(pio_source_break_label(&b, 2, "again", &bp));
    TEST_ASSERT_FALSE(pio_source_break_label(&b, 2, "endlabel", &bp));
    TEST_ASSERT_FALSE(pio_source_break_label(&b, 2, "Again", &bp));
    TEST_ASSERT_FALSE(pio_source_break_label(&a, 4, "top", &bp));
    TEST_ASSERT_FALSE(pio_source_break_line(&b, 0, 10, &bp));
    TEST_ASSERT_FALSE(pio_source_break_line(&b, 0, 0, &bp));
    TEST_ASSERT_EQUAL_UINT8(31, bp.value);
    TEST_ASSERT_TRUE(pio_sim_remove_program(&pio, &program, 0));
    TEST_ASSERT_FALSE(pio_source_line(&a, 0, &line));
    TEST_ASSERT_TRUE(pio_source_line(&b, 30, &line));
    pio_sim_load(&pio, 31, program.insns, 1);
    TEST_ASSERT_FALSE(pio_source_line(&b, 30, &line));
}

static void test_source_stall_origin(void)
{
    const char *src = ".program chosen\nout exec, 16\npull block\n";
    TEST_ASSERT_TRUE(pio_asm_assemble_ex(src, NULL, &program, &map, NULL));
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 0, &program));
    pio_source_view_t v = {&pio, &program, &map, 0};
    uint32_t line = 0;
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio.sm[0].osr = program.insns[1];
    pio_sim_run(&pio, 2);
    TEST_ASSERT_TRUE(pio.sm[0].stalled);
    TEST_ASSERT_FALSE(pio_source_stall_line(&v, 0, &line));
    pio_sim_sm_exec(&pio, 1, program.insns[1]);
    TEST_ASSERT_TRUE(pio.sm[1].stalled);
    TEST_ASSERT_FALSE(pio_source_stall_line(&v, 1, &line));
    pio_sim_sm_set_pc(&pio, 2, 1);
    pio_sim_sm_set_enabled(&pio, 2, true);
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_source_stall_line(&v, 2, &line));
    TEST_ASSERT_EQUAL_UINT32(3, line);
    TEST_ASSERT_FALSE(pio_source_stall_line(&v, 4, &line));
#if PIO_SIM_PIO_VERSION >= 1
    pio_sim_init(&pio);
    pio_sim_set_gpio_base(&pio, 16);
    TEST_ASSERT_TRUE(
        pio_asm_assemble_ex(".program t\nwait 1 gpio 40\n", NULL, &program, &map, NULL));
    TEST_ASSERT_TRUE(pio_asm_load_program(&pio, 0, 0, &program));
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_sim_tick(&pio);
    TEST_ASSERT_TRUE(pio_source_stall_line(&v, 0, &line));
    TEST_ASSERT_EQUAL_UINT32(2, line);
#endif
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_constants_and_scope);
    RUN_TEST(test_exports_are_optional_and_atomic);
    RUN_TEST(test_source_lines_and_allocations);
    RUN_TEST(test_source_stall_origin);
    return UNITY_END();
}
