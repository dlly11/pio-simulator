/* SPDX-License-Identifier: MIT */
/* Read one generated program. Match pioasm's hex output and rejection status. */
#include "pio_asm.h"

#include <stdio.h>

int main(void)
{
    char source[4096];
    size_t count = fread(source, 1, sizeof(source), stdin);
    if (ferror(stdin) || count == sizeof(source)) {
        return 2;
    }
    source[count] = '\0';
    pio_program_t program;
    if (!pio_asm_assemble(source, NULL, &program)) {
        fprintf(stderr, "Line %d %s\n", program.error_line, program.error);
        return 1;
    }
    for (uint8_t i = 0; i < program.count; i++) {
        printf("%04x\n", (unsigned)program.insns[i]);
    }
    return 0;
}
