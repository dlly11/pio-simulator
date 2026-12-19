/* SPDX-License-Identifier: MIT */
#ifndef PIO_VCD_INTERNAL_H
#define PIO_VCD_INTERNAL_H
#include "pio_vcd.h"

typedef struct {
    FILE *stream;
    bool declare;
    bool initial;
    char prefix[16];
} pio_vcd_scope_t;

void pio_vcd_field(const pio_vcd_scope_t *scope, const char *name, unsigned width, uint64_t value,
                   uint64_t previous);
void pio_vcd_sm_fields(const pio_vcd_scope_t *scope, const pio_sm_snapshot_t *value,
                       const pio_sm_snapshot_t *previous);
#endif
