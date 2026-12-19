/* SPDX-License-Identifier: MIT */
/** @file
 * Assemble one named program from PIO source, then place it and configure
 * a state machine. See docs/assembler.md for the language and storage limits.
 */
#ifndef PIO_ASM_H
#define PIO_ASM_H

#include "pio_sim.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIO_ASM_MAX_INSNS PIO_SIM_INSN_COUNT /**< Largest program in words. */
#define PIO_ASM_NAME_LEN 32U                 /**< Identifier capacity including NUL. */
#define PIO_ASM_ERR_LEN 128U                 /**< Diagnostic capacity including NUL. */
#define PIO_ASM_MAX_PUBLIC 8U                /**< Public labels per program. */
#define PIO_ASM_MAX_LABELS 32U               /**< All labels in a source map. */
#define PIO_ASM_MAX_DEFINES 32U              /**< Definitions visible to one program. */

/** A label from the selected program, including private labels. */
typedef struct {
    char name[PIO_ASM_NAME_LEN]; /**< Source spelling. */
    uint32_t line;               /**< One-based declaration line. */
    uint8_t index;               /**< Relative word index. */
    bool is_public;              /**< Marked public in the source. */
} pio_source_label_t;

/** Optional assembly output. No fields borrow storage from the input text. */
typedef struct {
    uint32_t line[PIO_ASM_MAX_INSNS];              /**< Source line of each emitted word. */
    pio_source_label_t labels[PIO_ASM_MAX_LABELS]; /**< Labels in declaration order. */
    uint8_t count;                                 /**< Number of words. */
    uint8_t label_count;                           /**< Number of labels. */
} pio_source_map_t;

/** One exported .define. Label references remain relative to program start. */
typedef struct {
    char name[PIO_ASM_NAME_LEN]; /**< Source spelling without program prefix. */
    uint32_t value;              /**< Evaluated 32-bit pattern. */
    uint32_t line;               /**< One-based declaration line. */
    bool global;                 /**< Declared before the first program. */
} pio_asm_constant_t;

/** Public file and program constants. */
typedef struct pio_asm_constants {
    pio_asm_constant_t entries[PIO_ASM_MAX_DEFINES]; /**< Declaration order. */
    uint8_t count;                                   /**< Number of exported constants. */
} pio_asm_constants_t;

/** Public label and its offset from the start of the program. */
typedef struct {
    char name[PIO_ASM_NAME_LEN]; /**< Label identifier (NUL-terminated). */
    uint8_t index;               /**< Instruction index of the label, relative to program start. */
} pio_public_label_t;

/** Pin count and optional shift settings from .in, .out or .set. */
typedef struct {
    bool set;            /**< Directive is present. */
    uint8_t count;       /**< Pin count. */
    pio_shift_dir_t dir; /**< Shift direction. */
    bool autoshift;      /**< Autopush or autopull enabled. */
    uint8_t threshold;   /**< Shift threshold in bits. Zero encodes 32. */
} pio_asm_pin_config_t;

/** Assembled program, configuration and diagnostics. */
typedef struct {
    uint16_t insns[PIO_ASM_MAX_INSNS]; /**< Assembled instruction words. */
    uint8_t count;                     /**< Number of assembled instruction words in insns[]. */

    /** Side-set config parsed from .side_set */
    uint8_t sideset_bits; /**< data bits + (opt ? 1 : 0); 0 if no .side_set */
    bool sideset_opt;     /**< .side_set opt: side-set is optional (encoded per instruction). */
    bool sideset_pindirs; /**< .side_set pindirs: side-set writes pin directions, not levels. */

    /** Wrap targets (instruction indices, relative to program start). */
    uint8_t wrap_bottom; /**< .wrap_target index (relative to program start). */
    uint8_t wrap_top;    /**< .wrap index (relative to program start). */

    /** Public labels (`public <name>:`), exposed as offsets. */
    pio_public_label_t public_labels[PIO_ASM_MAX_PUBLIC]; /**< Collected public labels. */
    uint8_t public_count; /**< Number of valid entries in public_labels[]. */

    char name[PIO_ASM_NAME_LEN];     /**< .program name (NUL-terminated). */
    bool has_origin;                 /**< True if .origin was given. */
    uint8_t origin;                  /**< .origin: absolute load address */
    int pio_version;                 /**< .pio_version: 0 or 1; -1 if unset */
    uint8_t used_gpio_ranges;        /**< WAIT GPIO references, one bit per 16 absolute pins. */
    bool has_clock_div;              /**< .clock_div */
    double clock_div;                /**< .clock_div value at pioasm's single precision. */
    bool has_fifo_join;              /**< .fifo */
    pio_fifo_join_t fifo_join;       /**< .fifo join mode. */
    bool has_mov_status;             /**< .mov_status */
    pio_status_sel_t mov_status_sel; /**< .mov_status source selector. */
    uint8_t mov_status_n;            /**< .mov_status comparison level / IRQ index. */
    pio_asm_pin_config_t in_cfg;     /**< .in pin count and input shift. */
    pio_asm_pin_config_t out_cfg;    /**< .out pin count and output shift. */
    pio_asm_pin_config_t set_cfg;    /**< .set pin count. Shift settings unused. */

    bool ok;                     /**< True if assembly succeeded. */
    int error_line;              /**< 1-based; 0 if none */
    char error[PIO_ASM_ERR_LEN]; /**< human-readable message */
} pio_program_t;

/** Assemble the named program, or the first program when name is NULL.
 * On failure, inspect out->error and out->error_line. */
bool pio_asm_assemble(const char *src, const char *name, pio_program_t *out);

/** Optionally collect line and label information and resolve all public
 * definitions. NULL skips the corresponding output. On failure the metadata
 * counts are zero and out carries the diagnostic. */
bool pio_asm_assemble_ex(const char *src, const char *name, pio_program_t *out,
                         pio_source_map_t *map, pio_asm_constants_t *constants);

/** Case-sensitive lookup. Failure leaves value untouched. */
bool pio_asm_get_constant(const pio_asm_constants_t *constants, const char *name, uint32_t *value);

/** Check space, GPIO window, target version and origin without writing memory. */
bool pio_sim_can_add_program(const pio_sim_t *pio, const pio_program_t *prog);
/** Check a specific location for a program. */
bool pio_sim_can_add_program_at_offset(const pio_sim_t *pio, const pio_program_t *prog,
                                       uint8_t offset);
/** Load and relocate at the fixed origin or highest free address. Returns the offset or -1. */
int pio_sim_add_program(pio_sim_t *pio, const pio_program_t *prog);
/** Place a program and initialise the SM using all program directives.
 * Returns the offset and leaves the SM disabled there. On failure returns
 * -1 without changing the SM or instruction memory. SM claims are independent. */
int pio_sim_add_program_and_init_sm(pio_sim_t *pio, uint8_t sm, const pio_program_t *prog);
/** Load into a free range. Returns the offset or -1. Leaves all SMs unchanged. */
int pio_sim_add_program_at_offset(pio_sim_t *pio, const pio_program_t *prog, uint8_t offset);
/** Release the matching allocation. Instructions remain readable until overwritten. */
bool pio_sim_remove_program(pio_sim_t *pio, const pio_program_t *prog, uint8_t offset);
/** Free all allocations and replace each word with a jump to itself. */
void pio_sim_clear_instruction_memory(pio_sim_t *pio);
/** Build an SDK-style default config from all directives, relocating the wrap addresses. */
bool pio_asm_get_program_config(const pio_program_t *prog, uint8_t offset, pio_sm_config *config);

/** Load at an explicit offset, allowing overwrites. Relocate JMP and WAIT GPIO, set the PC
 * to the first word and apply wrap and side-set. Returns false on invalid
 * inputs, incompatible GPIO window or PIO version, or insufficient space.
 * For automatic placement with overlap checks, use pio_sim_add_program. */
bool pio_asm_load_program(pio_sim_t *pio, uint8_t sm, uint8_t offset, const pio_program_t *prog);

/** Load at the declared origin, defaulting to offset zero. */
bool pio_asm_load_program_at_origin(pio_sim_t *pio, uint8_t sm, const pio_program_t *prog);

/** Overlay the clock, FIFO, status, pin count and shift directives that
 * were specified. Loading a program sets wrap and side-set separately. */
void pio_asm_apply_program_config(pio_sim_t *pio, uint8_t sm, const pio_program_t *prog);

#ifdef __cplusplus
}
#endif

#endif /* PIO_ASM_H */
