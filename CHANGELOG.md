# Changelog

All notable changes to this project are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased] (0.6.0)

### Fixed

- Match SDK shift defaults, restart and init semantics. Correct stalled forced
  instructions, autopull timing, nonblocking pulls and debug flags.
- Commit IRQ and GPIO writes across machines at clock boundaries. Preserve
  output latches across mux changes and model per-block input latency.
- Correct RP2350 pad reset, isolation, narrow DMA writes, mixed-priority
  arbitration, reflected CRC input, byte swapping and parity.
- Check chip-specific crystal and PLL limits. Preserve fractional clock
  rates during time conversion and saturate results that exceed 64 bits.
- Handle more pioasm syntax, symbol scope and invalid directives. Test
  encodings, configuration and rejections against the SDK assembler.
- Reject misplaced operand commas, post-decrement in expressions, `push`
  without an RX queue and RP2350 autopush with indexed RX slots.
- Check syntax in unused definitions, allow bit reversal after binary
  operators and accept zero-padded literals that fit in 32 bits.
- Preserve signed division and right shifts through named definitions.
  Check absolute `wait gpio` operands against the selected RP2350 window
  and report the physical GPIO when a machine stalls.
- Allow trace hooks to detach during a tick. Reject late stimulus without
  discarding pending events and advance all blocks before cycle callbacks.
- Preserve the original PC and instruction in pending trace notifications
  when a callback executes a host instruction on another machine.
- Check RP2040 system clock dividers and DMA interrupt acknowledgements.
- Preserve the fractional phase when shortening a running or disabled
  state machine's divider, preventing a burst of extra instructions.
- Remove moved PIO blocks from the old group's tick order, shared GPIO
  drivers and RP2350 IRQ ring. Preserve the other blocks' GPIO functions.
- Pause chip DMA transfers that depend on a moved block until it rejoins.
  Keep FIFO and DREQ numbers stable for the remaining blocks.
- Compare pin-change breakpoints against each watched block's starting
  levels when blocks use separate pads.
- Apply the same pioasm rounding rules to `.clock_div` when creating a
  configuration and when updating an existing one.
- Release instruction memory after failed setup in the shared-memory guide.

### Added

- Optional `pio-sim` command for running a named program, driving GPIOs,
  checking pins and FIFOs, and writing a VCD or CSV execution profile.
- Interactive `pio-sim --debug` sessions with clock and instruction stepping,
  source and disassembly views, editable breakpoints, FIFO inspection and
  host commands. Scripts can supply commands on standard input.
- Whole-run CLI assertions for UART, SPI, I²C and WS2812. Check complete
  frames, byte counts, acknowledgements, pixel values and edge timings.
  Configure pull-ups and output shifting directly on the command line.
- Source maps, exported assembler constants and breakpoints for fetched
  attempts and commits. The clock recorder distinguishes fetches, injected
  instructions and forced retries even when hooks change the machine.
- Whole-chip snapshots and VCD traces with pre-DMA FIFO depths, request
  levels, arbitration results, transferred data and interrupt status.
- Scheduled host operations, rolling waveform history and GPIO contention
  reports with per-machine writer masks.
- UART, SPI, I²C and WS2812 generators and decoders, compact wire captures,
  logic analyser CSV replay and per-edge comparison with clock tolerance.

- Program placement and removal, SM claims, checked setup, GPIO initialisation
  and opt-in strict index validation. Check host access to indexed RX slots.
- `pio_sim_add_program_and_init_sm` places a program and initialises one
  state machine together. Failed attempts leave both unchanged.
- Scheduled inputs, stall reports, breakpoints, disassembly, cycle traces,
  VCD output and a Pico/Pico 2 timing comparison.
- `pio_vcd_begin_clock` records timestamps using the full clock ratio.
  `pio_sim_group_deinit` returns grouped blocks to standalone operation.
- Cross-block and DMA completion breakpoints, C++ linkage and a POSIX UART
  recorder for timing, fractional divider and RX stall comparisons.
- RP2350 DMA count and address modes, RX FIFO byte offsets, and examples
  for UART RX, I²C, IRQ synchronisation, capture, PIO v1 and unit tests.
- Exhaustive instruction round trips across side-set layouts and GPIO window
  checks, generated pioasm cases and repeatable comparisons between builds.

### Changed

- Single-source IRQ enables now take an SDK source index.
- Only the selected DMA request paces a transfer. Unpaced FIFO overruns
  and underruns now complete the transfer and set the corresponding debug flag.
- The layouts of `pio_sim_t`, `pio_sm_t`, `pio_program_t`, `pio_dma_t`,
  `dma_channel_config`, `pio_chip_t` and `pio_vcd_t` changed. Rebuild
  consumers with matching headers.
- The CMake target leaves the choice of language standard to the consumer.
  The library still builds as C11.
- Versioned CMake requests must match the package's major and minor versions.
- A checkout without Unity builds the library by default. Explicitly enabled
  tests still require the submodule.

## [0.2.2] - 2026-08-29

Two behavioural bug fixes, both in how the pads resolve which state
machine is driving a pin.

### Fixed

- **A FUNCSEL change re-resolves the pads.** Routing a pad away from a PIO now
  stops that PIO's drive reaching it at once, the way the combinational function
  mux behaves on silicon. Before, the pad did not move until an unrelated
  pin/pindir write or the next tick resolved it. `pio_sim_gpio_set_function`
  refreshed only the routing caches and left the resolved PIO output enable
  stale, so a state machine that was no longer routed anywhere masked the newly
  selected peripheral straight back out. A pad borrowed from the PIO through
  SIO, driven and read back with no tick in between, never followed its drive.

- **Enabled SMs outrank disabled ones for pin directions.** `pio_pads_resolve` no
  longer lets a configured-but-disabled state machine's persistent pindir claims
  block an enabled lower-numbered SM sharing the same pins. Real silicon keeps
  per-pin OE latches that the active writer overwrites, so a parked SM cannot
  hold a pad against a running one. A debug probe's disabled JTAG SMs (SM1/SM2)
  against its running SWD SM (SM0) on one shared SWCLK/SWDIO pair used to leave
  the pad output-locked, which made an attached device's responses invisible.
  Priority is now (enabled, SM number). Pre-enable pindir setup on an
  otherwise-unclaimed pin still reaches the pad, and a claim revives at the
  enable edge, since `pio_sim_sm_set_enabled` and the mask variant re-resolve
  the pads.

## [0.2.1] - 2026-07-12

One behavioural bug fix.

### Fixed

- **PULL under autopull.** The no-op barrier rule now applies only when the
  OSR is *full* (shift count 0), per RP2040 datasheet §3.4.7/§3.5.4.2. A PULL
  on a partially consumed OSR executes normally again, discarding the residue
  and loading a fresh word, so programs that realign on a transfer boundary
  (e.g. a JTAG prologue's `pull` after an odd-length scan) behave as on
  hardware. The over-broad rule (introduced with the barrier fix) made such
  PULLs silently no-op, leaving stale residue in the OSR.

## [0.2.0] - 2026-07-11

Clears the audit backlog: assembler pioasm error-parity, simulator/GPIO fidelity,
regression coverage, one new host API, doc corrections, and CI/portability
hardening.

### Added

- **`pio_sim_irq_force`.** Host-side setter for an SM IRQ flag (models the
  `IRQ_FORCE` register), the SET counterpart to `pio_sim_irq_clear`.

### Fixed

- **Assembler pioasm error-parity.** Inputs the real `pioasm` rejects are now
  rejected too (each pinned with a negative test, since the bit-exact differential
  can't see them): v1-only constructs used under `.pio_version 0`; `wait jmppin`
  offset capped at 0..3; `mov rxfifo[]` requires a matching `.fifo` join; `.set`
  capped at 0..5; `.wrap`/`.wrap_target` placement + duplicate; `.mov_status`
  positional markers; `.in` zero/`v0`-must-be-32 counts.
- **Clock divider.** `sm_config_set_clkdiv` rounds the float divisor to the
  nearest 1/256 (the SDK default) instead of flooring.
- **GPIO.** `pio_sim_pin_is_pio_output` now honours the IO_BANK0 OEOVER stage,
  so a pad forced hi-Z by `OEOVER=LOW/INVERT` is no longer reported as an output.
- **OUT/MOV EXEC.** The executing word's own delay is ignored (per the
  datasheet); it no longer stacks with the injected instruction's delay.
- **Docs.** Bus-keeper reclassified as a sim-only convenience (silicon has no
  keeper); MOV STATUS<-IRQ neighbour-select documented as one-hot bits, not an
  ordinal; `pio_fifo_t` head/tail comments corrected; `pio_asm_load_program`
  failure paths and the shared pacing-timer simplification documented; the local
  `clang-format` command in README/CONTRIBUTING covers all fuzz harnesses.

### Changed

- **Assembler.** A program with more than `PIO_ASM_MAX_PUBLIC` public labels
  now errors instead of silently dropping the extras.
- **Build.** `CMAKE_C_EXTENSIONS OFF`: the matrix builds strict `-std=c11`.
- **CI.** Format and clang-tidy gates are glob/compile-database driven (no
  hand-maintained file lists); every GitHub Action is pinned to a commit SHA with
  a Dependabot config; the fuzz job (0.1.1) uploads crash reproducers on failure.

### Tests

- Regression pins for previously-unexercised but correct simulator branches
  (`wait 0 irq`/`pin`, OUT PINDIRS, autopush threshold 0, conditional push/pull
  fire boundary, joined-FIFO flags, inter-PIO WAIT neighbour clear, RX register
  file autopush stall).

## [0.1.1] - 2026-07-11

### Fixed

- **DMA.** `pio_dma_channel_configure()` now clamps an out-of-range `CHx_CTRL`
  `DATA_SIZE` on the register-write path, not only in the
  `channel_config_set_transfer_data_size()` setter. A caller that hand-built the
  config struct could set `data_size` past 32-bit, making the transfer engine
  shift a word by up to 56 bits (undefined behaviour) and read/write past the
  4-byte transfer word. `DATA_SIZE` is a 2-bit field on silicon, so the model now
  truncates it at the boundary, matching the sibling `RING_SIZE`/`CHAIN_TO` guards.
- **Assembler.** `in status, <n>` is now accepted (encodes `0x40a8`), matching
  real `pioasm`; it was previously rejected in error. The simulator already reads
  `STATUS` as an `IN` source, and the encoding is now pinned bit-exact against
  `pioasm` in the differential corpus.

### Changed

- **CI.** The fuzz job now points crash/leak/oom/timeout reproducers at a
  dedicated directory (`-artifact_prefix`) and uploads them as a build artifact
  when a run fails, so a red fuzz leg yields a downloadable minimized input
  instead of discarding it with the runner.

## [0.1.0] - 2026-07-11

First tagged release: a complete, pure-C11 functional simulator and
pioasm-compatible assembler for the RP2040 / RP2350 PIO block, with the chip
around it (pads, DMA, clock tree) modelled too.

### Added

- **PIO simulator.** The full instruction set (JMP, WAIT, IN, OUT, PUSH, PULL,
  MOV, IRQ, SET) with side-set, per-instruction delay, OSR/ISR shift registers
  (autopush/autopull with configurable thresholds), joinable 4-deep TX/RX FIFOs,
  scratch registers, and rate-exact per-SM fractional clock dividers, stepped one
  system clock per `pio_sim_tick()`.
- **pioasm-compatible assembler.** Every mnemonic, operand form and directive,
  full integer expressions over defines and labels, cross-checked **bit-exact**
  against the real `pioasm` in CI.
- **Shared pad model.** PADS_BANK0 pad registers and the IO_BANK0 FUNCSEL mux
  (output/OE/input overrides), with several state machines and an external device
  model driving and sampling the same wires under hardware-exact arbitration.
- **DMA controller.** 12 channels (RP2040) / 16 (RP2350): address generation with
  ring wrap, 8/16/32-bit transfers, byte swap, DREQ pacing (PIO TX/RX, fractional
  timers, unpaced), chaining, per-channel IRQs, and the CRC sniffer.
- **Clock tree.** XOSC → PLL_SYS → clk_sys with datasheet-validated limits and
  exact 64-bit tick⇄time conversion.
- **Chip umbrella.** Every PIO block + shared pads + DMA + clock tree behind one
  `pio_chip_tick()`.
- **RP2040 / RP2350 targets.** Selected with `PIO_SIM_PIO_VERSION` (or the CMake
  `PIO_SIM_PLATFORM`); the v1-only API is compiled out of a v0 build, so using
  it on an RP2040 target is a compile error rather than a silent surprise.
- **Reentrancy.** No mutable global state and no allocation; all state lives in
  caller-owned structs, so independent instances don't interfere.
- **Packaging.** CMake `install` + `find_package(pio_sim)` linking
  `pio_sim::pio_sim`, with the platform feature set pinned via a PUBLIC compile
  definition.
- **Docs & examples.** Six standalone, CI-run reference programs and a generated
  Doxygen API reference (published to GitHub Pages).
- **CI.** Build (gcc + clang-21) × RP2040/RP2350, ASan/UBSan, clang-tidy,
  cppcheck, clang-format, the pioasm differential, libFuzzer harnesses
  (assembler, execution core, DMA), and an 80% line-coverage gate.

[Unreleased]: https://github.com/dlly11/pio-simulator/compare/v0.2.2...HEAD
[0.2.2]: https://github.com/dlly11/pio-simulator/compare/v0.2.1...v0.2.2
[0.2.1]: https://github.com/dlly11/pio-simulator/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/dlly11/pio-simulator/compare/v0.1.1...v0.2.0
[0.1.1]: https://github.com/dlly11/pio-simulator/compare/v0.1.0...v0.1.1
[0.1.0]: https://github.com/dlly11/pio-simulator/releases/tag/v0.1.0
