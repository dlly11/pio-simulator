/* SPDX-License-Identifier: MIT */
#include "trace.h"

enum { MAX_POINTS = 512 };
static pio_chip_t chip;
static pio_stimulus_t events[PIO_SIM_NUM_PIO];
static pio_breakpoint_t points[MAX_POINTS];
static pio_chip_breakpoint_t multi[MAX_POINTS];
static uint32_t src = 12345, dst;

static void prepare(uint8_t limit)
{
    pio_chip_init(&chip);
    for (uint8_t b = 0; b < PIO_SIM_NUM_PIO; b++) {
        pio_sim_t *pio = &chip.blocks[b];
        const uint16_t program[] = {
            pio_sim_encode_nop(),
            pio_sim_encode_pull(false, true),
            pio_sim_encode_mov(PIO_MOV_DST_ISR, PIO_MOV_NONE, PIO_SRC_OSR),
            pio_sim_encode_push(false, true),
            pio_sim_encode_irq(false, false, b),
            pio_sim_encode_wait(1, PIO_WAIT_GPIO, b),
        };
        pio_sim_load(pio, 0, program, 6);
        pio_sm_config config = pio_get_default_sm_config();
        sm_config_set_wrap(&config, 0, 5);
        for (uint8_t sm = 0; sm < PIO_SIM_NUM_SM; sm++) {
            uint16_t div = (uint16_t)(1U + choose(3));
            sm_config_set_clkdiv_int_frac(&config, div, choose(256));
            pio_sim_sm_init(pio, sm, choose(6), &config);
            pio_sim_sm_set_enabled(pio, sm, choose(4) != 0U);
            for (unsigned j = choose(5); j > 0; j--) {
                if (!pio_sim_sm_put(pio, sm, next_word())) {
                    exit(EXIT_FAILURE);
                }
            }
        }
        events[b] = (pio_stimulus_t){choose(limit + 2U), b, PIO_DRIVE_HIGH};
        if (!pio_sim_set_stimulus(pio, &events[b], 1)) {
            exit(EXIT_FAILURE);
        }
    }
}

static uint8_t start_transfer(void)
{
    uint8_t ch = choose(PIO_SIM_DMA_NUM_CHANNELS);
    dma_channel_config config = pio_dma_channel_get_default_config(ch);
    channel_config_set_read_increment(&config, false);
    channel_config_set_irq_quiet(&config, choose(2) != 0U);
    dst = 0;
    if (!pio_dma_channel_try_configure(&chip.dma, ch, &config, pio_dma_addr_mem(&dst),
                                       pio_dma_addr_mem(&src), 1U + choose(14), true)) {
        exit(EXIT_FAILURE);
    }
    return ch;
}

static pio_breakpoint_t make_point(uint8_t ch, bool standalone)
{
    pio_breakpoint_t point;
    point.kind = (pio_break_kind_t)choose(standalone ? 7U : 8U);
    point.index = choose(PIO_SIM_NUM_SM);
    point.value = choose(2);
    switch (point.kind) {
    case PIO_BREAK_PC:
        point.value = choose(8);
        break;
    case PIO_BREAK_STALL:
        point.value = choose(PIO_STALL_IRQ + 1U);
        break;
    case PIO_BREAK_PIN:
    case PIO_BREAK_PIN_CHANGE:
    case PIO_BREAK_IRQ:
        point.index = choose(PIO_SIM_NUM_PIO);
        break;
    case PIO_BREAK_DMA_COMPLETE:
        point.index = choose(2) ? ch : choose(PIO_SIM_DMA_NUM_CHANNELS);
        break;
    case PIO_BREAK_RX_READY:
    case PIO_BREAK_TX_EMPTY:
    default: /* Only generate kinds shared by both source trees. */
        break;
    }
    if (choose(42) == 0U) {
        point.index = UINT8_MAX;
    }
    return point;
}

void compare_breakpoints(void)
{
    seed = 94;
    for (unsigned run = 0; run < 150000; run++) {
        unsigned mode = run % 3U;
        uint8_t limit = choose(30);
        size_t count = choose(50) ? 1U + choose(6) : next_word() % (MAX_POINTS + 1U);
        uint8_t block = choose(PIO_SIM_NUM_PIO);
        prepare(limit);
        uint8_t ch = start_transfer();
        for (size_t i = 0; i < count; i++) {
            points[i] = make_point(ch, mode == 0U);
            multi[i].block = choose(50) ? choose(PIO_SIM_NUM_PIO) : PIO_SIM_NUM_PIO;
            multi[i].point = points[i];
        }
        pio_run_result_t result;
        if (mode == 0U) {
            result = pio_sim_run_until(&chip.blocks[block], points, count, limit);
        } else if (mode == 1U) {
            if (choose(40) == 0U) {
                block = PIO_SIM_NUM_PIO;
            }
            result = pio_chip_run_until(&chip, block, points, count, limit);
        } else {
            result = pio_chip_run_until_any(&chip, multi, count, limit);
        }
        checkpoint("breakpoints", run, mode);
        OBSERVE("result", result.status, result.ticks, result.breakpoint, dst);
        observe_chip(&chip);
    }
}
