/* SPDX-License-Identifier: MIT */
#ifndef PIO_OBSERVE_INTERNAL_H
#define PIO_OBSERVE_INTERNAL_H
#include "pio_observe.h"

pio_origin_t pio_sm_cycle(pio_sim_t *pio, uint8_t idx);
void pio_tick_blocks(pio_sim_t *const *blocks, uint8_t count, bool shared,
                     pio_block_tick_t *const *records);
void pio_capture_conflicts(pio_sim_t *const *blocks, uint8_t count,
                           pio_block_tick_t *const *records);
bool pio_dma_tick_record(pio_dma_t *d, pio_chip_frame_t *frame);
void pio_dma_record_requests(const pio_dma_t *d, pio_chip_frame_t *frame);
#endif
