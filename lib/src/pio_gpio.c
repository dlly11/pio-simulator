/* SPDX-License-Identifier: MIT */
#include "pio_gpio.h"

#include "pio_sim_internal.h"

#include <stddef.h> /* NULL */

/* pad_cfg packing: DRIVE[1:0] | SLEWFAST<<2 | SCHMITT<<3. */
#define PAD_CFG_DRIVE_MASK 0x3U
#define PAD_CFG_SLEWFAST 0x4U
#define PAD_CFG_SCHMITT 0x8U

static uint64_t pin_bit(uint8_t pin)
{
    return (uint64_t)1U << pio_checked_index(pin, PIO_SIM_NUM_PINS);
}

static uint8_t pin_idx(uint8_t pin) { return pio_checked_index(pin, PIO_SIM_NUM_PINS); }

static void mask_set(uint64_t *m, uint64_t bit, bool on)
{
    if (on) {
        *m |= bit;
    } else {
        *m &= ~bit;
    }
}

/* ── FUNCSEL routing ───────────────────────────────────────────────────────── */

void pio_pads_apply_funcsel(pio_pads_t *p)
{
    for (uint8_t o = 0; o < PIO_SIM_NUM_PIO; o++) {
        p->pio_func_mask[o] = 0;
    }
    p->periph_sel_mask = 0;
    p->legacy_mask = 0;
    for (uint8_t i = 0; i < PIO_SIM_NUM_PINS; i++) {
        uint64_t bit = (uint64_t)1U << i;
        uint8_t f = p->funcsel[i];
        if (f == (uint8_t)PIO_GPIO_FUNC_LEGACY_ANY_PIO) {
            p->legacy_mask |= bit;
        } else if ((f >= (uint8_t)PIO_GPIO_FUNC_PIO0) &&
                   (f < (uint8_t)PIO_GPIO_FUNC_PIO0 + PIO_SIM_NUM_PIO)) {
            p->pio_func_mask[f - (uint8_t)PIO_GPIO_FUNC_PIO0] |= bit;
        } else if (f != (uint8_t)PIO_GPIO_FUNC_NULL) {
            p->periph_sel_mask |= bit; /* some other (non-PIO) function */
        } else {
            /* FUNC_NULL: nothing drives the pad through the mux. */
        }
    }
    pio_pads_resolve(p);
}

bool pio_sim_gpio_init(pio_sim_t *pio, uint8_t pin)
{
    if (pio == NULL || pin >= PIO_SIM_NUM_PINS) {
        return false;
    }
    for (uint8_t i = 0; i < pio->pads->owner_count; i++) {
        if (pio->pads->owners[i] == pio) {
            pio_sim_pad_set_input_enable(pio, pin, true);
            pio_sim_pad_set_output_disable(pio, pin, false);
            pio_sim_gpio_set_outover(pio, pin, PIO_GPIO_OVERRIDE_NORMAL);
            pio_sim_gpio_set_oeover(pio, pin, PIO_GPIO_OVERRIDE_NORMAL);
            pio_sim_gpio_set_inover(pio, pin, PIO_GPIO_OVERRIDE_NORMAL);
            pio_sim_gpio_set_function(pio, pin, (pio_gpio_func_t)(PIO_GPIO_FUNC_PIO0 + i));
#if PIO_SIM_HAS_PAD_ISO
            pio_sim_pad_set_iso(pio, pin, false);
#endif
            return true;
        }
    }
    return false;
}

void pio_sim_gpio_set_function(pio_sim_t *pio, uint8_t pin, pio_gpio_func_t f)
{
    /* FUNCSEL is a 5-bit hardware field, so real silicon truncates any wider
     * value; mirror that (keeping the simulator-only LEGACY_ANY_PIO sentinel)
     * so the getter never returns a value outside the documented enum. */
    uint8_t raw = (f == PIO_GPIO_FUNC_LEGACY_ANY_PIO) ? (uint8_t)f : (uint8_t)((uint8_t)f & 0x1FU);
    pio->pads->funcsel[pin_idx(pin)] = raw;
    pio_pads_apply_funcsel(pio->pads);
}

pio_gpio_func_t pio_sim_gpio_get_function(const pio_sim_t *pio, uint8_t pin)
{
    return (pio_gpio_func_t)pio->pads->funcsel[pin_idx(pin)];
}

static void set_override(uint64_t *inv, uint64_t *low, uint64_t *high, uint64_t bit,
                         pio_gpio_override_t o)
{
    mask_set(inv, bit, o == PIO_GPIO_OVERRIDE_INVERT);
    mask_set(low, bit, o == PIO_GPIO_OVERRIDE_LOW);
    mask_set(high, bit, o == PIO_GPIO_OVERRIDE_HIGH);
}

void pio_sim_gpio_set_outover(pio_sim_t *pio, uint8_t pin, pio_gpio_override_t o)
{
    pio_pads_t *p = pio->pads;
    set_override(&p->outover_inv, &p->outover_low, &p->outover_high, pin_bit(pin), o);
}

void pio_sim_gpio_set_oeover(pio_sim_t *pio, uint8_t pin, pio_gpio_override_t o)
{
    pio_pads_t *p = pio->pads;
    set_override(&p->oeover_inv, &p->oeover_low, &p->oeover_high, pin_bit(pin), o);
}

void pio_sim_gpio_set_inover(pio_sim_t *pio, uint8_t pin, pio_gpio_override_t o)
{
    pio_pads_t *p = pio->pads;
    set_override(&p->inover_inv, &p->inover_low, &p->inover_high, pin_bit(pin), o);
}

static pio_gpio_override_t get_override(uint64_t inv, uint64_t low, uint64_t high, uint64_t bit)
{
    if ((high & bit) != 0U) {
        return PIO_GPIO_OVERRIDE_HIGH;
    }
    if ((low & bit) != 0U) {
        return PIO_GPIO_OVERRIDE_LOW;
    }
    if ((inv & bit) != 0U) {
        return PIO_GPIO_OVERRIDE_INVERT;
    }
    return PIO_GPIO_OVERRIDE_NORMAL;
}

pio_gpio_override_t pio_sim_gpio_get_outover(const pio_sim_t *pio, uint8_t pin)
{
    const pio_pads_t *p = pio->pads;
    return get_override(p->outover_inv, p->outover_low, p->outover_high, pin_bit(pin));
}

pio_gpio_override_t pio_sim_gpio_get_oeover(const pio_sim_t *pio, uint8_t pin)
{
    const pio_pads_t *p = pio->pads;
    return get_override(p->oeover_inv, p->oeover_low, p->oeover_high, pin_bit(pin));
}

pio_gpio_override_t pio_sim_gpio_get_inover(const pio_sim_t *pio, uint8_t pin)
{
    const pio_pads_t *p = pio->pads;
    return get_override(p->inover_inv, p->inover_low, p->inover_high, pin_bit(pin));
}

void pio_sim_gpio_set_periph_output(pio_sim_t *pio, uint8_t pin, bool oe, bool level)
{
    pio_pads_t *p = pio->pads;
    uint64_t bit = pin_bit(pin);
    mask_set(&p->periph_oe, bit, oe);
    mask_set(&p->periph_level, bit, level);
}

void pio_sim_gpio_get_periph_output(const pio_sim_t *pio, uint8_t pin, bool *oe, bool *level)
{
    uint64_t bit = pin_bit(pin);
    if (oe != NULL) {
        *oe = (pio->pads->periph_oe & bit) != 0U;
    }
    if (level != NULL) {
        *level = (pio->pads->periph_level & bit) != 0U;
    }
}

/* ── Pad registers ─────────────────────────────────────────────────────────── */

void pio_sim_pad_set_input_enable(pio_sim_t *pio, uint8_t pin, bool ie)
{
    mask_set(&pio->pads->pad_ie, pin_bit(pin), ie);
}

void pio_sim_pad_set_output_disable(pio_sim_t *pio, uint8_t pin, bool od)
{
    mask_set(&pio->pads->pad_od, pin_bit(pin), od);
}

bool pio_sim_pad_get_input_enable(const pio_sim_t *pio, uint8_t pin)
{
    return (pio->pads->pad_ie & pin_bit(pin)) != 0U;
}

bool pio_sim_pad_get_output_disable(const pio_sim_t *pio, uint8_t pin)
{
    return (pio->pads->pad_od & pin_bit(pin)) != 0U;
}

void pio_sim_pad_set_pulls(pio_sim_t *pio, uint8_t pin, bool up, bool down)
{
    pio_pads_t *p = pio->pads;
    uint64_t bit = pin_bit(pin);
    if (up && down) {
        mask_set(&p->keep_state, bit, (pio_pads_live(p) & bit) != 0U);
    }
    mask_set(&p->pad_pue, bit, up);
    mask_set(&p->pad_pde, bit, down);
}

void pio_sim_pad_get_pulls(const pio_sim_t *pio, uint8_t pin, bool *up, bool *down)
{
    if (up != NULL) {
        *up = (pio->pads->pad_pue & pin_bit(pin)) != 0U;
    }
    if (down != NULL) {
        *down = (pio->pads->pad_pde & pin_bit(pin)) != 0U;
    }
}

void pio_sim_pad_set_drive(pio_sim_t *pio, uint8_t pin, uint8_t drive)
{
    uint8_t *cfg = &pio->pads->pad_cfg[pin_idx(pin)];
    *cfg = (uint8_t)((*cfg & ~PAD_CFG_DRIVE_MASK) | (drive & PAD_CFG_DRIVE_MASK));
}

void pio_sim_pad_set_slew_fast(pio_sim_t *pio, uint8_t pin, bool fast)
{
    uint8_t *cfg = &pio->pads->pad_cfg[pin_idx(pin)];
    *cfg = fast ? (uint8_t)(*cfg | PAD_CFG_SLEWFAST) : (uint8_t)(*cfg & ~PAD_CFG_SLEWFAST);
}

void pio_sim_pad_set_schmitt(pio_sim_t *pio, uint8_t pin, bool enable)
{
    uint8_t *cfg = &pio->pads->pad_cfg[pin_idx(pin)];
    *cfg = enable ? (uint8_t)(*cfg | PAD_CFG_SCHMITT) : (uint8_t)(*cfg & ~PAD_CFG_SCHMITT);
}

uint8_t pio_sim_pad_get_drive(const pio_sim_t *pio, uint8_t pin)
{
    return pio->pads->pad_cfg[pin_idx(pin)] & PAD_CFG_DRIVE_MASK;
}

bool pio_sim_pad_get_slew_fast(const pio_sim_t *pio, uint8_t pin)
{
    return (pio->pads->pad_cfg[pin_idx(pin)] & PAD_CFG_SLEWFAST) != 0U;
}

bool pio_sim_pad_get_schmitt(const pio_sim_t *pio, uint8_t pin)
{
    return (pio->pads->pad_cfg[pin_idx(pin)] & PAD_CFG_SCHMITT) != 0U;
}

#if PIO_SIM_HAS_PAD_ISO
void pio_sim_pad_set_iso(pio_sim_t *pio, uint8_t pin, bool iso)
{
    pio_pads_t *p = pio->pads;
    uint64_t bit = pin_bit(pin);
    if (iso && ((p->pad_iso & bit) == 0U)) {
        /* Raising ISO: latch the pad's current chip-side drive. Compute it
         * with ISO still clear so the live value is captured. */
        uint64_t oe;
        uint64_t lvl;
        pio_pads_chip_drive(p, &oe, &lvl);
        mask_set(&p->iso_oe, bit, (oe & bit) != 0U);
        mask_set(&p->iso_levels, bit, (lvl & bit) != 0U);
        mask_set(&p->iso_ie, bit, (p->pad_ie & bit) != 0U);
        /* An isolated bus keeper holds a fixed pull selection (RP2350 §9.6.1). */
        bool up = (p->pad_pue & bit) != 0U;
        bool down = (p->pad_pde & bit) != 0U;
        if (up && down) {
            up = (pio_pads_live(p) & bit) != 0U;
            down = !up;
        }
        mask_set(&p->iso_pue, bit, up);
        mask_set(&p->iso_pde, bit, down);
    }
    mask_set(&p->pad_iso, bit, iso);
}

bool pio_sim_pad_get_iso(const pio_sim_t *pio, uint8_t pin)
{
    return (pio->pads->pad_iso & pin_bit(pin)) != 0U;
}
#endif

void pio_sim_pads_reset_hw(pio_sim_t *pio)
{
    pio_pads_t *p = pio->pads;
    p->pad_ie = PIO_SIM_HAS_PAD_ISO ? 0 : UINT64_MAX;
    p->pad_od = 0;
    p->pad_pue = 0;
    p->pad_pde = ~(uint64_t)0; /* datasheet reset: pull-down enabled */
    p->keep_state = 0;
    for (uint8_t i = 0; i < PIO_SIM_NUM_PINS; i++) {
        p->pad_cfg[i] = (uint8_t)(1U /* DRIVE=4mA */ | PAD_CFG_SCHMITT);
    }
#if PIO_SIM_HAS_PAD_ISO
    /* Datasheet reset holds pads isolated until software releases them; the
     * latched drive is hi-Z. */
    p->pad_iso = ~(uint64_t)0;
    p->iso_ie = p->pad_ie;
    p->iso_pue = p->pad_pue;
    p->iso_pde = p->pad_pde;
    p->iso_oe = 0;
    p->iso_levels = 0;
#endif
}
