# Simulation timing and limits

One tick is a `clk_sys` cycle. `pio_sim_tick` advances one block,
`pio_sim_group_tick` advances linked blocks together and `pio_chip_tick`
also services DMA. Use only one of these for a given clock. The clock tree
converts elapsed ticks to time, with defaults of 125 MHz on RP2040 and
150 MHz on RP2350. `pio_clk_validate` checks the crystal range (1–15 MHz
or 1–50 MHz), PLL VCO (750–1600 MHz), PLL output (up to 133 or 150 MHz)
and dividers. On RP2040, the `clk_sys` divider must be 1 or at least 2.
This restriction does not apply to state machine dividers. Time conversions
use the full ratio, saturating at `UINT64_MAX`.

For waveforms, `pio_vcd_begin_clock` captures the clock tree's exact rate
when the file starts. It rounds each absolute cycle time to the nearest
picosecond. Passing `pio_clk_sys_hz` to `pio_vcd_begin` rounds the rate to
whole hertz first, which can shift timestamps over a long capture. Both
writers report an error if a timestamp exceeds `UINT64_MAX` picoseconds.

## Order within a tick

1. Apply scheduled pin events for the current cycle, starting at cycle zero.
2. Advance every 16.8 clock divider, even on disabled machines. At a clock
   enable, a running machine consumes a delay, retries a stall or executes a
   word. Machines see the previous registered inputs and IRQ flags.
3. Sample pins before committing new output levels and directions. The
   highest-numbered machine wins simultaneous writes to the same bit.
   Unwritten bits retain their latched state. An IRQ set wins a simultaneous
   clear. Every waiter sees the same flag value.
4. Run instruction hooks for committed instructions and the device callback
   for each block. Update the bus keeper and advance all blocks' cycle
   counters before emitting snapshots, including idle, stalled and delayed cycles.
5. On a chip tick, service up to one DMA element. Chip breakpoints observe
   the result. A cycle trace sees the FIFO state before DMA.

An SM output written on clock `n` can be sampled by a second SM on `n + 4`
with synchronisation, or `n + 2` with bypass. Bypass is per block and retains
the input register. For test setup, `pio_sim_sync_settle` primes the registers
from stable inputs without advancing time. The [board comparison](../tests/hardware/README.md)
lets you check this timing with a repeated waveform.

## Hooks and breakpoints

Instruction hooks run in block and SM order. If a callback calls
`pio_sim_sm_exec`, a successful host instruction fires its hook immediately.
Pending notifications retain the PC and word from the clocked instruction.
Register accessors still read the current state. Replacing or detaching a
hook takes effect on the next dispatch, even on the same clock.

Instruction and device callbacks on cycle `n` can schedule inputs starting at `n + 1`.
A cycle trace already sees the advanced counter and can schedule an input
for that value. An invalid event list leaves the previous schedule intact.

`pio_sim_run_until` watches one block. On a chip, use `pio_chip_run_until`
to watch one block or `pio_chip_run_until_any` to watch several. Conditions
are checked in array order before the first tick and after each complete
tick. `PIO_BREAK_PIN_CHANGE` compares each watched pin with its level on
that block's pads at the start of the run, even when blocks have private
pads. A chip run can stop on `PIO_BREAK_DMA_COMPLETE` when a channel finishes
a block during that run, including quiet and self-triggered transfers.
An old interrupt flag cannot trigger this breakpoint.

`PIO_BREAK_EXECUTE` matches a fetched attempt, including stall retries.
`PIO_BREAK_COMMIT` waits for completion of a fetched word. Both require
a fresh clock. See [source breakpoints](design/debugging.md) for the
difference between a PC hit and an executed instruction.

Use [clock records](design.md) to keep the clocked action separate from
the state after callbacks. The [chip recorder](design/dma-trace.md)
also records FIFO levels before and after arbitration. Apply
[scheduled host actions](design/host.md) before the corresponding tick.
The same guide explains GPIO contention and rolling trace history.

## State and stalls

- `pio_sim_sm_restart` clears ISR, shift counters, pending execution, delays,
  stalls and sticky writes. It marks OSR empty and preserves its contents,
  PC, X/Y, FIFOs, debug flags and divider phase.
- `pio_sim_sm_set_config` preserves elapsed divider phase modulo the new
  period. For example, changing the divider from 10 to 2.5 after eight
  clocks leaves half a clock of phase. The next enable comes two clocks
  later. Use `pio_sim_sm_clkdiv_restart` to start with zero phase.
- `pio_sim_sm_init` disables the machine, applies configuration, clears
  FIFOs and debug flags, restarts execution and divider phase, and sets the
  starting PC. `NULL` selects SDK defaults. `pio_sim_init` resets the block.
- `pio_sim_sm_exec` attempts a forced word immediately. It skips its delay.
  A forced stall retries on system clocks even when disabled. A second
  forced word can replace it. `mov exec` and `out exec` schedule a word
  for a subsequent machine cycle. A forced stall overwrites that pending word.
- An `out` that begins with an empty OSR under autopull needs a refill
  cycle. An `out` that reaches the threshold can load the next word as it
  finishes. `pull noblock` with no data copies X without raising TXSTALL.
- The model retries an autopushing `in` when RX is full. It samples once,
  when there is room. On RP2350 disable autopush for indexed RX modes.
  Host code can use `pio_sim_sm_rxfifo_try_get` in PUT mode or
  `pio_sim_sm_rxfifo_try_put` in GET mode. PUTGET is private to the machine.
- An empty TX FIFO can leave data in OSR. For a streaming loop, use
  `pio_sim_run_until_tx_drained` to wait for a fresh blocking stall. Bound
  every wait and check the final condition.

## GPIO and DMA limits

Each block sees a 32-pin window. RP2350 can shift that window by 16 to
reach GPIO 47. The model exposes the full window regardless of the pins
bonded out on a specific package or board.

Host pin access, stimulus, snapshots and breakpoints use absolute GPIO
numbers. State machine pin bases and `pio_sim_sm_set_consecutive_pindirs`
use positions within the window. In [example 11](../examples/README.md),
`pio_sim_set_pin(first, 40, true)` drives the pin that
`sm_config_set_in_pins(&config, 24)` selects at base 16.
The [assembler](assembler.md) translates absolute `wait gpio` operands at load time.

Joining a shared group preserves output latches and starts a fresh set of
pads. Configure pin routing, external inputs and pulls after joining.
By default, inputs are enabled, pulls are off and any PIO may drive a pin.
Use `pio_sim_pads_reset_hw` for power-on pad settings, then
`pio_sim_gpio_init` to route a pin to its PIO and enable its input. On RP2350
this releases isolation, which latches pad controls including pull selection
and input enable. A chip driver wins over an external driver, then pulls
apply. Both pulls together hold the last sampled driven value. A floating pin
reads low. Drive strength, slew, contention and metastability are unmodelled.

DMA models PIO requests, timers, chaining, interrupts, rings and a sniffer.
A round visits all ready high-priority channels and one normal channel.
Requests are sampled as levels and transfers are atomic. The model omits
bus pipelines, other peripherals, bus errors and RP2350 memory protection.
Byte and halfword TX writes replicate across 32 bits. For a right-shifted
UART byte, read `pio_dma_addr_rxf_offset(block, sm, 3)` with `DMA_SIZE_8`.

Select `PIO_DMA_DREQ_PIO_TX(block, sm)` or `PIO_DMA_DREQ_PIO_RX(block, sm)`
to pace a channel from the corresponding FIFO. Only the selected request
gates a transfer. With the default `PIO_DMA_TREQ_FORCE`, a full TX FIFO
drops a write and sets `PIO_FDEBUG_TXOVER`. An empty RX FIFO returns zero
in the model and sets `PIO_FDEBUG_RXUNDER`. Both transfers count towards
DMA completion.

When a transfer finishes, the simulator records the completion and handles
any self-trigger before raising the interrupt and calling its hook. A hook
can acknowledge the interrupt and reconfigure an idle channel. The original
chain target is triggered after the hook returns. A quiet channel defers
the interrupt and hook until a null trigger.

## Instance lifetime and ownership

Keep initialised instances at stable addresses. Groups, attached blocks,
DMA buffers, stimulus arrays and callback contexts must outlive their use.
The caller owns buffer bounds and ring alignment. Independent instances
can run concurrently. Synchronise access to a shared instance.

Move a block between ticks by including it in a new `pio_sim_group_init`
or `pio_sim_group_init_shared` call. The old group stops ticking it and
reconnects the remaining RP2350 IRQ neighbours. The other blocks keep their
GPIO function numbers. Group enable masks follow the remaining blocks in
their original order. On pins accepting writes from any PIO, the latest
level and direction from the remaining blocks apply independently. An empty
group can safely be ticked.

The DMA controller set up by `pio_chip_init` keeps slot `n` assigned to
`chip.blocks[n]`. While a block is outside `chip.grp`, channels using its
FIFOs or DREQs stay busy with their addresses and counts unchanged. They
resume when the block rejoins, or you can abort them. Other channels keep
running. `pio_dma_channel_try_configure` rejects requests that depend on an
absent block. A controller wired explicitly with `pio_dma_init` keeps its
connections across group changes.

Call `pio_sim_group_deinit` to return every member to its private pads
before resetting individual members, discarding the group while keeping its
blocks, or reusing the same group storage with a disjoint set of blocks.

## References

- [RP2040 datasheet](https://datasheets.raspberrypi.com/rp2040/rp2040-datasheet.pdf), especially chapters 2 and 3.
- [RP2350 datasheet](https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf), especially chapters 8 through 12.
- [Pico SDK PIO API](https://www.raspberrypi.com/documentation/pico-sdk/hardware.html#group_hardware_pio).
