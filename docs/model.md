# Simulation timing and limits

One tick is a `clk_sys` cycle. `pio_sim_tick` advances one block,
`pio_sim_group_tick` advances linked blocks together and `pio_chip_tick`
also services DMA. Use only one of these for a given clock. The clock tree
converts elapsed ticks to time, with defaults of 125 MHz on RP2040 and
150 MHz on RP2350. `pio_clk_validate` checks the crystal range (1–15 MHz
or 1–50 MHz), PLL VCO (750–1600 MHz), PLL output (up to 133 or 150 MHz)
and dividers. Time conversions use the full ratio, saturating at `UINT64_MAX`.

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
   for each block. Update the bus keeper, increment the cycle count and emit
   cycle snapshots, including idle, stalled and delayed cycles.
5. On a chip tick, service up to one DMA element. Chip breakpoints observe
   the result. A cycle trace sees the FIFO state before DMA.

An SM output written on clock `n` can be sampled by a second SM on `n + 4`
with synchronisation, or `n + 2` with bypass. Bypass is per block and retains
the input register. For test setup, `pio_sim_sync_settle` primes the registers
from stable inputs without advancing time. The [board comparison](../tests/hardware/README.md)
checks this timing with a repeated waveform.

## State and stalls

- `pio_sim_sm_restart` clears ISR, shift counters, pending execution, delays,
  stalls and sticky writes. It marks OSR empty and preserves its contents,
  PC, X/Y, FIFOs, debug flags and divider phase.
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
reach GPIO 47. Host pin indices are absolute. The model exposes the full
window regardless of the pins bonded out on a specific package or board.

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

## Instance lifetime and ownership

Keep initialised instances at stable addresses. A shared group, attached
blocks, DMA buffers, stimulus arrays and callback contexts must outlive
their use. The caller owns buffer bounds and ring alignment. Independent
instances can run concurrently. Synchronise access to a shared instance.

## References

- [RP2040 datasheet](https://datasheets.raspberrypi.com/rp2040/rp2040-datasheet.pdf), especially chapters 2 and 3.
- [RP2350 datasheet](https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf), especially chapters 8 through 12.
- [Pico SDK PIO API](https://www.raspberrypi.com/documentation/pico-sdk/hardware.html#group_hardware_pio).
