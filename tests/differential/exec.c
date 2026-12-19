/* SPDX-License-Identifier: MIT */
#include "trace.h"

typedef enum { FETCH, INJECT, FORCE } source_t;

/* Vary FIFO pressure, wrap, side-set, shift thresholds and pending execution
 * independently of the instruction. Raw execution includes reserved encodings. */
static void prepare(pio_sim_t *pio, uint8_t sm, uint8_t profile, source_t source, uint16_t word)
{
    pio_sim_init(pio);
    pio_sm_config c = pio_get_default_sm_config();
    uint8_t bits = profile % 6U;
    bool odd = (profile & 1U) != 0U;
    bool full_rx = (profile & 2U) != 0U;
    bool automatic = profile % 3U != 0U;
    uint8_t threshold = (uint8_t)(1U + (2U * profile));
    sm_config_set_sideset(&c, bits, bits != 0U && odd, profile % 3U == 1U);
    sm_config_set_sideset_pins(&c, 30);
    sm_config_set_jmp_pin(&c, 3);
    sm_config_set_in_pins(&c, 30);
    sm_config_set_out_pins(&c, 29, 7);
    sm_config_set_set_pins(&c, 26, 5);
    sm_config_set_in_shift(&c, odd, automatic, threshold);
    sm_config_set_out_shift(&c, full_rx, automatic, threshold);
    sm_config_set_out_special(&c, !automatic, bits == 0U, 5);
    sm_config_set_fifo_join(&c, (pio_fifo_join_t)(profile % 6U));
    sm_config_set_mov_status(&c, (pio_status_sel_t)(profile % 5U), profile % 8U);
    sm_config_set_wrap(&c, 7, odd ? 31 : 20);
    pio_sim_sm_init(pio, sm, full_rx ? 31 : 20, &c);
    pio_sim_sm_set_enabled(pio, sm, source != FORCE);
    pio->inputs = next_word();
    pio->irq = (uint8_t)(next_word() >> 20U);
#if PIO_SIM_HAS_IRQ_PREVNEXT
    if (full_rx) {
        pio_sim_set_irq_neighbors(pio, pio, pio);
    }
#endif
    pio_sm_t *m = &pio->sm[sm];
    m->x = full_rx ? next_word() : 0U;
    m->y = odd ? next_word() : 0U;
    m->isr = next_word();
    m->osr = next_word();
    m->isr_count = full_rx ? profile : 32U;
    m->osr_count = full_rx ? 0U : 32U;
    for (unsigned i = 0; i < PIO_SIM_FIFO_MAX; i++) {
        m->tx.buf[i] = next_word();
        m->rx.buf[i] = next_word();
    }
    m->tx.count = odd ? m->tx.cap : 0U;
    m->rx.count = full_rx ? m->rx.cap : 0U;
    pio_sim_load(pio, m->pc, &word, 1);
    if (source == INJECT || (source == FORCE && odd)) {
        m->exec_pending = true;
        m->exec_insn = source == FORCE ? pio_sim_encode_set(PIO_DST_X, 1) : word;
    }
    if (source == FORCE && profile % 5U == 0U) {
        m->delay = 2;
    }
}

static void exercise(uint8_t profile, source_t source, uint16_t word)
{
    static const char *const names[] = {"fetch", "inject", "force"};
    uint8_t sm = profile % PIO_SIM_NUM_SM;
    pio_sim_t pio;
    prepare(&pio, sm, profile, source, word);
    for (unsigned tick = 0; tick < 3; tick++) {
        if (tick == 1U) {
            /* Give stalled instructions a chance to resume. */
            pio.irq = 0;
            pio.inputs = ~pio.inputs;
            pio.sm[sm].rx.count = 0;
            if (pio.sm[sm].tx.cap != 0U) {
                pio.sm[sm].tx.count = 1;
            }
        }
        if (tick == 0U && source == FORCE) {
            pio_sim_sm_exec(&pio, sm, word);
        } else {
            pio_sim_tick(&pio);
        }
        checkpoint(names[source], word, (3U * profile) + tick);
        observe_block(&pio, sm, 1);
    }
}

void compare_execution(void)
{
    seed = 9741963U;
    for (uint8_t profile = 0; profile < 12; profile++) {
        for (source_t source = FETCH; source <= FORCE; source++) {
            for (uint32_t word = 0; word <= UINT16_MAX; word++) {
                exercise(profile, source, (uint16_t)word);
            }
        }
    }
}
