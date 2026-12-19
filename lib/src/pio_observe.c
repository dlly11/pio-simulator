/* SPDX-License-Identifier: MIT */
#include "pio_observe_internal.h"
#include "pio_sim_internal.h"

/* Only writers routed to an enabled output can contend. Compare levels
 * after OUTOVER and exclude isolated pads, which hold a latched drive. */
static uint64_t writer_pins(const pio_sim_t *pio, uint64_t oe)
{
    const pio_pads_t *pads = pio->pads;
    uint64_t routed = pads->legacy_mask;
    for (uint8_t i = 0; i < pads->owner_count; i++) {
        if (pads->owners[i] == pio) {
            routed |= pads->pio_func_mask[i];
        }
    }
#if PIO_SIM_HAS_PAD_ISO
    routed &= ~pads->pad_iso;
#endif
    return oe & routed & ~pads->outover_high & ~pads->outover_low;
}

void pio_capture_conflicts(pio_sim_t *const *blocks, uint8_t count,
                           pio_block_tick_t *const *records)
{
    for (uint8_t i = 0; i < count; i++) {
        if (records[i] == NULL) {
            continue;
        }
        const pio_pads_t *pads = blocks[i]->pads;
        uint64_t oe;
        uint64_t levels;
        pio_pads_chip_drive(pads, &oe, &levels);
        pio_gpio_conflicts_t *conflicts = &records[i]->conflicts;
        conflicts->external = oe & pads->ext_drive & (levels ^ pads->ext_levels);
        uint64_t high = 0;
        uint64_t low = 0;
        for (uint8_t j = 0; j < count; j++) {
            if (blocks[j]->pads != pads) {
                continue;
            }
            uint64_t routed = writer_pins(blocks[j], oe);
            for (uint8_t s = 0; s < PIO_SIM_NUM_SM; s++) {
                const pio_sm_t *sm = &blocks[j]->sm[s];
                uint64_t writes = sm->wrote_this_cycle & routed;
                uint64_t value = sm->out_pin_val ^ pads->outover_inv;
                high |= value & writes;
                low |= ~value & writes;
                if (i == j) {
                    conflicts->high[s] = value & writes;
                    conflicts->low[s] = ~value & writes;
                }
            }
        }
        conflicts->pins = (high & low) | conflicts->external;
        conflicts->chip_high = levels & conflicts->pins;
    }
}

bool pio_gpio_conflict(const pio_block_tick_t *tick, uint8_t pin, pio_gpio_conflict_t *out)
{
    if (tick == NULL || out == NULL || pin >= PIO_SIM_NUM_PINS) {
        return false;
    }
    uint64_t bit = UINT64_C(1) << pin;
    const pio_gpio_conflicts_t *c = &tick->conflicts;
    if ((c->pins & bit) == 0U) {
        return false;
    }
    *out = (pio_gpio_conflict_t){.cycle = tick->end.cycle,
                                 .pin = pin,
                                 .external = (c->external & bit) != 0U,
                                 .chip_high = (c->chip_high & bit) != 0U};
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        if ((c->low[i] & bit) != 0U) {
            out->low |= (uint8_t)(1U << i);
        }
        if ((c->high[i] & bit) != 0U) {
            out->high |= (uint8_t)(1U << i);
        }
    }
    return true;
}

static void capture_end(const pio_sim_t *pio, pio_block_tick_t *out)
{
    pio_sim_capture(pio, &out->end);
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        out->tx_capacity[i] = pio->sm[i].tx.cap;
        out->rx_capacity[i] = pio->sm[i].rx.cap;
    }
}

bool pio_sim_tick_capture(pio_sim_t *pio, pio_block_tick_t *out)
{
    if (pio == NULL || out == NULL) {
        return false;
    }
    pio_tick_blocks(&pio, 1, false, &out);
    capture_end(pio, out);
    return true;
}

bool pio_sim_group_tick_capture(pio_sim_group_t *group, pio_block_tick_t *out, size_t count)
{
    if (group == NULL || out == NULL || count < group->count || group->count > PIO_SIM_NUM_PIO) {
        return false;
    }
    pio_block_tick_t *records[PIO_SIM_NUM_PIO];
    for (uint8_t i = 0; i < group->count; i++) {
        records[i] = &out[i];
    }
    pio_tick_blocks(group->blk, group->count, group->shared, records);
    for (uint8_t i = 0; i < group->count; i++) {
        capture_end(group->blk[i], records[i]);
    }
    return true;
}

/* Keep hardware numbering when the group's membership or order changes. */
static void map_blocks(const pio_chip_t *chip, pio_chip_frame_t *frame, pio_block_tick_t **records)
{
    for (uint8_t i = 0; i < chip->grp.count; i++) {
        records[i] = NULL;
        for (uint8_t b = 0; b < PIO_SIM_NUM_PIO; b++) {
            if (chip->grp.blk[i] == &chip->blocks[b]) {
                records[i] = &frame->block[b];
                frame->active |= (uint8_t)(1U << b);
                break;
            }
        }
    }
}

static void before_dma(const pio_chip_t *chip, pio_chip_frame_t *frame)
{
    for (uint8_t b = 0; b < PIO_SIM_NUM_PIO; b++) {
        if ((frame->active & (1U << b)) == 0U) {
            continue;
        }
        for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
            frame->tx_before[b][i] = chip->blocks[b].sm[i].tx.count;
            frame->rx_before[b][i] = chip->blocks[b].sm[i].rx.count;
        }
    }
}

static void capture_chip_end(const pio_chip_t *chip, pio_chip_frame_t *frame)
{
    for (uint8_t b = 0; b < PIO_SIM_NUM_PIO; b++) {
        if ((frame->active & (1U << b)) != 0U) {
            capture_end(&chip->blocks[b], &frame->block[b]);
        }
    }
    const pio_dma_t *d = &chip->dma;
    for (uint8_t c = 0; c < PIO_SIM_DMA_NUM_CHANNELS; c++) {
        if (d->ch[c].busy) {
            frame->busy |= UINT32_C(1) << c;
        }
        frame->remaining[c] = d->ch[c].trans_count;
    }
    frame->intr = d->intr;
    for (uint8_t i = 0; i < PIO_SIM_DMA_NUM_IRQS; i++) {
        frame->ints[i] = pio_dma_get_ints(d, i);
    }
}

bool pio_chip_record_begin(pio_chip_recorder_t *rec, pio_chip_t *chip)
{
    if (rec == NULL || chip == NULL) {
        return false;
    }
    *rec = (pio_chip_recorder_t){.chip = chip};
    pio_block_tick_t *records[PIO_SIM_NUM_PIO];
    map_blocks(chip, &rec->frame, records);
    before_dma(chip, &rec->frame);
    pio_dma_record_requests(&chip->dma, &rec->frame);
    capture_chip_end(chip, &rec->frame);
    return true;
}

bool pio_chip_record_tick(pio_chip_recorder_t *rec)
{
    if (rec == NULL || rec->chip == NULL || rec->frame.elapsed == UINT64_MAX) {
        return false;
    }
    pio_chip_t *chip = rec->chip;
    pio_chip_frame_t *frame = &rec->frame;
    *frame = (pio_chip_frame_t){.elapsed = frame->elapsed + 1U};
    pio_block_tick_t *records[PIO_SIM_NUM_PIO];
    map_blocks(chip, frame, records);
    pio_tick_blocks(chip->grp.blk, chip->grp.count, chip->grp.shared, records);
    before_dma(chip, frame);
    (void)pio_dma_tick_record(&chip->dma, frame);
    frame->completed = chip->dma.completed;
    capture_chip_end(chip, frame);
    return true;
}
