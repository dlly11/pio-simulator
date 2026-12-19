/* SPDX-License-Identifier: MIT */
#include "pio_asm_internal.h"

#include <stddef.h>

static bool fits(const pio_program_t *prog, uint8_t offset)
{
    return prog != NULL && prog->ok && prog->count > 0U &&
           (unsigned)offset + prog->count <= PIO_SIM_INSN_COUNT &&
           prog->wrap_bottom < prog->count && prog->wrap_top < prog->count &&
           prog->sideset_bits <= 5U && (!prog->sideset_opt || prog->sideset_bits != 0U) &&
           prog->pio_version <= PIO_SIM_PIO_VERSION;
}

static bool loadable(const pio_sim_t *pio, const pio_program_t *prog, uint8_t offset)
{
    if (pio == NULL || !fits(prog, offset)) {
        return false;
    }
    uint8_t ranges = 3U; /* GPIO 0–31 */
#if PIO_SIM_HAS_GPIO_BASE
    if (pio->gpio_base != 0U) {
        ranges = 6U; /* GPIO 16–47 */
    }
#endif
    return (prog->used_gpio_ranges & ranges) == prog->used_gpio_ranges;
}

static uint16_t relocate(const pio_sim_t *pio, uint16_t word, uint8_t offset)
{
    if ((word >> 13U) == PIO_OP_JMP) {
        return (uint16_t)((word & 0xFFE0U) | ((word + offset) & 31U));
    }
#if PIO_SIM_HAS_GPIO_BASE
    /* Subtracting GPIOBASE modulo 32 toggles bit 4 for the upper window. */
    if ((word >> 13U) == PIO_OP_WAIT && ((word >> 5U) & 3U) == PIO_WAIT_GPIO) {
        return (uint16_t)(word ^ pio->gpio_base);
    }
#else
    (void)pio;
#endif
    return word;
}

static void load(pio_sim_t *pio, const pio_program_t *prog, uint8_t offset)
{
    uint16_t words[PIO_ASM_MAX_INSNS] = {0};
    for (uint8_t i = 0; i < prog->count; i++) {
        words[i] = relocate(pio, prog->insns[i], offset);
    }
    pio_sim_load(pio, offset, words, prog->count);
    pio->program_length[offset] = prog->count;
}

bool pio_sim_can_add_program_at_offset(const pio_sim_t *pio, const pio_program_t *prog,
                                       uint8_t offset)
{
    if (!loadable(pio, prog, offset) || (prog->has_origin && prog->origin != offset)) {
        return false;
    }
    for (uint8_t i = 0; i < prog->count; i++) {
        if (pio->insn_used[offset + i]) {
            return false;
        }
    }
    return true;
}

static int find_offset(const pio_sim_t *pio, const pio_program_t *prog)
{
    if (!loadable(pio, prog, 0)) {
        return -1;
    }
    if (prog->has_origin) {
        return pio_sim_can_add_program_at_offset(pio, prog, prog->origin) ? (int)prog->origin : -1;
    }
    /* Like pio_add_program, search downwards from the highest fitting address. */
    for (int i = (int)PIO_SIM_INSN_COUNT - prog->count; i >= 0; i--) {
        if (pio_sim_can_add_program_at_offset(pio, prog, (uint8_t)i)) {
            return i;
        }
    }
    return -1;
}

bool pio_sim_can_add_program(const pio_sim_t *pio, const pio_program_t *prog)
{
    return find_offset(pio, prog) >= 0;
}

int pio_sim_add_program_at_offset(pio_sim_t *pio, const pio_program_t *prog, uint8_t offset)
{
    if (!pio_sim_can_add_program_at_offset(pio, prog, offset)) {
        return -1;
    }
    load(pio, prog, offset);
    return offset;
}

int pio_sim_add_program(pio_sim_t *pio, const pio_program_t *prog)
{
    int offset = find_offset(pio, prog);
    if (offset >= 0) {
        load(pio, prog, (uint8_t)offset);
    }
    return offset;
}

int pio_sim_add_program_and_init_sm(pio_sim_t *pio, uint8_t sm, const pio_program_t *prog)
{
    int offset = find_offset(pio, prog);
    pio_sm_config config;
    if (offset < 0 || !pio_asm_get_program_config(prog, (uint8_t)offset, &config) ||
        !pio_sim_sm_try_init(pio, sm, (uint8_t)offset, &config)) {
        return -1;
    }
    /* Placement is guaranteed. Leave even unused instruction words intact on failure. */
    load(pio, prog, (uint8_t)offset);
    return offset;
}

bool pa_program_loaded(const pio_sim_t *pio, const pio_program_t *prog, uint8_t offset)
{
    if (!loadable(pio, prog, offset) || pio->program_length[offset] != prog->count) {
        return false;
    }
    for (uint8_t i = 0; i < prog->count; i++) {
        if (pio->insn[offset + i] != relocate(pio, prog->insns[i], offset)) {
            return false;
        }
    }
    return true;
}

bool pio_sim_remove_program(pio_sim_t *pio, const pio_program_t *prog, uint8_t offset)
{
    if (!pa_program_loaded(pio, prog, offset)) {
        return false;
    }
    pio->program_length[offset] = 0;
    for (uint8_t i = 0; i < prog->count; i++) {
        pio->insn_used[offset + i] = false;
    }
    return true;
}

void pio_sim_clear_instruction_memory(pio_sim_t *pio)
{
    for (uint8_t i = 0; i < PIO_SIM_INSN_COUNT; i++) {
        pio->insn[i] = pio_sim_encode_jmp(PIO_COND_ALWAYS, i);
        pio->insn_used[i] = false;
        pio->program_length[i] = 0;
    }
}

static void apply_wrap_and_sideset(const pio_program_t *prog, uint8_t offset, pio_sm_config *c)
{
    sm_config_set_wrap(c, (uint8_t)(offset + prog->wrap_bottom),
                       (uint8_t)(offset + prog->wrap_top));
    sm_config_set_sideset(c, prog->sideset_bits, prog->sideset_opt, prog->sideset_pindirs);
}

bool pio_asm_load_program(pio_sim_t *pio, uint8_t sm, uint8_t offset, const pio_program_t *prog)
{
    if (sm >= PIO_SIM_NUM_SM || !loadable(pio, prog, offset)) {
        return false;
    }
    load(pio, prog, offset);
    pio_sm_config c = pio_sim_sm_get_config(pio, sm);
    apply_wrap_and_sideset(prog, offset, &c);
    pio_sim_sm_set_config(pio, sm, &c);
    pio_sim_sm_set_pc(pio, sm, offset);
    return true;
}

bool pio_asm_load_program_at_origin(pio_sim_t *pio, uint8_t sm, const pio_program_t *prog)
{
    uint8_t offset = prog != NULL && prog->has_origin ? prog->origin : 0U;
    return pio_asm_load_program(pio, sm, offset, prog);
}

static void apply_directives(const pio_program_t *prog, pio_sm_config *c)
{
    if (prog->has_clock_div) {
        uint32_t fixed = pa_clock_div_fixed(prog->clock_div);
        if (fixed != 0U) {
            sm_config_set_clkdiv_int_frac(c, (uint16_t)(fixed >> 8U), (uint8_t)fixed);
        }
    }
    if (prog->has_fifo_join) {
        sm_config_set_fifo_join(c, prog->fifo_join);
    }
    if (prog->has_mov_status) {
        sm_config_set_mov_status(c, prog->mov_status_sel, prog->mov_status_n);
    }
    if (prog->in_cfg.set) {
        sm_config_set_in_shift(c, prog->in_cfg.dir == PIO_SHIFT_RIGHT, prog->in_cfg.autoshift,
                               prog->in_cfg.threshold);
#if PIO_SIM_HAS_IN_PIN_COUNT
        /* RP2350 only; RP2040 has no IN pin count, so the .in count is ignored there. */
        sm_config_set_in_pin_count(c, prog->in_cfg.count);
#endif
    }
    if (prog->out_cfg.set) {
        sm_config_set_out_shift(c, prog->out_cfg.dir == PIO_SHIFT_RIGHT, prog->out_cfg.autoshift,
                                prog->out_cfg.threshold);
        sm_config_set_out_pin_count(c, prog->out_cfg.count);
    }
    if (prog->set_cfg.set) {
        sm_config_set_set_pin_count(c, prog->set_cfg.count);
    }
}

bool pio_asm_get_program_config(const pio_program_t *prog, uint8_t offset, pio_sm_config *config)
{
    if (config == NULL || !fits(prog, offset)) {
        return false;
    }
    *config = pio_get_default_sm_config();
    apply_wrap_and_sideset(prog, offset, config);
    apply_directives(prog, config);
    return true;
}

void pio_asm_apply_program_config(pio_sim_t *pio, uint8_t sm, const pio_program_t *prog)
{
    if (pio == NULL || sm >= PIO_SIM_NUM_SM || prog == NULL || !prog->ok) {
        return;
    }
    pio_sm_config c = pio_sim_sm_get_config(pio, sm);
    apply_directives(prog, &c);
    pio_sim_sm_set_config(pio, sm, &c);
}
