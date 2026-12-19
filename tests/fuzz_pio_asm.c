/* SPDX-License-Identifier: MIT */
#include "fuzz_input.h"
#include "pio_source.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == SIZE_MAX) {
        return 0;
    }
    char *src = malloc(size + 1U);
    if (src == NULL) {
        return 0;
    }
    memcpy(src, data, size);
    src[size] = '\0';

    pio_program_t prog;
    pio_source_map_t map;
    pio_asm_constants_t constants;
    (void)pio_asm_assemble_ex(src, NULL, &prog, &map, &constants);
    if (pio_asm_assemble_ex(src, NULL, &prog, &map, NULL)) {
        pio_sim_t sim;
        pio_sim_init(&sim);
        int offset = pio_sim_add_program_and_init_sm(&sim, 0, &prog);
        if (offset >= 0) {
            pio_source_view_t view = {&sim, &prog, &map, (uint8_t)offset};
            for (uint8_t i = 0; i < prog.count; i++) {
                uint32_t line;
                pio_breakpoint_t point;
                uint8_t pc = (uint8_t)(offset + i);
                if (!pio_source_line(&view, pc, &line) ||
                    !pio_source_break_line(&view, 0, line, &point) || point.value != pc) {
                    abort();
                }
            }
            pio_sim_sm_set_enabled(&sim, 0, true);
            pio_sim_run(&sim, 8);
        }
    }

    /* Alternatively, use the first line as a name and the rest as source. */
    char *line = strchr(src, '\n');
    if (line != NULL) {
        *line = '\0';
        (void)pio_asm_assemble(line + 1, src, &prog);
    }

    free(src);
    return 0;
}
