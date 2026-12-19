# Debugging and testing PIO programs

The [simulator](../README.md) exposes the same clock records to C and C++
applications and to the optional `pio-sim` command.

| Task | Guide |
| --- | --- |
| Test a file directly and return a CI exit status | [Command-line simulator](design/cli.md) |
| Step through a program, inspect FIFOs and break on a fetch or commit | [Interactive and source-level debugging](design/debugging.md) |
| Retrieve exported timings and configuration values | [Public constants](design/constants.md) |
| Schedule FIFO, IRQ and enable changes, detect contention and capture a trigger | [Host actions and GPIO debugging](design/host.md) |
| Follow requests, transfers and interrupts across PIO blocks | [Whole-chip DMA tracing](design/dma-trace.md) |
| Check elapsed clocks, instructions, stalls and FIFO occupancy | [Execution profiling](design/profiling.md) |
| Generate, decode and check UART, SPI, I²C and WS2812 | [Protocol assertions and test helpers](design/protocols.md) |
| Replay inputs and compare a measured waveform to simulated GPIOs | [Logic analyser captures](design/logic.md) |

## Follow one UART byte

Build with `-DPIO_SIM_BUILD_CLI=ON`. Run from the repository root with
fresh output filenames.

```sh
./build/pio-sim tests/pio/uart_tx.pio --out 0,1 --side 0 --drive 0 \
  --tx 0x41 --cycles 100 --expect-pin 9,0,0 --expect-uart 0,8,0x41 \
  --vcd uart.vcd --profile uart.csv
```

| Elapsed clocks | Observation |
| ---: | --- |
| 0 | The four-word program starts at PC 28. TX contains `0x41`. |
| 1 | The first `pull` commits and GPIO 0 goes high. |
| 9 | The start bit goes low. PC is 30, the address of `bitloop`, with seven delay cycles left. |
| 17 | The first `out` at PC 30 commits. GPIO 0 goes high for bit 0. |
| 81 | The next `pull` stalls at line 8. Side-set drives the stop bit high. |
| 85 | The UART decoder samples the stop bit and can now confirm `0x41`. |
| 100 | SM0 has 18 commits, 62 delay clocks and 20 TX stall clocks. |

The final stall is expected. The transmitter is waiting for another byte.

## Record one clock

Choose one driver per clock. Each advances the same simulation as the
corresponding ordinary tick. All recorded data lives in caller-owned storage.

| Driver | Record |
| --- | --- |
| `pio_sim_tick_capture(&pio, &tick)` | One `pio_block_tick_t`. |
| `pio_sim_group_tick_capture(&group, ticks, count)` | One record per member in group order. |
| `pio_chip_record_tick(&rec)` | One chip frame with block records in hardware order. Call `pio_chip_record_begin` once first. |

A record separates the action taken by a machine from its state after the
tick. For example, a callback can execute a host instruction immediately
after a fetched `pull`. The action still identifies the `pull`.

1. Apply host actions before ticking. Scheduled GPIO changes run at the
   start of the tick. Initial state has elapsed clock zero.
2. `tick.action[sm]` stores the enable bit at entry, step and pending
   stall reason. A divider wait can retain a stall. For commits and
   stalls, `pc` and `word` identify the attempted instruction. Its origin
   is `PIO_ORIGIN_FETCH`, `PIO_ORIGIN_EXEC` for a queued MOV/OUT EXEC,
   or `PIO_ORIGIN_HOST` for a forced retry. Idle and delay steps have
   origin `PIO_ORIGIN_NONE` and zero PC and word.
3. The recorder checks GPIO contention after simultaneous writes and
   before the instruction, device and cycle callbacks. The cycle callback
   sees the advanced block counter before chip DMA.
4. On a chip clock, the recorder samples FIFO depths, advances DMA timers,
   records arbitration and observes the issued transfer. Completion
   callbacks and chaining can still change the final state.
5. `tick.end` and the queue capacities reflect the final state. The block
   clock is local to that block. The chip recorder supplies its own elapsed
   clock so a block can leave and rejoin the group.

See [simulation timing](model.md) for input latency, callback order and the
limits of the digital model.

## Storage

These sizes in bytes were measured with GCC on a 64-bit Linux host and
include nested records. Use `sizeof` for your own ABI.

| Caller-owned object | RP2040 | RP2350 |
| --- | ---: | ---: |
| Source map | 1412 | 1412 |
| Public constant table | 1412 | 1412 |
| Block tick | 376 | 376 |
| Chip recorder including the latest frame | 944 | 1368 |
| Chip VCD writer including the previous frame | 992 | 1416 |
| Profile for one machine | 832 | 832 |
| Snapshot for one clock of rolling history | 200 | 200 |
| Wire sample | 16 | 16 |
| Online logic comparator, excluding the reference samples | 344 | 472 |

Continuous VCD output needs only the current and previous observations.
Use a fixed rolling buffer for a trigger or retain just changes and the
last sample for protocol decoding. Include `pio.h` for the public API.
