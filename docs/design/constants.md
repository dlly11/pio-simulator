# Public assembler constants

[Tool overview](../design.md) · [Extended assembly](debugging.md)

Read timing constants from the same source that defines a PIO program.

```sh
./build/pio-sim tests/pio/ws2812.pio --list-constants
```

```csv
scope,name,value,line
program,T1,0x00000002,8
program,T2,0x00000005,9
program,T3,0x00000003,10
```

## Look up a constant

The following example takes the source text of the WS2812 program. Its
three timing constants sum to ten state machine cycles per bit.

```c
static bool check_bit_cycles(const char *source)
{
    pio_program_t program;
    pio_asm_constants_t constants;
    uint32_t t1, t2, t3;
    return pio_asm_assemble_ex(source, "ws2812", &program, NULL, &constants) &&
           pio_asm_get_constant(&constants, "T1", &t1) &&
           pio_asm_get_constant(&constants, "T2", &t2) &&
           pio_asm_get_constant(&constants, "T3", &t3) && t1 + t2 + t3 == 10;
}
```

Use `constants.entries[0]` through `constants.entries[constants.count - 1]`
to iterate in declaration order. Each entry stores the name, 32-bit value,
one-based source line and a `global` flag. Lookups use the exact spelling
from the source without any generated C header prefix. A zero value is a
success. An unknown or private name, label or null argument returns false
and leaves the destination unchanged.

## Resolution rules

- The assembler accepts `.define public WIDTH 4`, `.define *WIDTH 4`
  and `.define * WIDTH 4`. Up to 32 definitions are visible to a program,
  including private definitions.
- Public definitions before the first program are global. Only globals
  and the selected program's exports appear in the table. In
  `tests/pio/scope.pio`, `LOCAL` is 1 for `first_program` and 2 for
  `second_program`. Private `GLOBAL` is absent.
- Expressions use the same evaluator as the assembler, including forward
  references, private dependencies and labels. Signed values retain their
  32-bit patterns. For example, `-6` becomes `0xFFFFFFFA`. Label values
  remain program-relative across loads.
- Requesting a constant table evaluates all visible exports. A cycle,
  undefined dependency or invalid arithmetic fails the call and leaves
  all requested metadata counts zero. Inspect `program.error_line`
  and `program.error`. Unreferenced private definitions keep syntax-only
  checking.
- Pass `NULL` as the final argument to retain lazy evaluation. This also
  applies to the original `pio_asm_assemble` wrapper. Pass a source map
  as the fourth argument to collect locations in the same assembly.
