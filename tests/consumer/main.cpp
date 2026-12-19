/* SPDX-License-Identifier: MIT */
#include "pio.h"

#include <cstdio>

int main()
{
    pio_chip_t chip;
    pio_chip_init(&chip);
    auto *pio = pio_chip_pio(&chip, 0);
    pio_program_t program;
    if (!pio_asm_assemble(".program example\nnop\npull\n", nullptr, &program) ||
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
    pio_vcd_t writer;
    const auto hz = pio_clk_sys_hz(&chip.clk);
    auto *stream = std::tmpfile();
    if (!stream) {
        return 1;
    }
    const bool ok = pio_vcd_begin(&writer, stream, hz, 1, 1) && pio_vcd_end(&writer);
    return std::fclose(stream) == 0 && ok ? 0 : 1;
}
