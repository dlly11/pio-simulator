/* SPDX-License-Identifier: MIT */
#include "fuzz_input.h"
#include "pio_asm.h"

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
    if (pio_asm_assemble(src, NULL, &prog)) {
        pio_sim_t sim;
        pio_sim_init(&sim);
        int offset = pio_sim_add_program(&sim, &prog);
        pio_sm_config config;
        if (offset >= 0 && pio_asm_get_program_config(&prog, (uint8_t)offset, &config) &&
            pio_sim_sm_try_init(&sim, 0, (uint8_t)offset, &config)) {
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
