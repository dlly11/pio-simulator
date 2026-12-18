/* pio_sim_internal.h: helpers shared between the simulator and assembler
 * translation units. Private to lib/src; not installed with the public API. */
#ifndef PIO_SIM_INTERNAL_H
#define PIO_SIM_INTERNAL_H

#include "pio_sim.h"

#include <stddef.h>
#include <stdint.h>
#if defined(PIO_SIM_STRICT) && PIO_SIM_STRICT
#include <stdlib.h>
#endif

static inline bool pio_index_valid(uint32_t index, uint8_t count)
{
#if defined(PIO_SIM_STRICT) && PIO_SIM_STRICT
    if (index >= count) {
        abort();
    }
#endif
    return index < count;
}

static inline uint8_t pio_checked_index(uint8_t index, uint8_t count)
{
    return pio_index_valid(index, count) ? index : (uint8_t)(index % count);
}

#define SM_IDX(sm) pio_checked_index((sm), PIO_SIM_NUM_SM)

typedef struct {
    uint8_t delay;
    uint8_t side_val;
    uint8_t ss_data_bits;
    bool side_en;
} pio_side_delay_t;

pio_side_delay_t pio_decode_side_delay(const pio_sm_config *config, uint8_t field);
void pio_apply_events(pio_sim_t *pio);
void pio_trace_cycle(const pio_sim_t *pio);
uint64_t pio_pads_live(const pio_pads_t *p);
void pio_pads_chip_drive(const pio_pads_t *p, uint64_t *oe_out, uint64_t *lvl_out);
void pio_pads_attach(pio_pads_t *pads, pio_sim_t *pio, uint8_t slot);
void pio_pads_init_defaults(pio_pads_t *p);
void pio_pads_apply_funcsel(pio_pads_t *p);
void pio_pads_resolve(pio_pads_t *p);
void pio_pads_update_keeper(pio_pads_t *p);
void pio_pads_sample(pio_sim_t *pio);
void pio_pads_commit(pio_sim_t *pio, uint8_t sm_mask);
void pio_pads_begin(pio_sm_t *sm);
void pio_pads_write(pio_sim_t *pio, pio_sm_t *sm, uint8_t base, uint8_t count, uint32_t value,
                    bool directions, bool side);
bool pio_input_level(const pio_sim_t *pio, uint8_t view);
uint32_t pio_read_pins(const pio_sim_t *pio, uint8_t base, uint8_t count);
bool pio_fifo_layout(uint8_t join, uint8_t *tx, uint8_t *rx);
bool pio_osr_refill(pio_sm_t *sm);
bool pio_isr_drain(pio_sm_t *sm);
void pio_sm_cycle(pio_sim_t *pio, uint8_t idx);
void pio_irq_write(pio_sim_t *pio, uint8_t irq, bool set);

/* 32-bit bit-order reversal (MOV ::/bit-reverse op and the assembler's `::`
 * expression operator share this definition). */
static inline uint32_t pio_reverse32(uint32_t v_in)
{
    uint32_t v = v_in;
    v = ((v & 0x55555555U) << 1U) | ((v >> 1U) & 0x55555555U);
    v = ((v & 0x33333333U) << 2U) | ((v >> 2U) & 0x33333333U);
    v = ((v & 0x0F0F0F0FU) << 4U) | ((v >> 4U) & 0x0F0F0F0FU);
    v = ((v & 0x00FF00FFU) << 8U) | ((v >> 8U) & 0x00FF00FFU);
    v = (v << 16U) | (v >> 16U);
    return v;
}

#endif /* PIO_SIM_INTERNAL_H */
