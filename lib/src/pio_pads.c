/* SPDX-License-Identifier: MIT */
#include "pio_sim_internal.h"

static uint64_t merge(uint64_t old, uint64_t data, uint64_t mask)
{
    return (old & ~mask) | (data & mask);
}

/* Map a state-machine pin "view" index to a physical GPIO. The PIO pin mux is a
 * 32-pin window (indices wrap mod 32); on RP2350 GPIOBASE then offsets the whole
 * window so it can reach GPIO 16-47. Used by every SM-side pin access. */
static uint8_t phys_pin(const pio_sim_t *pio, uint8_t view)
{
    uint8_t w = (uint8_t)(view % PIO_SIM_PIN_WINDOW);
#if PIO_SIM_HAS_GPIO_BASE
    return (uint8_t)((pio->gpio_base + w) % PIO_SIM_NUM_PINS);
#else
    (void)pio;
    return w;
#endif
}

/* Output enable after IO_BANK0 overrides and PADS_BANK0 output disable. */
static uint64_t pad_enable(const pio_pads_t *p, uint64_t oe)
{
    return ((oe ^ p->oeover_inv) | p->oeover_high) & ~p->oeover_low & ~p->pad_od;
}

void pio_pads_chip_drive(const pio_pads_t *p, uint64_t *oe_out, uint64_t *lvl_out)
{
    uint64_t pio_oe = p->pin_dirs;
    uint64_t per_oe = p->periph_oe & p->periph_sel_mask & ~pio_oe;
    uint64_t oe = pio_oe | per_oe;
    uint64_t lvl = p->pin_levels | (p->periph_level & p->periph_sel_mask);
    lvl = ((lvl ^ p->outover_inv) | p->outover_high) & ~p->outover_low;
    oe = pad_enable(p, oe);
#if PIO_SIM_HAS_PAD_ISO
    /* Isolation freezes the pad at the drive latched when ISO was raised. */
    oe = (oe & ~p->pad_iso) | (p->iso_oe & p->pad_iso);
    lvl = (lvl & ~p->pad_iso) | (p->iso_levels & p->pad_iso);
#endif
    *oe_out = oe;
    *lvl_out = lvl;
}

/* Resolved live pad level, by driver priority: the chip (PIO through the mux,
 * or the selected peripheral) wins on pins it drives; else an external
 * (off-chip) driver; else the pulls, where up reads 1, down reads 0, both enabled
 * is the bus keeper holding the last driven level; else the pin floats and
 * reads 0 (true high-impedance). */
uint64_t pio_pads_live(const pio_pads_t *p)
{
    uint64_t oe;
    uint64_t lvl;
    pio_pads_chip_drive(p, &oe, &lvl);
    uint64_t ext = p->ext_drive & ~oe;
    uint64_t undriven = ~oe & ~ext;
    uint64_t up = p->pad_pue;
    uint64_t down = p->pad_pde;
#if PIO_SIM_HAS_PAD_ISO
    up = merge(up, p->iso_pue, p->pad_iso);
    down = merge(down, p->iso_pde, p->pad_iso);
#endif
    uint64_t keeper = up & down & undriven;
    uint64_t pull_up = up & ~down & undriven;
    return (lvl & oe) | (p->ext_levels & ext) | pull_up | (p->keep_state & keeper);
}

/* ISO latches the input enable. The wire is still sampled (RP2350 §9.7). */
static uint64_t pads_input_view(const pio_pads_t *p)
{
    uint64_t enabled = p->pad_ie;
#if PIO_SIM_HAS_PAD_ISO
    enabled = merge(enabled, p->iso_ie, p->pad_iso);
#endif
    uint64_t v = pio_pads_live(p) & enabled;
    return ((v ^ p->inover_inv) | p->inover_high) & ~p->inover_low;
}

/* Both pull bits select a weak hold of the last sampled wire level. */
void pio_pads_update_keeper(pio_pads_t *p) { p->keep_state = pio_pads_live(p); }

static inline void write_legacy(pio_sim_t *pio, uint64_t levels, uint64_t dirs)
{
    pio_pads_t *pads = pio->pads;
    pads->legacy_levels = merge(pads->legacy_levels, pio->pin_levels, levels);
    pads->legacy_dirs = merge(pads->legacy_dirs, pio->pin_dirs, dirs);
#if PIO_SIM_NUM_PIO > 2
    /* If one of three blocks moves, its two peers may have written the
     * same pin in either order. Remember their latest writes separately. */
    if (pads->owner_count > 1U && pio->group->count == 3U && (levels | dirs) != 0U) {
        for (uint8_t i = 0; i < pads->owner_count; i++) {
            pio_sim_t *other = pads->owners[i];
            if (other != NULL && other != pio) {
                other->peer_levels = merge(other->peer_levels, pio->pin_levels, levels);
                other->peer_dirs = merge(other->peer_dirs, pio->pin_dirs, dirs);
            }
        }
    }
#endif
}

/* Restore each latch independently. An unwritten bit must not override
 * another block's low level or input direction when joining a group. */
void pio_pads_attach(pio_pads_t *pads, pio_sim_t *pio, uint8_t slot)
{
    pio->pads = pads;
    pads->owners[slot] = pio;
    pads->owner_count = (uint8_t)(slot + 1U);
#if PIO_SIM_NUM_PIO > 2
    pio->peer_levels = pads->legacy_levels;
    pio->peer_dirs = pads->legacy_dirs;
#endif
    write_legacy(pio, pio->level_writes, pio->dir_writes);
}

void pio_pads_detach(pio_sim_t *pio)
{
    pio_pads_t *pads = pio->pads;
    for (uint8_t i = 0; i < pads->owner_count; i++) {
        if (pads->owners[i] == pio) {
            /* Keep the FUNCSEL numbers of the remaining blocks stable. */
            pads->owners[i] = NULL;
            break;
        }
    }
    while (pads->owner_count != 0U && pads->owners[pads->owner_count - 1U] == NULL) {
        pads->owner_count--;
    }
    /* The tick list already contains only the remaining blocks. */
    const pio_sim_group_t *group = pio->group;
    const pio_sim_t *remaining = group->blk[0];
    pads->legacy_levels = remaining == NULL ? 0 : remaining->pin_levels;
    pads->legacy_dirs = remaining == NULL ? 0 : remaining->pin_dirs;
#if PIO_SIM_NUM_PIO > 2
    if (group->count == 2U) {
        pads->legacy_levels = pio->peer_levels;
        pads->legacy_dirs = pio->peer_dirs;
    }
#endif
    pio_pads_resolve(pads);
}

void pio_pads_init_defaults(pio_pads_t *p)
{
    p->pad_ie = UINT64_MAX;
    p->legacy_mask = UINT64_MAX;
    for (uint8_t i = 0; i < PIO_SIM_NUM_PINS; i++) {
        p->funcsel[i] = 0xFFU; /* PIO_GPIO_FUNC_LEGACY_ANY_PIO */
    }
}

/* Each PIO latches levels and directions separately, even while the mux
 * selects a different function. Switching the mux exposes the saved value. */
void pio_pads_resolve(pio_pads_t *p)
{
    p->pin_dirs = p->legacy_dirs & p->legacy_mask;
    p->pin_levels = p->legacy_levels & p->legacy_mask;
    if (p->legacy_mask == UINT64_MAX) {
        return;
    }
    for (uint8_t i = 0; i < p->owner_count; i++) {
        const pio_sim_t *block = p->owners[i];
        if (block == NULL) {
            continue;
        }
        uint64_t mask = p->pio_func_mask[i] & ~p->legacy_mask;
        p->pin_dirs |= block->pin_dirs & mask;
        p->pin_levels |= block->pin_levels & mask;
    }
}

void pio_pads_begin(pio_sm_t *sm)
{
    sm->wrote_this_cycle = sm->sticky_dirs ? 0 : sm->sticky_mask;
    sm->dir_driven = sm->sticky_dirs ? sm->sticky_mask : 0;
    sm->out_pin_val = sm->sticky_value;
    sm->out_pin_oe = sm->sticky_value;
}

void pio_pads_write(pio_sim_t *pio, pio_sm_t *sm, uint8_t base, uint8_t count, uint32_t value,
                    bool directions, bool side)
{
    uint64_t mask = 0;
    uint64_t data = 0;
    for (uint8_t i = 0; i < count && i < PIO_SIM_PIN_WINDOW; i++) {
        uint64_t bit = UINT64_C(1) << phys_pin(pio, (uint8_t)(base + i));
        mask |= bit;
        if ((value & (UINT32_C(1) << i)) != 0U) {
            data |= bit;
        }
    }
    /* A new OUT/SET replaces the previous sticky write. Side-set overlays
     * it for this instruction only and wins where the masks overlap. */
    if (!side && sm->config.out_sticky) {
        sm->sticky_mask = mask;
        sm->sticky_value = data;
        sm->sticky_dirs = directions;
        pio_pads_begin(sm);
    } else if (directions) {
        sm->dir_driven |= mask;
        sm->out_pin_oe = merge(sm->out_pin_oe, data, mask);
    } else {
        sm->wrote_this_cycle |= mask;
        sm->out_pin_val = merge(sm->out_pin_val, data, mask);
    }
}

void pio_pads_commit(pio_sim_t *pio, uint8_t sm_mask)
{
    uint64_t levels = 0;
    uint64_t dirs = 0;
    /* RP2040 3.5.6.1 and RP2350 11.5.6.1: higher SM wins simultaneous
     * writes. With no write the corresponding latch holds. */
    for (uint8_t i = 0; i < PIO_SIM_NUM_SM; i++) {
        if ((sm_mask & (1U << i)) == 0U) {
            continue;
        }
        const pio_sm_t *s = &pio->sm[i];
        pio->pin_levels = merge(pio->pin_levels, s->out_pin_val, s->wrote_this_cycle);
        pio->pin_dirs = merge(pio->pin_dirs, s->out_pin_oe, s->dir_driven);
        levels |= s->wrote_this_cycle;
        dirs |= s->dir_driven;
    }
    pio->level_writes |= levels;
    pio->dir_writes |= dirs;
    write_legacy(pio, levels, dirs);
}

void pio_sim_sm_set_consecutive_pindirs(pio_sim_t *pio, uint8_t sm, uint8_t base, uint8_t count,
                                        bool is_out)
{
    (void)SM_IDX(sm);
    uint64_t mask = 0;
    for (uint8_t i = 0; i < count && i < PIO_SIM_PIN_WINDOW; i++) {
        mask |= UINT64_C(1) << phys_pin(pio, (uint8_t)(base + i));
    }
    pio->dir_writes |= mask;
    pio->pin_dirs = merge(pio->pin_dirs, is_out ? mask : 0U, mask);
    write_legacy(pio, 0, mask);
    pio_pads_resolve(pio->pads);
}

void pio_pads_sample(pio_sim_t *pio)
{
    uint64_t view = pads_input_view(pio->pads);
    pio->inputs = merge(pio->in_sync[1], view, pio->sync_bypass);
    pio->in_sync[1] = pio->in_sync[0];
    pio->in_sync[0] = view;
}

bool pio_input_level(const pio_sim_t *pio, uint8_t view)
{
    return (pio->inputs & (UINT64_C(1) << phys_pin(pio, view))) != 0U;
}

uint32_t pio_read_pins(const pio_sim_t *pio, uint8_t base, uint8_t count)
{
    uint32_t value = 0;
    for (uint8_t i = 0; i < count && i < PIO_SIM_PIN_WINDOW; i++) {
        if (pio_input_level(pio, (uint8_t)(base + i))) {
            value |= UINT32_C(1) << i;
        }
    }
    return value;
}

#if PIO_SIM_HAS_GPIO_BASE
bool pio_sim_try_set_gpio_base(pio_sim_t *pio, uint8_t base)
{
    if (pio == NULL || (base != 0U && base != 16U)) {
        return false;
    }
    if (base != pio->gpio_base) {
        for (uint8_t i = 0; i < PIO_SIM_INSN_COUNT; i++) {
            if (pio->program_length[i] != 0U) {
                return false;
            }
        }
        pio->gpio_base = base;
    }
    return true;
}

void pio_sim_set_gpio_base(pio_sim_t *pio, uint8_t base)
{
    (void)pio_sim_try_set_gpio_base(pio, (base >= 16U) ? 16U : 0U);
}

uint8_t pio_sim_get_gpio_base(const pio_sim_t *pio) { return pio->gpio_base; }
#endif

void pio_sim_sync_settle(pio_sim_t *pio)
{
    uint64_t view = pads_input_view(pio->pads);
    pio->inputs = view;
    pio->in_sync[0] = view;
    pio->in_sync[1] = view;
}

void pio_sim_set_pull_level(pio_sim_t *pio, uint64_t mask, bool level)
{
    /* Thin alias over the PADS_BANK0 pull bits: up = PUE, down = PDE. */
    if (level) {
        pio->pads->pad_pue |= mask;
        pio->pads->pad_pde &= ~mask;
    } else {
        pio->pads->pad_pde |= mask;
        pio->pads->pad_pue &= ~mask;
    }
}

void pio_sim_set_input_sync_bypass(pio_sim_t *pio, uint64_t mask) { pio->sync_bypass = mask; }
/* ── Pin access ────────────────────────────────────────────────────────────── */

bool pio_sim_get_pin(const pio_sim_t *pio, uint8_t pin)
{
    return (pio_pads_live(pio->pads) &
            ((uint64_t)1U << pio_checked_index(pin, PIO_SIM_NUM_PINS))) != 0U;
}

void pio_sim_set_pin(pio_sim_t *pio, uint8_t pin, bool level)
{
    uint64_t bit = (uint64_t)1U << pio_checked_index(pin, PIO_SIM_NUM_PINS);
    pio->pads->ext_drive |= bit; /* host now drives this pin */
    if (level) {
        pio->pads->ext_levels |= bit;
    } else {
        pio->pads->ext_levels &= ~bit;
    }
}

void pio_sim_release_pin(pio_sim_t *pio, uint8_t pin)
{
    pio->pads->ext_drive &= ~((uint64_t)1U << pio_checked_index(pin, PIO_SIM_NUM_PINS));
}

bool pio_sim_pin_is_pio_output(const pio_sim_t *pio, uint8_t pin)
{
    const pio_pads_t *p = pio->pads;
    uint64_t routes = p->legacy_mask;
    for (uint8_t i = 0; i < p->owner_count; i++) {
        if (p->owners[i] != NULL) {
            routes |= p->pio_func_mask[i];
        }
    }
#if PIO_SIM_HAS_PAD_ISO
    routes &= ~p->pad_iso;
#endif
    uint64_t bit = UINT64_C(1) << pio_checked_index(pin, PIO_SIM_NUM_PINS);
    return (routes & pad_enable(p, p->pin_dirs) & bit) != 0U;
}
