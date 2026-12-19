# Execution profiling

[Tool overview](../design.md) · [Command line](cli.md) · [Chip records](dma-trace.md)

A profile answers two related questions. How many times did a machine try
an instruction, and how much elapsed time did it spend waiting? A divider
greater than one makes those numbers different.

## Record an interval

One caller-owned profile measures one machine over a continuous interval.
Feed it standalone records or the corresponding active block from a chip
frame. A program can profile several machines from the same record.

```c
static bool profile_interval(pio_sim_t *pio, unsigned clocks, FILE *stream)
{
    pio_profile_t profile;
    if (!pio_profile_init(&profile, 0)) {
        return false;
    }
    for (unsigned i = 0; i < clocks; i++) {
        pio_block_tick_t tick;
        if (!pio_sim_tick_capture(pio, &tick) || !pio_profile_add(&profile, &tick)) {
            return false;
        }
    }
    return pio_profile_write_csv(&profile, stream);
}
```

Initialise or reset with `pio_profile_init`. Start with the first completed
clock of interest, skipping the initial snapshot. The first record sets
the capacities and starting cycle. The caller selects a single physical
block. Require consecutive local cycles thereafter. Close the interval
when changing FIFO layout, replacing code or moving the block. This keeps
the meaning of each PC and queue stable.

A null pointer, invalid machine, duplicate or skipped clock, bad level,
changed capacity or sample overflow returns false without a partial
update. Each counter grows by at most one per sample. The profile stores
only totals and fixed histograms.

## Counting rules

Choose exactly one primary category per clock from the recorded action.

| Action | Category | Additional detail |
| --- | --- | --- |
| Idle, disabled at entry | `disabled` | An old stall can remain latched. |
| Idle, enabled at entry | `divider_wait` | The clock divider withheld an enable. |
| Delay | `delay` | One delay cycle consumed. |
| Stall | `stalled` | Increment `stall_attempts[reason]`. |
| Commit | `committed` | Count the origin and, for a fetch, the attempted PC. |

The five primary counters sum to `samples`. Report commits per system clock
as `committed / samples` and leave rates undefined for an empty interval.
Keep the integer counts authoritative.

- For fetched attempts update `pc_commits` or `pc_stalls`. Count commits
  of queued words separately in `exec_commits` and forced retries in
  `host_commits`. These plus the sum of `pc_commits` equal `committed`.
  A forced retry can consume a clock even while disabled. Immediate
  host instructions, including ones issued by hooks, add no samples.
- Increment `waiting_clocks[reason]` on each stalled attempt and each
  enabled divider wait with that reason pending. Exclude a successful retry
  and disabled idle clocks. This measurement overlaps primary categories.
  Keep TX, RX, refill, pin and IRQ reasons distinct.
- For each queue with positive capacity increment its final depth bin,
  including zero. Derive minimum, peak, empty and full counts from the
  histogram. Mean utilisation is mean depth divided by capacity. A disabled
  queue or indexed RX storage has zero capacity and no histogram samples.
  A word consumed by DMA on the same tick appears only in the pre-DMA
  trace. The profile measures occupancy at clock boundaries.

## CSV and checks

Write `sm,metric,index,value` with decimal counts and LF endings. Emit
scalars in declaration order from `samples` through `committed`, followed
by `exec_commits`, `host_commits` and both capacities. Leave scalar indices
empty. Then emit the two reason tables in TX, RX, refill, pin, IRQ order
with lowercase names, both PC tables in ascending address order and both
depth tables from zero to capacity. Use the field names as metrics. Keep
zero rows for implemented bins. Omit capacity and histogram rows until
the first sample, and histogram rows for an absent queue. Leave the stream
open and return false on write failure.

The [UART example](../design.md) must have the following rows among its
results. Its TX word is consumed on the first clock.

```csv
sm,metric,index,value
0,samples,,100
0,delay,,62
0,stalled,,20
0,committed,,18
0,waiting_clocks,tx,20
0,pc_commits,30,8
0,pc_stalls,28,20
0,tx_level,0,100
```

For four clocks of an enabled blocking `pull` with divider 2 and
empty TX, expect two divider waits, two TX stall attempts and three
waiting clocks. Reinitialise a profile after replacing code, moving a
block or changing the queue layout.
