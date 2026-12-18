/* SPDX-License-Identifier: MIT */
#include "pio_sim_internal.h"

bool pio_sim_sm_is_claimed(const pio_sim_t *pio, uint8_t sm)
{
    return pio != NULL && sm < PIO_SIM_NUM_SM && (pio->claimed_sm & (1U << sm)) != 0;
}

bool pio_sim_claim_sm_mask(pio_sim_t *pio, uint8_t mask)
{
    if (pio == NULL || mask >= (1U << PIO_SIM_NUM_SM) || (mask & pio->claimed_sm) != 0U) {
        return false;
    }
    pio->claimed_sm |= mask;
    return true;
}

bool pio_sim_sm_claim(pio_sim_t *pio, uint8_t sm)
{
    return sm < PIO_SIM_NUM_SM && pio_sim_claim_sm_mask(pio, (uint8_t)(1U << sm));
}

int pio_sim_claim_unused_sm(pio_sim_t *pio)
{
    for (uint8_t sm = 0; sm < PIO_SIM_NUM_SM; sm++) {
        if (pio_sim_sm_claim(pio, sm)) {
            return sm;
        }
    }
    return -1;
}

bool pio_sim_sm_unclaim(pio_sim_t *pio, uint8_t sm)
{
    if (!pio_sim_sm_is_claimed(pio, sm)) {
        return false;
    }
    pio->claimed_sm &= (uint8_t)~(1U << sm);
    return true;
}

bool pio_sim_sm_config_is_valid(const pio_sm_config *c)
{
    if (c == NULL) {
        return true; /* Selects SDK defaults. */
    }
    if (c->in_base >= PIO_SIM_PIN_WINDOW || c->out_base >= PIO_SIM_PIN_WINDOW ||
        c->set_base >= PIO_SIM_PIN_WINDOW || c->sideset_base >= PIO_SIM_PIN_WINDOW ||
        c->jmp_pin >= PIO_SIM_PIN_WINDOW || c->out_en_sel >= 32U || c->set_count > 5U ||
        c->out_count > PIO_SIM_PIN_WINDOW || c->in_count == 0U ||
        c->in_count > PIO_SIM_PIN_WINDOW || c->sideset_total_bits > 5U ||
        (c->sideset_opt && c->sideset_total_bits == 0U)) {
        return false;
    }
    if (c->wrap_bottom >= PIO_SIM_INSN_COUNT || c->wrap_top >= PIO_SIM_INSN_COUNT ||
        c->pull_thresh > 32U || c->push_thresh > 32U ||
        (c->clkdiv_int == 0U && c->clkdiv_frac != 0U) ||
        (c->out_dir != PIO_SHIFT_LEFT && c->out_dir != PIO_SHIFT_RIGHT) ||
        (c->in_dir != PIO_SHIFT_LEFT && c->in_dir != PIO_SHIFT_RIGHT)) {
        return false;
    }
    uint8_t tx;
    uint8_t rx;
    if (!pio_fifo_layout(c->fifo_join, &tx, &rx)) {
        return false;
    }
#if PIO_SIM_PIO_VERSION >= 1
    if (c->status_sel > PIO_STATUS_IRQ_SET_NEXT ||
        (c->fifo_join >= PIO_FIFO_JOIN_RX_PUT && c->autopush)) {
        return false;
    }
    if (c->status_sel >= PIO_STATUS_IRQ_SET) {
        return c->status_n < PIO_SIM_NUM_IRQ;
    }
    /* RP2350 EXECCTRL.STATUS_N reserves levels above the selected FIFO depth. */
    return c->status_n <= (c->status_sel == PIO_STATUS_RX_LEVEL ? rx : tx);
#else
    return c->in_count == 32U && c->status_sel <= PIO_STATUS_RX_LEVEL && c->status_n < 16U;
#endif
}

bool pio_sim_sm_try_init(pio_sim_t *pio, uint8_t sm, uint8_t initial_pc, const pio_sm_config *c)
{
    if (pio == NULL || sm >= PIO_SIM_NUM_SM || initial_pc >= PIO_SIM_INSN_COUNT ||
        !pio_sim_sm_config_is_valid(c)) {
        return false;
    }
    pio_sim_sm_init(pio, sm, initial_pc, c);
    return true;
}
