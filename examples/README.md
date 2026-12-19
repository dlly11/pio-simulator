# Examples

Each C file has its own `main` and returns a nonzero exit status on failure.
The checks stay active in release builds. Start with blink for the full setup.
Later examples share a small loader and the `CHECK` macro in `example.h`.

From the repository root, run the following commands.

```sh
cmake -S . -B build -DPIO_SIM_BUILD_EXAMPLES=ON
cmake --build build
./build/examples/03_uart_tx
./build/examples/12_waveform trace.vcd
```

Open `trace.vcd` in a waveform viewer such as GTKWave. Watch the first
`pull` stall, the host supply a word, then GPIO 0 pulse high for three clocks.
The example uses `pio_vcd_begin_clock` to retain the exact system frequency
when you change the clock tree. Omit the filename to stream VCD to standard output.

Examples 03, 04, 05 and 08 retain GPIO changes and check the transmitted
data with the [protocol decoders](../docs/design/protocols.md). Example
07 uses the UART generator and deliberately corrupts a stop bit.

| Program | What it checks |
| --- | --- |
| [01_blink](01_blink.c) | A two-instruction loop produces `11001100` on GPIO 0. |
| [02_fifo_echo](02_fifo_echo.c) | A full FIFO applies backpressure without losing word order. |
| [03_uart_tx](03_uart_tx.c) | Pad reset, GPIO routing, idle level and every clock of an 8N1 frame. |
| [04_ws2812](04_ws2812.c) | Two pixels at 800 kbit/s, including pulse widths, bit periods and a 300 µs reset gap. |
| [05_spi_dma](05_spi_dma.c) | Mode 0 clock edges and data from byte-wide DMA writes. |
| [06_chip_bus](06_chip_bus.c) | A transfer between PIO0 and PIO1 through shared pads and DMA. |
| [07_uart_rx](07_uart_rx.c) | Scheduled input produces a byte or a framing error. |
| [08_i2c](08_i2c.c) | An open-drain device acknowledges one address and ignores another. |
| [09_irq_sync](09_irq_sync.c) | Two programs share instruction memory and complete an IRQ handshake. |
| [10_logic_analyser](10_logic_analyser.c) | A DMA completion breakpoint stops capture after 16 samples. The sniffer checks their sum. |
| [11_rp2350](11_rp2350.c) | GPIO 40 at window position 24, indexed RX storage and IRQ breakpoints on two PIO blocks. Requires PIO v1. |
| [12_waveform](12_waveform.c) | Cycle traces include FIFO stalls and instruction delays. |
| [13_unit_test](13_unit_test.c) | Three isolated bit-reversal tests use a bounded wait. |

With [tests enabled](../CONTRIBUTING.md), run the examples together with
`ctest --test-dir build -L examples --output-on-failure`.
