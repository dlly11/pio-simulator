# Assembling and loading programs

`pio_asm_assemble(source, name, &program)` reads a NUL-terminated string.
Use `NULL` for the first program or give the exact name of a `.program`.
On failure, check `program.error_line` and `program.error`.

## Load one program at a known address

`pio_asm_load_program(pio, sm, offset, &program)` relocates jumps, copies the
instructions, and sets the machine's PC, wrap addresses and side-set layout.
It permits overwrites and uses the supplied offset even with `.origin`.
`pio_asm_load_program_at_origin` uses `.origin` or zero.

Call `pio_asm_apply_program_config(pio, sm, &program)` to apply the remaining
directives to the current configuration. Unspecified settings survive.

## Share instruction memory

`pio_sim_add_program` respects `.origin` and otherwise chooses the highest
free range. It returns a load offset or `-1`. Use the returned offset when
building the configuration, then supply application-specific pin assignments.

```c
int offset = pio_sim_add_program(pio, &program);
pio_sm_config config;
if (offset < 0 || !pio_asm_get_program_config(&program, (uint8_t)offset, &config)) {
    return false;
}
sm_config_set_set_pins(&config, 2, 1);
return pio_sim_sm_try_init(pio, sm, (uint8_t)offset, &config);
```

`pio_asm_get_program_config` starts from SDK defaults and applies **all**
directives. Public label indices are relative to the load offset. Stop every
user of a program before freeing its range with `pio_sim_remove_program`.
Claim state machines independently with `pio_sim_claim_unused_sm`.
[Example 09](../examples/README.md) shows two users of one block.

## Source language

Use one statement per line. Mnemonics and keywords ignore case. Symbols
are case-sensitive and cannot be keywords such as `rx` or `rel`. A label
may precede an instruction on the same line.
`;` and `//` start line comments. `/* ... */` may span lines.

| Feature | Supported forms |
| --- | --- |
| Instructions | `jmp`, `wait`, `in`, `out`, `push`, `pull`, `mov`, `irq`, `set` and `nop`. Add `side n` and `[delay]` where applicable. |
| Placement | `.program`, `.origin`, `.wrap_target`, `.wrap`, `.pio_version` and raw `.word`. |
| Symbols | `.define`, public symbols (`public` or `*`) and forward references. Definitions before the first program are global. |
| Expressions | Decimal, binary, hexadecimal, parentheses, arithmetic, bitwise operations, shifts and `::` bit reversal. Parenthesise complex operands. |
| Configuration | `.side_set`, `.clock_div`, `.fifo`, `.mov_status`, `.in`, `.out` and `.set`. Pin bases come from the host. |
| PIO v1 | Indexed RX moves, `mov pindirs`, `wait jmppin`, neighbouring IRQs, IRQ status and configurable input width. |

Use `1 ≤ .clock_div < 65536`. The assembler truncates to 1/256 to match
pioasm. The host helper `sm_config_set_clkdiv` rounds to the nearest 1/256
by default.

Jump targets must lie inside the selected program. Use `.word` to place
a raw encoding or `pio_sim_load` for an already relocated instruction.

The simulator rejects a few inputs that pioasm 2.1.0 accepts. Declare
`.side_set` before using `side`, even for zero. Use IRQ status only on
PIO v1. Indexed RX moves take slots 0–3 or Y and have no invert or reverse
operation.

The assembler produces words and metadata. It skips `.lang_opt` and embedded
code blocks. Use [Raspberry Pi's pioasm](https://github.com/raspberrypi/pico-sdk/tree/2.1.0/tools/pioasm)
for language bindings or full-file validation. The test suite compares
accepted programs and selected errors with that tool.

Storage is bounded per assembly. Allow 32 instructions, 32 labels (8 public),
32 definitions, 31 bytes per identifier, 32 tokens per line and 255 bytes of
source per line after comments and excess whitespace are removed. Expressions
have a shared 64-level nesting limit across referenced definitions.
