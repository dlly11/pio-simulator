# Run PIO files with pio-sim

[Tool overview](../design.md) · [Source diagnostics](debugging.md) · [Profile output](profiling.md)

The optional C11 command runs one state machine on one block. The library
also supports multiple blocks, DMA and active device callbacks.

```sh
cmake -S . -B build -DPIO_SIM_BUILD_CLI=ON -DPIO_SIM_PLATFORM=RP2350
cmake --build build --target pio-sim
./build/pio-sim tests/pio/uart_tx.pio --out 0,1 --side 0 --drive 0 \
  --tx 0x41 --cycles 100 --break-label bitloop --expect-pin 9,0,0
./build/pio-sim tests/pio/ws2812.pio --list-constants
```

Use a separate build directory with `-DPIO_SIM_PLATFORM=RP2040` for a Pico.
The CLI builds without Unity or the Pico SDK. Installing the project
includes `pio-sim` in the standard binary directory if the option is on.

```text
pio-sim FILE [--program NAME] --cycles N [RUN OPTIONS]
pio-sim FILE [--program NAME] --debug [--cycles N] [RUN OPTIONS]
pio-sim FILE [--program NAME] --list-constants
pio-sim --help
pio-sim --version
```

Use unsigned decimal or `0x` hexadecimal integers. Supply one text source
file first. The assembler selects the first program unless `--program`
names another. List mode prints `scope,name,value,line` CSV with
[public constants](constants.md) in declaration order and exits.

## Configure the machine

| Option | Meaning |
| --- | --- |
| `--cycles N` | Upper bound in system clocks. Required for batch runs. Use zero to check initial state. |
| `--debug` | [Interactive debugger](debugging.md) on standard input. Defaults to a budget of 1,000,000 system clocks. |
| `--sm S` | Machine 0–3, default 0. |
| `--gpio-base B` | Window base 0, or 16 on RP2350. |
| `--in G`, `--jmp G`, `--side G` | Input, jump and side-set base GPIOs. The program sets the side-set width. |
| `--out G,N`, `--set G,N` | Override base and width. Use 1–32 for OUT and 1–5 for SET. |
| `--out-shift DIR[,N]` | Shift `left` (MSB first) or `right` (LSB first). Giving N enables autopull every 1–32 bits. Omitting N selects manual pulls and a threshold of 32. |
| `--drive G` or `--drive G,N` | Enable one or more consecutive output directions initially. Repeatable. |
| `--pull-up G` | Enable a weak pull-up on a physical GPIO and settle the inputs. Repeat for both lines of an open-drain bus. |
| `--initial G,V` | Drive a stable external 0 or 1 before time zero. Repeat once per input pin. |
| `--tx WORD` | Preload a 32-bit word. Repeat in FIFO order up to the configured TX capacity. |
| `--hz HZ` | Integer system frequency for capture conversion and VCD timestamps. Defaults to the chip clock. |

All GPIO numbers are absolute. The command places the program with
`pio_sim_add_program`, applies its directives and then applies your explicit
overrides. The base and each explicit span must fit the 32-pin window.
For example, `--gpio-base 16 --in 40` sets IN base 24 on RP2350.
External events and pin checks can use the full GPIO range.

Setting an output mapping leaves its direction alone. Supply `--drive`
unless the program controls its own directions. The selected machine
starts enabled. All other machines remain disabled.

## Supply inputs and host actions

`--stimulus FILE` reads external pin changes. Use LF or CRLF, the exact
header below, and three fields per row. Use `z` to release an external drive.

```csv
cycle,pin,drive
0,4,1
3,4,0
3,5,1
8,4,z
```

Event cycles are zero-based and must be nondecreasing and less than the
budget. Ties run in file order. An assertion at elapsed clock zero reads
the initial state before the first event. With no other driver, the file
above satisfies `--expect-pin 1,4,1` and `--expect-pin 4,4,0`.

For an idle-high receiver use `--in 4 --initial 4,1`. The CLI settles the
input synchroniser before enabling the machine when you give an initial
level or replay a measured input. An event at cycle zero alone leaves
the synchroniser at reset for the first instruction.

`--actions FILE` schedules [host operations](host.md) before the GPIO
events at each cycle. The following example disables SM0 for one tick,
sends 42 then checks the reply from a `pull / mov isr, osr / push` program.

```csv
cycle,action,index,value
0,enable,0,0
1,enable,0,1
1,tx,0,42
4,rx,0,42
4,irq,2,1
5,irq,2,0
```

Use the selected SM as the index for `tx`, `rx` and `enable`. An `rx` row
consumes and checks one word. Write `*` as the value to discard it without
comparing. The `irq` index selects flag 0–7. Both `irq` and `enable` take
0 or 1. An empty read, full write or incorrect word fails the run before
the scheduled tick. An early breakpoint leaves future actions unexecuted.

`--replay FILE` imports a [logic analyser capture](logic.md). Select
each input with `--input G` and each checked output with `--compare G`.
Set `--tolerance N` for allowable displacement in system clocks. Use
separate pins for measured inputs, initial levels and scripted stimulus.
An explicitly initialised GPIO can still change in the stimulus file.

## Check a transmitted message

Use the [protocol assertions](protocols.md) to check the exact sequence
on the resolved GPIOs. Repeat a flag to check independent signals. Put
all expected bytes or pixels for a signal in one comma-separated list.
Append `,tol=N` for an allowed timing error in system clocks. The separate
`--tolerance` option applies to replay comparisons.

| Option | Fields in order |
| --- | --- |
| `--expect-uart` | GPIO, clocks per bit, one or more 8N1 bytes |
| `--expect-spi` | Clock GPIO, data GPIO, mode 0–3, clocks per half-period, bytes, optional `cs=GPIO` and `lsb` |
| `--expect-i2c` | SCL GPIO, SDA GPIO, low clocks, high clocks, bytes each followed by `:ack` or `:nack` |
| `--expect-ws2812` | GPIO, zero high time, one high time, period, minimum reset, 24-bit pixels |

The command checks the entire captured interval at the end of the run.
An early stop can leave a frame incomplete. On a failed protocol check,
`--history` includes the clocks before the final check. Use a full VCD
when an error could be near the beginning of a long transmission.

## Stop, check and record

| Option | Meaning |
| --- | --- |
| `--break-label NAME`, `--break-line L` | Require a matching PC, including at elapsed clock zero. |
| `--execute-label NAME`, `--execute-line L` | Require an actual fetched attempt, including a stall. |
| `--commit-label NAME`, `--commit-line L` | Require a fetched instruction to complete. |
| `--expect-pin T,G,V` | Check the resolved level after exactly T clocks. Repeatable. |
| `--expect-rx WORD` | Require the exact final RX queue, oldest first. Repeat for multiple words. |
| `--warn-contention`, `--fail-contention` | Report or fail on opposing GPIO drivers. |
| `--vcd FILE`, `--profile FILE` | Write the waveform or the machine profile, or both to distinct new files. |
| `--history N` | Buffer N previous samples for `--vcd`. Start writing on a breakpoint or test failure. |
| `--trigger-stall` | Also start writing on the first stall attempt. Requires `--history`. |

Line numbers start at one and must contain an instruction. Repeat any
breakpoint option to specify alternatives. The first matching argument
wins. In a batch run, a match ends the run and a missed breakpoint
fails the test. Under `--debug` these options set editable breakpoints
that pause the session. The batch UART command above prints the following
on RP2350.

```text
target=RP2350 program=uart_tx sm=0 elapsed=9 stop=breakpoint pc=30 breakpoint=0 hit_pc=30 line=11
```

A commit breakpoint at `bitloop` instead reports elapsed clock 17, next PC
31 and hit PC 30. See [execution breakpoints](debugging.md).

The command checks pin assertions, contention, breakpoints and measured
outputs at clock boundaries through the final clock. An assertion skipped
by an early stop or an unfinished comparison fails the test. The final RX
check inspects the queue without consuming words. Without a required
breakpoint, reaching the budget succeeds even
if the program is waiting for input. Stall diagnostics go to stderr.

Waveform files include the triggering clock. The [rolling history](host.md)
uses absolute timestamps and continues to the end of the run. If no
trigger fires the command leaves the waveform path untouched. A profile
always covers the entire run and excludes the initial state. Input
validation happens before output creation. Existing files are preserved.

| Exit status | Meaning |
| ---: | --- |
| 0 | Successful run, listing, help or version. |
| 1 | Failed test or required breakpoint missed. |
| 2 | Bad usage, invalid input, assembly or configuration error. |
| 3 | File, allocation or output failure. Output failures take precedence over test failures. |
