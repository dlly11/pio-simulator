/* SPDX-License-Identifier: MIT */
#include "pio_host.h"

static bool valid_action(const pio_host_action_t *action)
{
    switch (action->op) {
    case PIO_HOST_RX:
    case PIO_HOST_EXPECT_RX:
    case PIO_HOST_TX:
        return action->index < PIO_SIM_NUM_SM;
    case PIO_HOST_ENABLE:
        return action->index < PIO_SIM_NUM_SM && action->value <= 1U;
    case PIO_HOST_IRQ:
        return action->index < PIO_SIM_NUM_IRQ && action->value <= 1U;
    }
    return false;
}

bool pio_host_schedule_init(pio_host_schedule_t *schedule, pio_sim_t *block,
                            const pio_host_action_t *actions, size_t count)
{
    if (schedule == NULL || block == NULL || (count != 0U && actions == NULL) ||
        block->inputs_applied) {
        return false;
    }
    uint64_t first = block->cycle;
    for (size_t i = 0; i < count; i++) {
        if (actions[i].cycle < first || actions[i].cycle == UINT64_MAX ||
            !valid_action(&actions[i])) {
            return false;
        }
        first = actions[i].cycle;
    }
    *schedule = (pio_host_schedule_t){.block = block, .actions = actions, .count = count};
    return true;
}

static pio_host_status_t apply_action(pio_host_schedule_t *schedule, const pio_host_action_t *a)
{
    pio_sim_t *block = schedule->block;
    switch (a->op) {
    case PIO_HOST_TX:
        return pio_sim_sm_put(block, a->index, a->value) ? PIO_HOST_OK : PIO_HOST_TX_FULL;
    case PIO_HOST_RX:
    case PIO_HOST_EXPECT_RX: {
        uint32_t word;
        if (!pio_sim_sm_get(block, a->index, &word)) {
            return PIO_HOST_RX_EMPTY;
        }
        schedule->last_read = word;
        if (a->readback != NULL) {
            *a->readback = word;
        }
        return a->op == PIO_HOST_EXPECT_RX && a->value != word ? PIO_HOST_RX_MISMATCH : PIO_HOST_OK;
    }
    case PIO_HOST_IRQ:
        pio_sim_irq_force(block, a->index, a->value != 0U);
        return PIO_HOST_OK;
    case PIO_HOST_ENABLE:
        pio_sim_sm_set_enabled(block, a->index, a->value != 0U);
        return PIO_HOST_OK;
    }
    return PIO_HOST_INVALID;
}

pio_host_status_t pio_host_apply(pio_host_schedule_t *schedule)
{
    if (schedule == NULL || schedule->block == NULL || schedule->block->inputs_applied) {
        return PIO_HOST_INVALID;
    }
    while (schedule->status == PIO_HOST_OK && schedule->next < schedule->count) {
        const pio_host_action_t *a = &schedule->actions[schedule->next];
        if (a->cycle > schedule->block->cycle) {
            break;
        }
        schedule->status =
            a->cycle < schedule->block->cycle ? PIO_HOST_MISSED : apply_action(schedule, a);
        if (schedule->status == PIO_HOST_OK) {
            schedule->next++;
        }
    }
    return schedule->status;
}

pio_host_status_t pio_host_tick(pio_host_schedule_t *schedule, pio_block_tick_t *tick)
{
    pio_host_status_t status = pio_host_apply(schedule);
    if (status == PIO_HOST_OK) {
        if (tick == NULL) {
            pio_sim_tick(schedule->block);
        } else {
            (void)pio_sim_tick_capture(schedule->block, tick);
        }
    }
    return status;
}
