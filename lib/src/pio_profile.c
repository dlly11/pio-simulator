/* SPDX-License-Identifier: MIT */
#include "pio_profile.h"

#include <inttypes.h>

bool pio_profile_init(pio_profile_t *profile, uint8_t sm)
{
    if (profile == NULL || sm >= PIO_SIM_NUM_SM) {
        return false;
    }
    *profile = (pio_profile_t){.sm = sm};
    return true;
}

static bool valid_action(const pio_sm_action_t *a)
{
    if ((unsigned)a->stall > (unsigned)PIO_STALL_IRQ ||
        (unsigned)a->origin > (unsigned)PIO_ORIGIN_HOST || a->pc >= PIO_SIM_INSN_COUNT) {
        return false;
    }
    switch (a->step) {
    case PIO_STEP_IDLE:
    case PIO_STEP_DELAY:
        return a->origin == PIO_ORIGIN_NONE;
    case PIO_STEP_STALL:
        return a->origin != PIO_ORIGIN_NONE && a->stall != PIO_STALL_NONE;
    case PIO_STEP_COMMIT:
        return a->origin != PIO_ORIGIN_NONE && a->stall == PIO_STALL_NONE;
    }
    return false;
}

static void count_action(pio_profile_t *p, const pio_sm_action_t *a)
{
    switch (a->step) {
    case PIO_STEP_IDLE:
        if (a->enabled) {
            p->divider_wait++;
            if (a->stall != PIO_STALL_NONE) {
                p->waiting_clocks[a->stall]++;
            }
        } else {
            p->disabled++;
        }
        break;
    case PIO_STEP_DELAY:
        p->delay++;
        break;
    case PIO_STEP_STALL:
        p->stalled++;
        p->stall_attempts[a->stall]++;
        p->waiting_clocks[a->stall]++;
        if (a->origin == PIO_ORIGIN_FETCH) {
            p->pc_stalls[a->pc]++;
        }
        break;
    case PIO_STEP_COMMIT:
        p->committed++;
        if (a->origin == PIO_ORIGIN_FETCH) {
            p->pc_commits[a->pc]++;
        } else if (a->origin == PIO_ORIGIN_EXEC) {
            p->exec_commits++;
        } else {
            p->host_commits++;
        }
        break;
    }
}

bool pio_profile_add(pio_profile_t *profile, const pio_block_tick_t *tick)
{
    if (profile == NULL || tick == NULL || profile->sm >= PIO_SIM_NUM_SM ||
        profile->samples == UINT64_MAX || tick->end.cycle == 0U) {
        return false;
    }
    uint8_t sm = profile->sm;
    uint8_t tx = tick->tx_capacity[sm];
    uint8_t rx = tick->rx_capacity[sm];
    const pio_sm_snapshot_t *end = &tick->end.sm[sm];
    if (tx > PIO_SIM_FIFO_MAX || rx > PIO_SIM_FIFO_MAX || end->tx > tx || end->rx > rx ||
        !valid_action(&tick->action[sm])) {
        return false;
    }
    if (profile->samples != 0U && (profile->last_cycle != tick->end.cycle - 1U ||
                                   profile->tx_capacity != tx || profile->rx_capacity != rx)) {
        return false;
    }
    profile->tx_capacity = tx;
    profile->rx_capacity = rx;
    profile->samples++;
    profile->last_cycle = tick->end.cycle;
    count_action(profile, &tick->action[sm]);
    if (tx != 0U) {
        profile->tx_level[end->tx]++;
    }
    if (rx != 0U) {
        profile->rx_level[end->rx]++;
    }
    return true;
}

static bool histogram(FILE *stream, unsigned sm, const char *metric, const uint64_t *counts,
                      unsigned bins)
{
    for (unsigned i = 0; i < bins; i++) {
        if (fprintf(stream, "%u,%s,%u,%" PRIu64 "\n", sm, metric, i, counts[i]) < 0) {
            return false;
        }
    }
    return true;
}

static bool reasons(FILE *stream, unsigned sm, const char *metric, const uint64_t *counts)
{
    static const char *const names[] = {"none", "tx", "rx", "refill", "pin", "irq"};
    for (unsigned i = PIO_STALL_TX; i <= PIO_STALL_IRQ; i++) {
        if (fprintf(stream, "%u,%s,%s,%" PRIu64 "\n", sm, metric, names[i], counts[i]) < 0) {
            return false;
        }
    }
    return true;
}

bool pio_profile_write_csv(const pio_profile_t *p, FILE *stream)
{
    if (p == NULL || stream == NULL || p->sm >= PIO_SIM_NUM_SM ||
        p->tx_capacity > PIO_SIM_FIFO_MAX || p->rx_capacity > PIO_SIM_FIFO_MAX ||
        fputs("sm,metric,index,value\n", stream) < 0) {
        return false;
    }
    const struct {
        const char *name;
        uint64_t count;
    } rows[] = {
        {"samples", p->samples},
        {"last_cycle", p->last_cycle},
        {"disabled", p->disabled},
        {"divider_wait", p->divider_wait},
        {"delay", p->delay},
        {"stalled", p->stalled},
        {"committed", p->committed},
        {"exec_commits", p->exec_commits},
        {"host_commits", p->host_commits},
    };
    unsigned sm = p->sm;
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        if (fprintf(stream, "%u,%s,,%" PRIu64 "\n", sm, rows[i].name, rows[i].count) < 0) {
            return false;
        }
    }
    if (p->samples != 0U && fprintf(stream, "%u,tx_capacity,,%u\n%u,rx_capacity,,%u\n", sm,
                                    (unsigned)p->tx_capacity, sm, (unsigned)p->rx_capacity) < 0) {
        return false;
    }
    return reasons(stream, sm, "stall_attempts", p->stall_attempts) &&
           reasons(stream, sm, "waiting_clocks", p->waiting_clocks) &&
           histogram(stream, sm, "pc_commits", p->pc_commits, PIO_SIM_INSN_COUNT) &&
           histogram(stream, sm, "pc_stalls", p->pc_stalls, PIO_SIM_INSN_COUNT) &&
           (p->tx_capacity == 0U ||
            histogram(stream, sm, "tx_level", p->tx_level, p->tx_capacity + 1U)) &&
           (p->rx_capacity == 0U ||
            histogram(stream, sm, "rx_level", p->rx_level, p->rx_capacity + 1U)) &&
           !ferror(stream);
}
