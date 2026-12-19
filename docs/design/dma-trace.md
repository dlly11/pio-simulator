# Whole-chip DMA tracing

[Tool overview](../design.md) · [Tick order](../model.md)

A per-block trace runs before DMA. A chip breakpoint runs after DMA.
Both observations are useful. Put them on one timeline so a FIFO word
that arrives and leaves during one clock is visible.

## Follow four clocks of a DMA loopback

Load `pull / mov isr, osr / push` at PC 29 on PIO1 SM0. Start with empty
queues. Pace channel 0 from PIO1 TX0 to write 42 from memory. Pace channel
1 from PIO1 RX0 to read a word into memory. Each channel has count 1.
These results were measured on both simulator targets with the existing
cycle hook and a capture after each `pio_chip_tick`.

| Clock | SM action | TX/RX before DMA | Transfer | TX/RX at end | Fresh completions | Raw IRQ flags |
| ---: | --- | --- | --- | --- | ---: | ---: |
| 1 | PC 29 stalls on TX | 0/0 | Channel 0 writes 42 | 1/0 | 1 | 1 |
| 2 | PC 29 commits | 0/0 | None | 0/0 | 0 | 1 |
| 3 | PC 30 commits | 0/0 | None | 0/0 | 0 | 1 |
| 4 | PC 31 commits | 0/1 | Channel 1 reads 42 | 0/0 | 2 | 3 |

At clock 4 the RX request is asserted for arbitration, memory receives
42, and an RX-ready breakpoint sees an empty queue. A DMA completion
breakpoint for channel 1 hits. The IRQ flags are sticky.

## Capture one frame per clock

Call `pio_chip_record_begin(&rec, &chip)` with a `pio_chip_recorder_t`,
then call `pio_chip_record_tick(&rec)` once per clock. The latest
`pio_chip_frame_t` is in `rec.frame`. Its `block[n]` records carry
the same [clock actions](../design.md) as a standalone capture.

Begin captures current levels, queue depths, busy bits, counts and interrupt
state at elapsed clock 0. Use the same depths for both queue samples. No
action, arbitration, transfer or fresh completion has occurred. Read
decisions only for elapsed clocks above zero. Beginning a recording does
not reset the chip, consume a request or advance time.

Each record call replaces one `pio_chip_tick`. Keep the chip alive and use
the recorder for every chip clock in the interval. Copy a frame to retain
it across calls. Reject null arguments and elapsed counter overflow before
advancing. Start a new recording after chip reset. The recorder owns no
hooks. Existing device, instruction, cycle and completion callbacks still run.

### Sampling points

| Phase | Values to save |
| --- | --- |
| PIO step | Save each machine's action before hooks can run host instructions. |
| After all block callbacks | Capture TX and RX depths immediately before DMA. A cycle callback may have changed them. |
| After pacing timers advance | Sample available PIO requests by DREQ number, pending timer credits by timer index, and each channel's eligibility. |
| During issue | Capture the selected channel, request, endpoints, width in bytes and data from the actual transfer. |
| After completion, callbacks and chaining | Capture final block snapshots, busy mask, remaining counts, fresh completion mask, raw interrupt flags and per-line interrupt status. |

The scheduler checks disabled, idle, invalid configuration, detached
dependencies and missing pacing requests in that order. Look in
`decision[channel]` for `PIO_DMA_DISABLED`, `PIO_DMA_IDLE`,
`PIO_DMA_INVALID`, `PIO_DMA_DETACHED`, `PIO_DMA_WAIT_TIMER` or
`PIO_DMA_WAIT_DREQ`. An eligible loser has `PIO_DMA_READY` and the
winner has `PIO_DMA_ISSUED`.
Only the selected request gates an attached transfer. An unpaced write
to a full FIFO still issues and sets the existing debug flag.

`transfer.value` comes from the actual bus access after lane selection
and channel byte swapping, restricted to the element width, before
narrow TX replication. The sniffer has its own transforms. The transfer
is saved before a completion hook can reconfigure the channel. Memory
endpoints carry the kind alone, with host addresses omitted.

The `active` mask uses physical `chip.blocks[n]` indices. Keep these indices
when the clock group is reordered. Clear inactive records and ignore their
samples. A returning block keeps its own local cycle count. Use the
recorder's elapsed counter for the common time axis. DREQ bits follow the
controller's attached slots. A missing slot supplies no requests, and an
active channel depending on it reports `DETACHED` until it returns.

## Write a chip VCD

Select signals with `pio_chip_vcd_selection_t`. Its `pins` mask applies
to every block, `machines[n]` selects machines on each physical block
and `channels` selects DMA channels. A null selection enables everything.
The writer copies the masks and rejects out-of-range bits.

Begin at frame zero. Keep the stream and recorder alive until end.
Write once after every successful record tick. A duplicate, skipped or
decreasing frame, a changed clock rate or timestamp overflow latches a
failure. The writer uses the exact frequency ratio and a one-picosecond
timescale. Ending the writer flushes the stream and reports any failures.

| VCD scope | Signals |
| --- | --- |
| `chip.pioN` | Active bit, local cycle, IRQ, pad levels, output enables and registered inputs. Group pins by block so private pads are unambiguous. |
| `chip.pioN.smM` | Existing final SM signals plus the clock action, origin, attempted PC and word, and `tx_before` and `rx_before`. |
| `chip.dma` | DREQs, credits, fresh completion bits, raw and masked interrupt status. |
| `chip.dma.chN` | Decision, busy, remaining count, transfer valid, request, endpoints, width and value. |

The writer emits changes only. Each selected channel has a `valid`
signal. Payloads are zero on idle clocks. Transfers on consecutive
clocks can keep `valid` high. Use the 64-bit `elapsed` signal to
distinguish repeated identical transfers. The block-level
`gpioN_conflict` signals show [GPIO contention](host.md).

### Stop on a transfer

This caller records the four-clock example through channel 1's
completion, including the final memory write. Check the frame's completion
bits inside the loop. An additional call to a run helper would advance the
chip outside the recording.

```c
static inline bool trace_reply(pio_chip_t *chip, FILE *stream, uint64_t limit)
{
    pio_chip_recorder_t rec;
    pio_chip_vcd_t writer;
    if (!pio_chip_record_begin(&rec, chip) ||
        !pio_chip_vcd_begin(&writer, stream, &rec, NULL)) {
        return false;
    }
    bool done = false;
    while (!done && rec.frame.elapsed < limit) {
        if (!pio_chip_record_tick(&rec) || !pio_chip_vcd_write(&writer)) {
            break;
        }
        done = (rec.frame.completed & (UINT32_C(1) << 1)) != 0;
    }
    return pio_chip_vcd_end(&writer) && done;
}
```

A self-triggered channel can complete a transfer block and remain busy.
Quiet completions still appear in `completed`. A quiet null trigger can
raise an interrupt without a transfer. Use `intr` and `ints[line]` for
final raw and masked interrupt levels after callbacks.
