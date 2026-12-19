# Assembling and loading programs

`pio_asm_assemble(source, name, &program)` reads a NUL-terminated string.
Use `NULL` for the first program or give the exact name of a `.program`.
On failure, check `program.error_line` and `program.error`.

## Load one program at a known address

`pio_asm_load_program(pio, sm, offset, &program)` relocates jumps and
`wait gpio` instructions, copies the words, and sets the machine's PC,
wrap addresses and side-set layout.
It permits overwrites and uses the supplied offset even with `.origin`.
`pio_asm_load_program_at_origin` uses `.origin` or zero.

Call `pio_asm_apply_program_config(pio, sm, &program)` to apply the remaining
directives to the current configuration. Unspecified settings survive.

## Share instruction memory

`pio_sim_add_program_and_init_sm(pio, sm, &program)` respects `.origin` and
otherwise chooses the highest free range. It applies all directives to the
SDK defaults and leaves the machine disabled at the returned offset. If
placement or initialisation fails, it returns `-1` and leaves both the
machine and instruction memory unchanged. You can retry immediately.

For custom pin assignments before initialisation, use the individual steps.
Keep the offset on success and release the new allocation on failure.

```c
int install(pio_sim_t *pio, uint8_t sm, const pio_program_t *program)
{
    int offset = pio_sim_add_program(pio, program);
    if (offset < 0) {
        return -1;
    }
    pio_sm_config config;
    if (pio_asm_get_program_config(program, (uint8_t)offset, &config)) {
        sm_config_set_set_pins(&config, 2, 1);
        if (pio_sim_sm_try_init(pio, sm, (uint8_t)offset, &config)) {
            return offset;
        }
    }
    (void)pio_sim_remove_program(pio, program, (uint8_t)offset);
    return -1;
}
```

Public label indices are relative to the load offset. A machine can share
code with other machines, so `pio_sim_sm_try_init` leaves allocations alone.
Stop every user of a program before freeing its range with `pio_sim_remove_program`.
Claim state machines independently with `pio_sim_claim_unused_sm`.
[Example 09](../examples/README.md) shows two users of one block.

## Select an RP2350 GPIO window

Use absolute pin numbers in assembly. For example, `wait 1 gpio 40`
requires PIO v1 and the upper window. Call `pio_sim_try_set_gpio_base(pio, 16)`
before loading any programs. Base 0 covers GPIO 0–31 and base 16 covers
GPIO 16–47. Remove all allocated programs before changing the base.

The assembler records the 16-pin ranges used by `wait gpio` in
`program.used_gpio_ranges`. A program that needs both GPIO 15 and GPIO 32
cannot fit either window and fails to assemble. The loader rejects a window
that cannot reach every requested pin. It translates GPIO 40 to position 24
at base 16. A `wait pin` operand stays relative to the machine's IN base.

Relocation applies to instruction words, including those emitted by `.word`.
Use `pio_sim_load` for words already encoded for a specific address and window.

## Source language

Use one statement per line. Mnemonics and keywords ignore case. Symbols
are case-sensitive and cannot be keywords such as `rx` or `rel`. A label
may precede an instruction on the same line. Put a label for a `.word`
on the preceding line. Both raw words and instructions occupy one slot.
`;` and `//` start line comments. `/* ... */` may span lines.

| Feature | Supported forms |
| --- | --- |
| Instructions | `jmp`, `wait`, `in`, `out`, `push`, `pull`, `mov`, `irq`, `set` and `nop`. Add `side n` and `[delay]` where applicable. |
| Placement | `.program`, `.origin`, `.wrap_target`, `.wrap`, `.pio_version` and raw `.word`. |
| Symbols | `.define`, public symbols (`public` or `*`) and forward references. Definitions before the first program are global. |
| Expressions | Decimal, binary, hexadecimal, parentheses, arithmetic, bitwise operations, shifts and `::` bit reversal. Parenthesise complex operands. |
| Configuration | `.side_set`, `.clock_div`, `.fifo`, `.mov_status`, `.in`, `.out` and `.set`. Pin bases come from the host. |
| PIO v1 | Indexed RX moves, `mov pindirs`, `wait jmppin`, neighbouring IRQs, IRQ status and configurable input width. |

Like pioasm, the assembler converts `.clock_div` to single precision before
checking `1 ≤ .clock_div < 65536`. It truncates the result to a multiple of
1/256 for both new and existing configurations. The host helper
`sm_config_set_clkdiv` rounds to the nearest 1/256 by default.

Optional commas go between complete operands. For example, use
`jmp x--, loop`, `jmp pin, loop` or `wait 1 irq next, 3`. In expressions,
separate subtraction from unary negation with a space, as in `(1 - -1)`.
Adjacent minus signs form the post-decrement operator.

Use `.fifo txrx` (the default) or `.fifo rx` for `push`. RP2350 indexed
modes (`txput`, `txget`, `putget`) require manual input shifting. The
assembler checks the final `.in` and `.fifo` settings together and reports
an incompatible autopush at the `.in` line. With `.fifo tx`, pioasm permits
autopush, but an `in` that reaches the threshold stalls because RX has no space.

Jump targets must lie inside the selected program. Expression values use
32 bits, including cached definitions. Division is signed and truncates
towards zero. Right shifts copy the sign bit. Shift counts must be 0–31.
Bit reversal applies to the whole expression to its right, so
`1 + ::1 << 30` evaluates to 3. The assembler checks the syntax of each
`.define` when declared and looks up referenced symbols on first use.

Pass optional outputs to `pio_asm_assemble_ex` to collect a
[source map](design/debugging.md) and [public constants](design/constants.md)
in the same call. Asking for constants evaluates every visible public
definition. An invalid unused export can therefore fail that call.

The simulator rejects a few inputs that pioasm 2.1.0 accepts. Declare
`.side_set` before using `side`, even for zero. Use IRQ status only on
PIO v1. Indexed RX moves take slots 0–3 or Y and have no invert or reverse
operation.

For disassembly round trips the simulator accepts raw `.word` values
even with mandatory side-set. The word already contains the side-set bits.
SDK pioasm rejects this combination.

The assembler produces words and metadata. It skips `.lang_opt` and embedded
code blocks. Use [Raspberry Pi's pioasm](https://github.com/raspberrypi/pico-sdk/tree/2.3.1/tools/pioasm)
for language bindings or full-file validation. The [comparison tests](../CONTRIBUTING.md)
check both SDK versions. For GPIO 32–47 they use the instruction words from
SDK 2.3.1. The older 2.1.0 assembler encodes those waits as `wait pin`.

Storage is bounded per assembly. Allow 32 instructions, 32 labels (8 public),
32 definitions, 31 bytes per identifier, 32 tokens per line and 255 bytes of
source per line after comments and excess whitespace are removed. Expressions
have a shared 64-level nesting limit across referenced definitions.
