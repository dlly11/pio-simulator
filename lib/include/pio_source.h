/* SPDX-License-Identifier: MIT */
/** @file
 * Source locations and PC breakpoints for a loaded PIO program.
 */
#ifndef PIO_SOURCE_H
#define PIO_SOURCE_H

#include "pio_asm.h"
#include "pio_debug.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Borrow the block and paired assembly outputs. Discard this view and
 * any resolved breakpoints before replacing or unloading the program. */
typedef struct {
    const pio_sim_t *block;       /**< Block containing the allocation. */
    const pio_program_t *program; /**< Assembled program. */
    const pio_source_map_t *map;  /**< Map produced by the same assembly. */
    uint8_t offset;               /**< Actual load offset. */
} pio_source_view_t;

/** Look up a hardware PC. Failed lookups leave the destination untouched. */
bool pio_source_line(const pio_source_view_t *view, uint8_t pc, uint32_t *line);
/** Locate a stalled fetch. A pending EXEC or host word has no source line. */
bool pio_source_stall_line(const pio_source_view_t *view, uint8_t sm, uint32_t *line);
/** Resolve an exact, one-based instruction line, including .word. */
bool pio_source_break_line(const pio_source_view_t *view, uint8_t sm, uint32_t line,
                           pio_breakpoint_t *out);
/** Resolve a case-sensitive public or private label that points to a word. */
bool pio_source_break_label(const pio_source_view_t *view, uint8_t sm, const char *label,
                            pio_breakpoint_t *out);

#ifdef __cplusplus
}
#endif
#endif /* PIO_SOURCE_H */
