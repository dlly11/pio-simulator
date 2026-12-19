# SPDX-License-Identifier: MIT
"""Protocol assertions against PIO output and independent GPIO events."""

from pathlib import Path
import tempfile

from cli_support import FIXTURES, TARGET, Runner


def uart(r):
    tx = (FIXTURES / "uart_tx.pio", "--side", 0, "--drive", 0, "--tx", "0x41")
    expected = ("--expect-uart", "0,8,0x41")
    r.run(*tx, "--out", "0,1", "--cycles", 100, *expected)
    # Side-set alone still produces a valid start bit when OUT goes to the wrong pin.
    wrong = (*tx, "--out", "1,1", "--cycles", 100, "--expect-pin", "9,0,0")
    r.run(*wrong)
    fail = r.run(*wrong, *expected, "--history", 2, "--vcd", "wrong.vcd",
                 "--hz", 1000000000, "--profile", "wrong.csv", status=1)
    assert "UART byte 0 expected 0x41, got 0x00" in fail.stderr
    assert "stop=failure" in fail.stdout
    trace = (r.directory / "wrong.vcd").read_text()
    assert [s for s in trace.splitlines() if s.startswith("#")] == ["#98000", "#99000", "#100000"]
    assert "0,samples,,100\n" in (r.directory / "wrong.csv").read_text()
    good = (*tx, "--out", "0,1")
    two = (*good, "--tx", "0x42", "--cycles", 170)
    r.run(*two, "--expect-uart", "0,8,65,66")
    bad = r.run(*two, "--expect-uart", "0,8,65,67", status=1)
    assert "UART byte 1 expected 0x43, got 0x42" in bad.stderr
    assert "expected 1 byte, got 2" in r.run(*two, *expected, status=1).stderr
    assert "got 1" in r.run(*good, "--cycles", 100, "--expect-uart", "0,8,65,66", status=1).stderr
    for stop in [("--cycles", 0), ("--cycles", 80), ("--cycles", 100, "--break-label", "bitloop")]:
        assert "incomplete frame" in r.run(*good, *stop, *expected, status=1).stderr

    nop = r.write("hold.pio", ".program hold\nnop\n")
    frame = r.write("jitter.csv", "cycle,pin,drive\n0,2,0\n9,2,1\n")
    args = (nop, "--cycles", 81, "--initial", "2,1", "--stimulus", frame)
    bad = r.run(*args, "--expect-uart", "2,8,255", status=1)
    assert "UART timing error at clock 10" in bad.stderr and "8..8 clocks, got 9" in bad.stderr
    r.run(*args, "--expect-uart", "2,8,255,tol=1")
    r.write("jitter.csv", "cycle,pin,drive\n0,2,0\n")
    assert "framing error" in r.run(*args, "--expect-uart", "2,8,0", status=1).stderr

    # Two independent checks share a trace. Neither can hide the other's error.
    pair = (*good, "--cycles", 100, "--initial", "2,1", "--stimulus", frame, *expected)
    r.write("jitter.csv", "cycle,pin,drive\n0,2,0\n8,2,1\n")
    r.run(*pair, "--expect-uart", "2,8,255")
    bad = r.run(*pair, "--expect-uart", "2,8,1", "--expect-uart", "3,8,0", status=1)
    assert "GPIO 2  UART byte 0 expected 0x01, got 0xFF" in bad.stderr
    assert "GPIO 3  UART incomplete frame" in bad.stderr
    preview = r.run(*pair, "--expect-uart", "2,8,255", "--debug",
                    commands="s\nprotocols\nc\nprotocols\nq\n")
    assert "GPIO 0  UART 0x41\nGPIO 2  UART 0xFF\nCaptured protocols match." in preview.stdout
    if TARGET == "RP2350":
        r.run(tx[0], "--gpio-base", 16, "--out", "47,1", "--side", 47, "--drive", 47,
              "--cycles", 100, "--tx", 65, "--expect-uart", "47,8,65")


def spi(r):
    base = (FIXTURES / "spi_tx.pio", "--cycles", 80, "--out", "0,1", "--side", 1, "--drive", "0,2")
    tx = (*base, "--out-shift", "left,8", "--tx", "0xb3000000", "--tx", "0x5a000000")
    r.run(*tx, "--expect-spi", "1,0,0,2,0xb3,0x5a")
    r.run(*base, "--out-shift", "right,8", "--tx", 0xb3, "--tx", 0x5a,
          "--expect-spi", "1,0,0,2,0xb3,0x5a,lsb")
    select = r.write("cs.csv", "cycle,pin,drive\n0,2,0\n68,2,z\n")
    selected = (*tx, "--pull-up", 2, "--stimulus", select)
    preview = r.run(*selected, "--expect-spi", "1,0,0,2,0xcd,0x5a,cs=2,lsb",
                    "--debug", commands="regs\nc\nprotocols\nq\n")
    assert "OUT base=0 width=1 shift=left autopull=1 threshold=8  side base=1" in preview.stdout
    assert "SCK 1 DATA 0 CS 2  SPI 0xCD 0x5A" in preview.stdout
    r.run(*selected, "--expect-spi", "1,0,0,3,0xb3,0x5a,tol=1,cs=2")
    bad = r.run(*selected, "--expect-spi", "1,0,0,2,0xb3,0x50,cs=2", status=1)
    assert "SPI byte 1 expected 0x50, got 0x5A" in bad.stderr
    assert "SPI timing error" in r.run(*tx, "--expect-spi", "1,0,0,1,0xb3", status=1).stderr
    r.run(*tx, "--expect-spi", "1,0,0,2,0xb3,0x5a,cs=2", status=1)


def i2c(r):
    source = FIXTURES / "i2c_address.pio"
    tx = (source, "--cycles", 150, "--side", 1, "--pull-up", 0, "--pull-up", 1,
          "--tx", "0xa0000000", "--fail-contention")
    r.run(*tx, "--expect-i2c", "1,0,6,5,0xa0:nack,tol=2", "--expect-rx", 1)
    bad = r.run(*tx, "--expect-i2c", "1,0,6,5,0xa0:ack,tol=2", status=1)
    assert "I2C byte 0 expected 0xA0 ACK, got 0xA0 NACK" in bad.stderr
    ack = FIXTURES / "i2c_ack.csv"
    preview = r.run(*tx, "--stimulus", ack, "--expect-i2c", "1,0,6,5,0xa0:ACK,tol=2",
                    "--expect-rx", 0, "--debug", commands="c\nprotocols\nq\n")
    assert "SCL 1 SDA 0  I2C 0xA0 ACK" in preview.stdout
    ack = r.write("early.csv", "cycle,pin,drive\n98,0,0\n105,0,z\n")
    bad = r.run(*tx, "--stimulus", ack, "--expect-i2c", "1,0,6,5,0xa0:ack,tol=2", status=1)
    assert "I2C incomplete frame at clock 106" in bad.stderr


def ws2812(r):
    tx = (FIXTURES / "ws2812.pio", "--cycles", 520, "--side", 4, "--drive", 4,
          "--out-shift", "left,24",
          "--tx", "0x00ff0000", "--tx", "0xb3279d00")
    # 96 edges require the compressed capture to grow.
    r.run(*tx, "--expect-ws2812", "4,2,7,10,30,0x00ff00,0xb3279d")
    preview = r.run(*tx, "--expect-ws2812", "4,2,7,10,30,0x00ff00,0xb3279d",
                    "--debug", commands="c\nprotocols\nq\n")
    assert "GPIO 4  WS2812 0x00FF00 0xB3279D" in preview.stdout
    bad = r.run(*tx, "--expect-ws2812", "4,2,7,10,30,0x00ff00,0x0000ff", status=1)
    assert "WS2812 pixel 1 expected 0x0000FF, got 0xB3279D" in bad.stderr
    bad = r.run(*tx, "--expect-ws2812", "4,2,7,10,100,0x00ff00,0xb3279d", status=1)
    assert "WS2812 incomplete frame" in bad.stderr


def invalid(r):
    for protocol, cases in {
        "uart": ["0", "0,8", "0,8,", "0,8,,3", "0,8,0,", "48,8,0", "0,8,0x100",
                 "0,1,1", "0,8,1,tol=4", "0,8,1,tol=-1", "0,8,1,tol=0,tol=1",
                 "0,8,tol=1", "0,8,tol=1,42", "0,8,0,lsb", "0,8,0,cs=1", "0,4294967296,0"],
        "spi": ["1,1,0,2,1", "1,48,0,2,1", "1,2,4,3,1", "1,2,0,0,1", "1,2,0,1,1,cs=2",
                "1,2,0,2,1,cs=48", "1,2,0,2,1,cs=3,cs=4", "1,2,0,2,1,lsb,lsb"],
        "i2c": ["1,0,1,1,0xa0", "1,1,1,1,1:ack", "1,256,1,1,1:ack", "1,2,1,1,1:maybe",
                "1,0,2,2,256:ack", "1,0,2,2,12:nack,tol=2"],
        "ws2812": ["0,2,7,10,0,0", "0,2,7,10,10,0x1000000", "0,3,4,10,10,0,tol=1"],
    }.items():
        for spec in cases:
            option = f"--expect-{protocol}"
            result = r.run(FIXTURES / "uart_tx.pio", "--cycles", 10, "--vcd", "bad.vcd",
                           "--expect-uart", "0,8,1", option, spec, status=2)
            assert option in result.stderr and not (r.directory / "bad.vcd").exists()
    r.run(FIXTURES / "uart_tx.pio", "--list-constants", "--expect-uart", "0,8,65", status=2)
    r.run(FIXTURES / "uart_tx.pio", "--cycles", 0, "--pull-up", 48, status=2)
    for value in ["l", "left,", "right,0", "right,33", "left,1,1", "bad,8"]:
        r.run(FIXTURES / "uart_tx.pio", "--cycles", 0, "--out-shift", value, status=2)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        runner = Runner(Path(temp))
        uart(runner)
        spi(runner)
        i2c(runner)
        ws2812(runner)
        invalid(runner)
