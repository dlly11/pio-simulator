/* SPDX-License-Identifier: MIT */
#ifndef PIO_OPERANDS_H
#define PIO_OPERANDS_H

#include "pio_encode.h"

/* The assembler and disassembler share the three-bit operand fields.
 * Unassigned entries are reserved and disassemble as raw words. */
static const char *const pio_sources[8] = {
    [PIO_SRC_PINS] = "pins", [PIO_SRC_X] = "x",           [PIO_SRC_Y] = "y",
    [PIO_SRC_NULL] = "null", [PIO_SRC_STATUS] = "status", [PIO_SRC_ISR] = "isr",
    [PIO_SRC_OSR] = "osr",
};

static const char *const pio_out_destinations[8] = {
    [PIO_OUT_DST_PINS] = "pins",
    [PIO_OUT_DST_X] = "x",
    [PIO_OUT_DST_Y] = "y",
    [PIO_OUT_DST_NULL] = "null",
    [PIO_OUT_DST_PINDIRS] = "pindirs",
    [PIO_OUT_DST_PC] = "pc",
    [PIO_OUT_DST_ISR] = "isr",
    [PIO_OUT_DST_EXEC] = "exec",
};

static const char *const pio_mov_destinations[8] = {
    [PIO_MOV_DST_PINS] = "pins",       [PIO_MOV_DST_X] = "x",   [PIO_MOV_DST_Y] = "y",
#if PIO_SIM_HAS_MOV_PINDIRS
    [PIO_MOV_DST_PINDIRS] = "pindirs",
#endif
    [PIO_MOV_DST_EXEC] = "exec",       [PIO_MOV_DST_PC] = "pc", [PIO_MOV_DST_ISR] = "isr",
    [PIO_MOV_DST_OSR] = "osr",
};

static const char *const pio_set_destinations[8] = {
    [PIO_DST_PINS] = "pins",
    [PIO_DST_X] = "x",
    [PIO_DST_Y] = "y",
    [PIO_DST_PINDIRS] = "pindirs",
};

#endif
