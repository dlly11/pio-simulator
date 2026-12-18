/* SPDX-License-Identifier: MIT */
#ifndef PIO_EXAMPLE_H
#define PIO_EXAMPLE_H

#include "pio.h"

#include <stdio.h>
#include <stdlib.h>

/* Keep checks active in release builds. */
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            (void)fprintf(stderr, "%s line %d failed %s\n", __FILE__, __LINE__, #condition);       \
            return EXIT_FAILURE;                                                                   \
        }                                                                                          \
    } while (0)

/* For examples using a single program per block. See 09 for shared memory. */
static inline bool example_load(pio_sim_t *pio, uint8_t sm, const char *source)
{
    pio_program_t program;
    if (!pio_asm_assemble(source, NULL, &program)) {
        (void)fprintf(stderr, "Assembly failed on line %d (%s)\n", program.error_line,
                      program.error);
        return false;
    }
    if (!pio_asm_load_program_at_origin(pio, sm, &program)) {
        return false;
    }
    pio_asm_apply_program_config(pio, sm, &program);
    return true;
}

#endif
