/* SPDX-License-Identifier: MIT */
#include "pio.h"

#include <cstdio>

int main()
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    auto *pio = pio_chip_pio(&chip, 0);
    pio_program_t program;
    pio_source_map_t map;
    if (!pio_asm_assemble_ex(".program example\nnop\npull\n", nullptr, &program, &map, nullptr) ||
        program.insns[0] != pio_sim_encode_nop() || !pio_asm_load_program(pio, 0, 0, &program) ||
        !pio_sim_gpio_init(pio, 0)) {
        return 1;
    }
    pio_sim_sm_set_enabled(pio, 0, true);
    constexpr pio_chip_breakpoint_t wait{0, {PIO_BREAK_STALL, 0, PIO_STALL_TX}};
    const auto result = pio_chip_run_until_any(&chip, &wait, 1, 4);
    if (result.status != PIO_RUN_HIT || result.ticks != 2 || pio_dma_get_intr(&chip.dma) != 0) {
        return 1;
    }
    pio_source_view_t view{pio, &program, &map, 0};
    char text[64];
    uint32_t word = 0;
    const pio_uart_format_t uart{0, 8, 0};
    if (!pio_uart_format_is_valid(&uart) || pio_sim_sm_peek_tx(pio, 0, 0, &word) ||
        !pio_sim_sm_disassemble(pio, 0, pio_sim_sm_get_instruction(pio, 0), text, sizeof text)) {
        return 1;
    }
    uint32_t line;
    pio_chip_recorder_t recorder;
    pio_profile_t profile;
    if (!pio_source_stall_line(&view, 0, &line) || line != 3 ||
        !pio_chip_record_begin(&recorder, &chip) || !pio_chip_record_tick(&recorder) ||
        !pio_profile_init(&profile, 0) || !pio_profile_add(&profile, &recorder.frame.block[0]) ||
        profile.stalled != 1) {
        return 1;
    }
    pio_vcd_t writer;
    auto *stream = std::tmpfile();
    if (!stream) {
        return 1;
    }
    const bool ok = pio_vcd_begin_clock(&writer, stream, &chip.clk, 1, 1) && pio_vcd_end(&writer);
    return std::fclose(stream) == 0 && ok ? 0 : 1;
}
