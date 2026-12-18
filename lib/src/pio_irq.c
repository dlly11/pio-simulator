/* SPDX-License-Identifier: MIT */
#include "pio_sim_internal.h"

#if PIO_SIM_HAS_IRQ_PREVNEXT
void pio_sim_set_irq_neighbors(pio_sim_t *pio, pio_sim_t *prev, pio_sim_t *next)
{
    pio->irq_prev = prev;
    pio->irq_next = next;
}
#endif
bool pio_sim_irq_get(const pio_sim_t *pio, uint8_t irq)
{
    return (pio->irq & (1U << pio_checked_index(irq, PIO_SIM_NUM_IRQ))) != 0U;
}

void pio_sim_irq_clear(pio_sim_t *pio, uint8_t irq)
{
    uint32_t mask = ~((uint32_t)1U << pio_checked_index(irq, PIO_SIM_NUM_IRQ));
    pio->irq = (uint8_t)(pio->irq & mask);
}

void pio_sim_irq_force(pio_sim_t *pio, uint8_t irq, bool on)
{
    uint8_t bit = (uint8_t)(1U << pio_checked_index(irq, PIO_SIM_NUM_IRQ));
    pio->irq = (uint8_t)(on ? (pio->irq | bit) : (pio->irq & (uint8_t)~bit));
}

/* INTR has eight FIFO sources followed by four or eight internal IRQ flags. */
#define SOURCE_COUNT (PIO_SIM_HAS_INTR_IRQ8 ? 16U : 12U)
#define PIO_SIM_INTS_VALID_MASK ((UINT32_C(1) << SOURCE_COUNT) - 1U)

uint32_t pio_sim_get_intr(const pio_sim_t *pio)
{
    uint32_t intr = 0;
    for (uint8_t sm = 0; sm < PIO_SIM_NUM_SM; sm++) {
        if (!pio_sim_sm_is_rx_fifo_empty(pio, sm)) {
            intr |= PIO_INTR_SM_RXNEMPTY(sm);
        }
        if (!pio_sim_sm_is_tx_fifo_full(pio, sm)) {
            intr |= PIO_INTR_SM_TXNFULL(sm);
        }
    }
    return (intr | ((uint32_t)pio->irq << 8U)) & PIO_SIM_INTS_VALID_MASK;
}

void pio_sim_set_irqn_source_mask_enabled(pio_sim_t *pio, uint8_t line, uint32_t source_mask,
                                          bool enabled)
{
    source_mask &= PIO_SIM_INTS_VALID_MASK;
    if (enabled) {
        pio->irq_inte[pio_checked_index(line, 2U)] |= source_mask;
    } else {
        pio->irq_inte[pio_checked_index(line, 2U)] &= ~source_mask;
    }
}

void pio_sim_set_irqn_source_enabled(pio_sim_t *pio, uint8_t line, uint32_t source, bool enabled)
{
    if (pio_index_valid(source, SOURCE_COUNT)) {
        pio_sim_set_irqn_source_mask_enabled(pio, line, UINT32_C(1) << source, enabled);
    }
}

uint32_t pio_sim_get_inte(const pio_sim_t *pio, uint8_t line)
{
    return pio->irq_inte[pio_checked_index(line, 2U)];
}

void pio_sim_set_intf(pio_sim_t *pio, uint8_t line, uint32_t mask, bool on)
{
    mask &= PIO_SIM_INTS_VALID_MASK;
    if (on) {
        pio->irq_intf[pio_checked_index(line, 2U)] |= mask;
    } else {
        pio->irq_intf[pio_checked_index(line, 2U)] &= ~mask;
    }
}

uint32_t pio_sim_get_intf(const pio_sim_t *pio, uint8_t line)
{
    return pio->irq_intf[pio_checked_index(line, 2U)];
}

uint32_t pio_sim_get_ints(const pio_sim_t *pio, uint8_t line)
{
    uint8_t l = pio_checked_index(line, 2U);
    return (pio_sim_get_intr(pio) & pio->irq_inte[l]) | pio->irq_intf[l];
}

bool pio_sim_get_irqn_asserted(const pio_sim_t *pio, uint8_t line)
{
    return pio_sim_get_ints(pio, line) != 0U;
}

/* Simultaneous writes to a flag are combined at the end of the clock.
 * Host-forced instructions and separately ticked neighbours act immediately. */
void pio_irq_write(pio_sim_t *pio, uint8_t irq, bool set)
{
    if (!pio->ticking) {
        pio_sim_irq_force(pio, irq, set);
    } else if (set) {
        pio->irq_set |= (uint8_t)(1U << irq);
    } else {
        pio->irq_clear |= (uint8_t)(1U << irq);
    }
}
