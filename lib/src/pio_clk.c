/*
 * SPDX-License-Identifier: MIT
 * pio_clk.c: clk_sys clock-tree model (see pio_clk.h).
 */

#include "pio_clk_internal.h"

#include <string.h>

/* clk_sys fractional divider width comes from the platform config gate. */
#define CLK_DIV_FRAC_BITS PIO_SIM_CLK_SYS_DIV_FRAC_BITS
#define CLK_DIV_INT_MAX PIO_SIM_CLK_SYS_DIV_INT_MAX

void pio_clk_init_default(pio_clk_tree_t *t)
{
    (void)memset(t, 0, sizeof(*t));
    t->xosc_hz = 12000000U;
    t->pll_refdiv = 1;
    t->pll_fbdiv = 125; /* VCO = 1500 MHz on a 12 MHz crystal */
    t->pll_postdiv1 = PIO_SIM_CLK_SYS_BOOT_POSTDIV1;
    t->pll_postdiv2 = 2;
    t->clksys_div_int = 1;
    t->clksys_div_frac = 0;
    t->bypass_pll = false;
}

uint64_t pio_clk_vco_hz(const pio_clk_tree_t *t)
{
    if (t->pll_refdiv == 0U) {
        return 0;
    }
    if (t->pll_fbdiv != 0U && t->xosc_hz > (UINT64_MAX - (t->pll_refdiv / 2U)) / t->pll_fbdiv) {
        return 0;
    }
    return ((t->xosc_hz * t->pll_fbdiv) + (t->pll_refdiv / 2U)) / t->pll_refdiv;
}

pio_clk_err_t pio_clk_validate(const pio_clk_tree_t *t)
{
    if ((t->xosc_hz < 1000000ULL) || (t->xosc_hz > PIO_SIM_XOSC_MAX_HZ)) {
        return PIO_CLK_ERR_XOSC_RANGE;
    }
    if ((t->clksys_div_int == 0U) || (t->clksys_div_int > CLK_DIV_INT_MAX) ||
        (t->clksys_div_frac >> CLK_DIV_FRAC_BITS) != 0U) {
        return PIO_CLK_ERR_DIV_RANGE;
    }
#if PIO_SIM_PIO_VERSION == 0
    /* RP2040 §2.15.3.3: clk_sys divides by 1 or by at least 2. */
    if (t->clksys_div_int == 1U && t->clksys_div_frac != 0U) {
        return PIO_CLK_ERR_DIV_RANGE;
    }
#endif
    if (t->bypass_pll) {
        return PIO_CLK_OK; /* PLL parameters unused */
    }
    if ((t->pll_refdiv < 1U) || (t->pll_refdiv > 63U) ||
        ((t->xosc_hz / t->pll_refdiv) < 5000000ULL)) {
        return PIO_CLK_ERR_REFDIV_RANGE;
    }
    if ((t->pll_fbdiv < 16U) || (t->pll_fbdiv > 320U)) {
        return PIO_CLK_ERR_FBDIV_RANGE;
    }
    /* Cross-multiply to check limits before rounding fractional hertz. */
    uint64_t vco_num = t->xosc_hz * t->pll_fbdiv;
    if (vco_num < PIO_SIM_PLL_VCO_MIN_HZ * t->pll_refdiv ||
        vco_num > PIO_SIM_PLL_VCO_MAX_HZ * t->pll_refdiv) {
        return PIO_CLK_ERR_VCO_RANGE;
    }
    if ((t->pll_postdiv1 < 1U) || (t->pll_postdiv1 > 7U) || (t->pll_postdiv2 < 1U) ||
        (t->pll_postdiv2 > 7U)) {
        return PIO_CLK_ERR_POSTDIV_RANGE;
    }
    if (vco_num > PIO_SIM_PLL_SYS_MAX_HZ * t->pll_refdiv * t->pll_postdiv1 * t->pll_postdiv2) {
        return PIO_CLK_ERR_SYS_RANGE;
    }
    return PIO_CLK_OK;
}

pio_clk_err_t pio_clk_configure_pll(pio_clk_tree_t *t, uint16_t refdiv, uint16_t fbdiv,
                                    uint8_t postdiv1, uint8_t postdiv2)
{
    pio_clk_tree_t trial = *t;
    trial.pll_refdiv = refdiv;
    trial.pll_fbdiv = fbdiv;
    trial.pll_postdiv1 = postdiv1;
    trial.pll_postdiv2 = postdiv2;
    trial.bypass_pll = false;
    pio_clk_err_t err = pio_clk_validate(&trial);
    if (err == PIO_CLK_OK) {
        *t = trial;
    }
    return err;
}

static pio_clk_ratio_t sys_clock(const pio_clk_tree_t *t)
{
    if (pio_clk_validate(t) != PIO_CLK_OK) {
        return (pio_clk_ratio_t){0, 1};
    }
    pio_clk_ratio_t clock = {
        t->xosc_hz << CLK_DIV_FRAC_BITS,
        ((uint64_t)t->clksys_div_int << CLK_DIV_FRAC_BITS) | t->clksys_div_frac,
    };
    if (!t->bypass_pll) {
        clock.num *= t->pll_fbdiv;
        clock.den *= (uint64_t)t->pll_refdiv * t->pll_postdiv1 * t->pll_postdiv2;
    }
    return clock;
}

uint64_t pio_clk_sys_hz(const pio_clk_tree_t *t)
{
    pio_clk_ratio_t clock = sys_clock(t);
    return (clock.num + (clock.den / 2U)) / clock.den;
}

/* Divide value * mul by div, using long division when the product exceeds
 * 64 bits. The reduced clock ratios below keep 2 * remainder + mul in range. */
static uint64_t mul_div_floor(uint64_t value, uint64_t mul, uint64_t div, uint64_t *remainder)
{
    uint64_t whole = 0;
    uint64_t rem = 0;
    if (value <= UINT64_MAX / mul) {
        uint64_t product = value * mul;
        whole = product / div;
        rem = product % div;
    } else {
        for (uint64_t bit = UINT64_C(1) << 63U; bit != 0U; bit >>= 1U) {
            rem = (rem * 2U) + ((value & bit) ? mul : 0U);
            uint64_t add = rem / div;
            rem %= div;
            if (whole > (UINT64_MAX - add) / 2U) {
                *remainder = 0;
                return UINT64_MAX;
            }
            whole = (whole * 2U) + add;
        }
    }
    *remainder = rem;
    return whole;
}

static uint64_t scale_time(uint64_t value, uint64_t mul, uint64_t div, bool round_up)
{
    if (div == 0U || mul == 0U) {
        return 0;
    }
    uint64_t rem;
    uint64_t whole = mul_div_floor(value, mul, div, &rem);
    bool increment = round_up ? rem != 0U : rem >= div - rem;
    return increment && whole < UINT64_MAX ? whole + 1U : whole;
}

uint64_t pio_clk_ps_to_ticks(uint64_t ps, uint32_t hz)
{
    return scale_time(ps, hz, UINT64_C(1000000000000), false);
}

static uint64_t gcd(uint64_t a, uint64_t b)
{
    while (b != 0U) {
        uint64_t next = a % b;
        a = b;
        b = next;
    }
    return a;
}

pio_clk_ratio_t pio_clk_sys_ratio(const pio_clk_tree_t *t)
{
    /* Reduce once per trace so ordinary integer rates have denominator one. */
    pio_clk_ratio_t clock = sys_clock(t);
    uint64_t common = gcd(clock.num, clock.den);
    return (pio_clk_ratio_t){clock.num / common, clock.den / common};
}

bool pio_clk_time_ps(uint64_t ticks, pio_clk_ratio_t rate, uint64_t *result)
{
    if (rate.num == 0U || rate.den == 0U) {
        return false;
    }
    /* Scaling the denominator by 10^12 can overflow. Carry the exact
     * remainder through seconds and nanoseconds. The numerator is below
     * 2^50 for either chip, so the final factor of 1000 fits directly. */
    uint64_t rem;
    uint64_t seconds = mul_div_floor(ticks, rate.den, rate.num, &rem);
    uint64_t ns = mul_div_floor(rem, UINT64_C(1000000000), rate.num, &rem);
    uint64_t ps = (ns * 1000U) + ((rem * 1000U + rate.num / 2U) / rate.num);
    const uint64_t second = UINT64_C(1000000000000);
    if (seconds > (UINT64_MAX - ps) / second) {
        return false;
    }
    *result = (seconds * second) + ps;
    return true;
}

static uint64_t convert(const pio_clk_tree_t *t, uint64_t value, uint64_t per_second, bool to_ticks)
{
    pio_clk_ratio_t clock = sys_clock(t);
    /* Cancel before multiplying. REF_DIV <= 10, POSTDIV1 × POSTDIV2 <= 49 and
     * CLK_SYS_DIV is 32 bits. Even at 1 ns resolution den stays below 2^62. */
    uint64_t common = gcd(clock.num, per_second);
    uint64_t ticks = clock.num / common;
    uint64_t time_units = clock.den * (per_second / common);
    return to_ticks ? scale_time(value, ticks, time_units, true)
                    : scale_time(value, time_units, ticks, false);
}

uint64_t pio_clk_ticks_to_ns(const pio_clk_tree_t *t, uint64_t ticks)
{
    return convert(t, ticks, 1000000000ULL, false);
}

uint64_t pio_clk_ticks_to_us(const pio_clk_tree_t *t, uint64_t ticks)
{
    return convert(t, ticks, 1000000ULL, false);
}

uint64_t pio_clk_ns_to_ticks(const pio_clk_tree_t *t, uint64_t ns)
{
    return convert(t, ns, 1000000000ULL, true);
}

uint64_t pio_clk_us_to_ticks(const pio_clk_tree_t *t, uint64_t us)
{
    return convert(t, us, 1000000ULL, true);
}
