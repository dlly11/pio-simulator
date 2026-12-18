/* SPDX-License-Identifier: MIT */
#include "pio_sim_internal.h"

uint16_t pio_sim_encode_delay(uint8_t cycles) { return (uint16_t)((cycles & 31U) << 8U); }

uint16_t pio_sim_encode_sideset(uint8_t bits, uint8_t value)
{
    if (bits == 0U || bits > 5U) {
        return 0;
    }
    return (uint16_t)((value & ((1U << bits) - 1U)) << (13U - bits));
}

uint16_t pio_sim_encode_sideset_opt(uint8_t bits, uint8_t value)
{
    if (bits == 0U || bits > 4U) {
        return 0;
    }
    return (uint16_t)(0x1000U | (pio_sim_encode_sideset(bits, value) >> 1U));
}

uint16_t pio_sim_encode_jmp(uint8_t condition, uint8_t addr)
{
    return (uint16_t)(((uint32_t)PIO_OP_JMP << 13U) | ((condition & 7U) << 5U) | (addr & 0x1FU));
}

uint16_t pio_sim_encode_set(uint8_t dest, uint8_t value)
{
    return (uint16_t)(((uint32_t)PIO_OP_SET << 13U) | ((dest & 7U) << 5U) | (value & 0x1FU));
}

uint16_t pio_sim_encode_out(uint8_t dest, uint8_t count)
{
    return (uint16_t)(((uint32_t)PIO_OP_OUT << 13U) | ((dest & 7U) << 5U) | (count & 0x1FU));
}

uint16_t pio_sim_encode_in(uint8_t src, uint8_t count)
{
    return (uint16_t)(((uint32_t)PIO_OP_IN << 13U) | ((src & 7U) << 5U) | (count & 0x1FU));
}

uint16_t pio_sim_encode_push(bool if_full, bool block)
{
    return (uint16_t)(((uint32_t)PIO_OP_PUSHPULL << 13U) | (if_full ? (1U << 6U) : 0U) |
                      (block ? (1U << 5U) : 0U));
}

uint16_t pio_sim_encode_pull(bool if_empty, bool block)
{
    return (uint16_t)(((uint32_t)PIO_OP_PUSHPULL << 13U) | (1U << 7U) |
                      (if_empty ? (1U << 6U) : 0U) | (block ? (1U << 5U) : 0U));
}

uint16_t pio_sim_encode_mov(uint8_t dest, uint8_t op, uint8_t src)
{
    return (uint16_t)(((uint32_t)PIO_OP_MOV << 13U) | ((dest & 7U) << 5U) | ((op & 3U) << 3U) |
                      (src & 7U));
}

uint16_t pio_sim_encode_irq(bool clear, bool wait, uint8_t index)
{
    return (uint16_t)(((uint32_t)PIO_OP_IRQ << 13U) | (clear ? (1U << 6U) : 0U) |
                      (wait ? (1U << 5U) : 0U) | (index & 0x1FU));
}

#if PIO_SIM_HAS_RXFIFO_MOV
uint16_t pio_sim_encode_mov_to_rxfifo(uint8_t index)
{
    return (uint16_t)(((uint32_t)PIO_OP_PUSHPULL << 13U) | PIO_MOV_RXFIFO_BIT | PIO_MOV_RXFIFO_IDX |
                      (index & 0x3U));
}

uint16_t pio_sim_encode_mov_from_rxfifo(uint8_t index)
{
    return (uint16_t)(((uint32_t)PIO_OP_PUSHPULL << 13U) | PIO_MOV_RXFIFO_GET | PIO_MOV_RXFIFO_BIT |
                      PIO_MOV_RXFIFO_IDX | (index & 0x3U));
}

uint16_t pio_sim_encode_mov_to_rxfifo_y(void)
{
    /* PIO_MOV_RXFIFO_IDX clear → index taken from scratch register Y */
    return (uint16_t)(((uint32_t)PIO_OP_PUSHPULL << 13U) | PIO_MOV_RXFIFO_BIT);
}

uint16_t pio_sim_encode_mov_from_rxfifo_y(void)
{
    return (uint16_t)(((uint32_t)PIO_OP_PUSHPULL << 13U) | PIO_MOV_RXFIFO_GET | PIO_MOV_RXFIFO_BIT);
}
#endif /* PIO_SIM_HAS_RXFIFO_MOV */

uint16_t pio_sim_encode_irq_rel(bool clear, bool wait, uint8_t index)
{
    return pio_sim_encode_irq(clear, wait, (uint8_t)((index & 0x7U) | PIO_IRQ_REL));
}

uint16_t pio_sim_encode_wait(uint8_t polarity, uint8_t source, uint8_t index)
{
    return (uint16_t)(((uint32_t)PIO_OP_WAIT << 13U) | ((polarity & 1U) << 7U) |
                      ((source & 3U) << 5U) | (index & 0x1FU));
}

uint16_t pio_sim_encode_wait_irq_rel(uint8_t polarity, uint8_t index)
{
    return pio_sim_encode_wait(polarity, PIO_WAIT_IRQ, (uint8_t)((index & 0x7U) | PIO_IRQ_REL));
}

#if PIO_SIM_HAS_WAIT_JMPPIN
uint16_t pio_sim_encode_wait_jmppin(uint8_t polarity, uint8_t index)
{
    return pio_sim_encode_wait(polarity, PIO_WAIT_JMPPIN, index);
}
#endif

uint16_t pio_sim_encode_nop(void)
{
    /* nop == mov y, y */
    return pio_sim_encode_mov(PIO_DST_Y, PIO_MOV_NONE, PIO_SRC_Y);
}

pio_side_delay_t pio_decode_side_delay(const pio_sm_config *config, uint8_t field)
{
    uint8_t total = config != NULL ? config->sideset_total_bits : 0U;
    if (total > 5U) {
        total = 5U;
    }
    if (total == 0U) {
        return (pio_side_delay_t){.delay = field};
    }
    bool optional = config->sideset_opt;
    uint8_t side_bits = optional ? (uint8_t)(total - 1U) : total;
    uint8_t delay_bits = (uint8_t)(5U - total);
    return (pio_side_delay_t){
        .delay = (uint8_t)(field & ((1U << delay_bits) - 1U)),
        .side_val = (uint8_t)(((unsigned)field >> delay_bits) & ((1U << side_bits) - 1U)),
        .ss_data_bits = side_bits,
        .side_en = !optional || (field & 16U) != 0U,
    };
}
