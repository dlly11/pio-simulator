/* SPDX-License-Identifier: MIT */
#include "pio_source.h"
#include "pio_asm_internal.h"

#include <string.h>

static bool valid_view(const pio_source_view_t *v)
{
    return v != NULL && v->map != NULL && v->program != NULL &&
           v->map->count == v->program->count && v->map->label_count <= PIO_ASM_MAX_LABELS &&
           pa_program_loaded(v->block, v->program, v->offset);
}

bool pio_source_line(const pio_source_view_t *view, uint8_t pc, uint32_t *line)
{
    if (line == NULL || !valid_view(view) || pc < view->offset ||
        pc - view->offset >= view->map->count) {
        return false;
    }
    *line = view->map->line[pc - view->offset];
    return true;
}

bool pio_source_stall_line(const pio_source_view_t *view, uint8_t sm, uint32_t *line)
{
    if (view == NULL || view->block == NULL || sm >= PIO_SIM_NUM_SM) {
        return false;
    }
    const pio_sm_t *s = &view->block->sm[sm];
    return s->stalled && !s->exec_pending && s->last_pc < PIO_SIM_INSN_COUNT &&
           s->last_insn == view->block->insn[s->last_pc] && pio_source_line(view, s->last_pc, line);
}

bool pio_source_break_line(const pio_source_view_t *view, uint8_t sm, uint32_t line,
                           pio_breakpoint_t *out)
{
    if (out == NULL || sm >= PIO_SIM_NUM_SM || line == 0U || !valid_view(view)) {
        return false;
    }
    for (uint8_t i = 0; i < view->map->count; i++) {
        if (view->map->line[i] == line) {
            *out = (pio_breakpoint_t){PIO_BREAK_PC, sm, (uint8_t)(view->offset + i)};
            return true;
        }
    }
    return false;
}

bool pio_source_break_label(const pio_source_view_t *view, uint8_t sm, const char *label,
                            pio_breakpoint_t *out)
{
    if (out == NULL || label == NULL || sm >= PIO_SIM_NUM_SM || !valid_view(view)) {
        return false;
    }
    for (uint8_t i = 0; i < view->map->label_count; i++) {
        const pio_source_label_t *l = &view->map->labels[i];
        if (l->index < view->map->count && strcmp(label, l->name) == 0) {
            *out = (pio_breakpoint_t){PIO_BREAK_PC, sm, (uint8_t)(view->offset + l->index)};
            return true;
        }
    }
    return false;
}
