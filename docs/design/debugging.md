# Interactive debugging and execution breakpoints

[Tool overview](../design.md) · [Assembler](../assembler.md) · [CLI](cli.md)

## Step through a UART frame

Run [pio-sim](cli.md) with `--debug`. The debugger starts at clock zero
with SM0 enabled, the first instruction ready and a byte in TX.

```sh
./build/pio-sim tests/pio/uart_tx.pio --out 0,1 --side 0 --drive 0 \
  --tx 0x41 --cycles 100 --expect-uart 0,8,0x41 --debug
```

Enter these commands at the `pio>` prompt.

```text
list
fifo
break bitloop
continue
regs
step
pins 0
delete 1
break stall
continue
tick 4
protocols
continue
quit
```

| Clock | What to look for |
| ---: | --- |
| 0 | TX contains `0x00000041`. The first breakpoint resolves to PC 30 on line 11. |
| 9 | The PC reaches `bitloop` with seven delay clocks left. X is 7. |
| 17 | `step` crosses the delay and executes `out pins, 1`. GPIO 0 is high. |
| 81 | The next `pull` stalls on an empty TX FIFO and drives the stop bit high. |
| 85 | The stop bit has reached its sampling point. `protocols` shows `GPIO 0  UART 0x41` and reports a match. |
| 100 | The clock budget expires. Inspect the final state and enter `quit`. |

## Command reference

Commands take space-separated arguments. Numbers are unsigned decimal
or `0x` hexadecimal. Names are case-sensitive. Type `help` or `h` at
any prompt. The session works on the [selected machine](cli.md).

| Command | Action |
| --- | --- |
| `step [N]` or `s` | Advance through delays and divider waits until N instructions commit. Stop early on a stall, a disabled machine or a breakpoint. N defaults to one. |
| `tick [N]` or `t` | Advance N system clocks, including delay, disabled and stalled clocks. N defaults to one. Breakpoints can interrupt the count. |
| `continue` or `c` | Run to the next breakpoint, test failure or clock limit. Ctrl-C pauses a running simulation. |
| `where` or `w` | Show the clock, PC, delay, most recent clock action, next word and any stall reason. |
| `list [LINE]` or `l` | Show the source around a physical line. Defaults to the next fetched instruction. |
| `disasm [PC [N]]` or `d` | Disassemble the relocated program. With a PC, show N words starting there, default one. |
| `regs` or `r` | Inspect X, Y, ISR, OSR, shift counts, IRQ flags, FIFO debug flags, wrap, divider phase, OUT and side-set configuration. |
| `fifo` or `f` | Show TX and RX words in queue order without consuming them. Indexed RP2350 RX storage is shown by slot. |
| `pins [GPIO]` or `p` | Inspect resolved levels, output enables and registered inputs. GPIO numbers are absolute. |
| `protocols` | Show decoded values and evaluate each [protocol assertion](protocols.md) so far. An incomplete frame here is a preview. The exit status uses the final check. |
| `quit` or `q` | Finish at the current clock. End of input has the same effect. |

### Breakpoints

`break` has the short form `b`. Use `breakpoints` or `bl` to list IDs,
`delete ID` to remove one, or `delete all` to remove every breakpoint.
IDs start at one and stay stable after deletions.

| Command | Pause condition |
| --- | --- |
| `break bitloop`, `break 11`, `break pc 30` | Reach a label, a one-based instruction line or an absolute PC. Explicit `label NAME` and `line N` work too. |
| `break execute bitloop` | Fetch and attempt the instruction, including retries. |
| `break commit 11` | Commit the fetched instruction. Both `execute` and `commit` accept any location above. |
| `break stall`, `break rx`, `break tx` | Enter a stall, have a readable RX word or empty the TX queue. |
| `break pin 4 1`, `break irq 2 0` | GPIO 4 goes high or IRQ flag 2 clears. |

Command-line breakpoints become ordinary editable breakpoints in the
debugger. Their first match pauses execution and can trigger waveform
history. The session can finish without hitting them. Resuming skips a
condition that remains true. A fetch that jumps to its own PC counts as
a new visit. Execute and commit events can occur on consecutive clocks.

### Interact with a stalled machine

Use `tx 42` to supply a word to a blocking `pull` or `rx` to consume one
word and free space for a `push`. A full write or empty read reports the
condition and leaves the FIFO debug flags unchanged. Use `pin 4 1`,
`pin 4 0` or `pin 4 z` to drive or release an input. `irq 2 1` sets
flag 2 and `irq 2 0` clears it. `enable 0` disables the selected machine
and `enable 1` enables it.

These commands act between ticks, before any host actions scheduled
for the next tick. They do not rewrite the completed clock's trace or
profile. Pin changes retain normal input synchronisation latency.
Quitting checks the live RX queue, pending assertions and replay coverage.
Reaching the clock limit or a test failure leaves a read-only prompt.
The default interactive limit is 1,000,000 system clocks. Supply
`--cycles N` to change it.

The debugger reads standard input, so the same commands can reproduce
a session in a pipeline. Invalid commands print a diagnostic and keep
the current clock. Blank lines and comments beginning with `#` are ignored.

```sh
printf 'step\ntx 65\nstep\nregs\nquit\n' | \
  ./build/pio-sim tests/pio/uart_tx.pio --debug --cycles 10
```

## Stop at a source line in a batch run

The following command stops at the first attempt to pull a word from
an empty TX FIFO.

```sh
./build/pio-sim tests/pio/uart_tx.pio --cycles 1 --execute-line 8
```

The diagnostic includes the original source location, relocated hardware
PC, disassembly and stall reason.

```text
tests/pio/uart_tx.pio:8  SM0 PC 28 (pull block side 1 [7]) TX FIFO empty
```

## Choose the stopping point

| Breakpoint kind | Event | First hit for `bitloop` with TX preloaded |
| --- | --- | ---: |
| `PIO_BREAK_PC` | PC equals the address, including before the first tick, while disabled or during a delay. | Clock 9 |
| `PIO_BREAK_EXECUTE` | A fetch at the address commits or stalls, including a retry. | Clock 17 |
| `PIO_BREAK_COMMIT` | A fetch at the address completes. | Clock 17 |

Both execution breakpoints require a new clock. Neither matches a forced
word or a queued MOV/OUT EXEC instruction at a parked PC. The record is
taken before callbacks, so a hook can still execute a host instruction
without replacing the event. Checks run in array order after the complete
tick, including DMA on a chip. Use `pio_sim_breakpoint_matches` when your
code already advances the clock.

## Resolve a loaded program

For non-destructive inspection in C or C++, use `pio_sim_sm_peek_tx`
and `pio_sim_sm_peek_rx` with index zero for the oldest queued word.
`pio_sim_sm_disassemble` uses the machine's side-set layout and the
block's GPIO window. It also works for injected words.

The following function takes the contents of `tests/pio/uart_tx.pio`.
It uses the same loaded program for a PC breakpoint and a commit breakpoint.
The elapsed counts returned by `pio_sim_run_until` are relative to each call.

```c
static bool debug_uart(const char *source)
{
    pio_program_t program;
    pio_source_map_t map;
    pio_sim_t pio;
    pio_sim_init(&pio);
    if (!pio_asm_assemble_ex(source, "uart_tx", &program, &map, NULL)) {
        return false;
    }
    int offset = pio_sim_add_program_and_init_sm(&pio, 0, &program);
    if (offset < 0) {
        return false;
    }
    pio_source_view_t view = {&pio, &program, &map, (uint8_t)offset};
    pio_breakpoint_t point;
    if (!pio_source_break_label(&view, 0, "bitloop", &point) ||
        !pio_sim_sm_put(&pio, 0, 0x41)) {
        return false;
    }
    pio_sim_sm_set_enabled(&pio, 0, true);
    pio_run_result_t at_pc = pio_sim_run_until(&pio, &point, 1, 100);
    point.kind = PIO_BREAK_COMMIT;
    pio_run_result_t committed = pio_sim_run_until(&pio, &point, 1, 100);
    return at_pc.status == PIO_RUN_HIT && at_pc.ticks == 9 &&
           committed.status == PIO_RUN_HIT && committed.ticks == 8;
}
```

- `pio_asm_assemble_ex` optionally collects physical one-based source
  lines for each emitted word and up to 32 public or private labels.
  Comments, blank lines, skipped programs and embedded language blocks
  count towards the line numbers. The map owns its names and numbers.
  Keep the source text separately for excerpts.
- `pio_source_line` maps a hardware PC to an instruction line.
  `pio_source_break_line` accepts an exact line containing a mnemonic
  or `.word`. `pio_source_break_label` matches case-sensitive labels
  pointing to a word. A label on its own line names the next word.
  Both helpers initially return `PIO_BREAK_PC`. In the fixture, label
  `bitloop` on line 10 names PC 30, which maps back to line 11.
- `pio_source_stall_line` only resolves a currently stalled fetch. A
  pending host or injected word has no source line even when its encoding
  equals the instruction at the parked PC. Use `pio_sim_describe_stall`
  for disassembly in either case. For recorded events resolve the attempted
  PC only when the origin is `PIO_ORIGIN_FETCH`.
- Keep the block, program and paired map alive at stable addresses. Keep
  one view for each allocation. Lookup checks the actual load offset,
  allocation length and relocated words, including RP2350 GPIO windows.
  A raw `pio_sim_load` has no source association. A failed lookup returns
  false and leaves the destination untouched.

Discard views and resolved breakpoints after a reset, unload or overwrite.
Reloading identical words from a different file cannot be detected from
instruction memory alone. Associate the new map when you reload.
