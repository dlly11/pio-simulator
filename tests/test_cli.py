# SPDX-License-Identifier: MIT
"""Exercise the installed command contract in an isolated working directory."""

from pathlib import Path
import subprocess
import sys
import tempfile

from cli_support import FIXTURES, TARGET, Runner

VERSION, REFERENCE = sys.argv[3:]


def main(directory):
    runner = Runner(directory)
    run, write = runner.run, runner.write

    assert run("--version").stdout == f"pio-sim {VERSION} {TARGET}\n"
    assert "--expect-rx" in run("--help").stdout
    uart = FIXTURES / "uart_tx.pio"
    tx = (uart, "--out", "0,1", "--side", 0, "--drive", 0, "--tx", "0x41", "--cycles", 100)
    result = run(*tx, "--expect-pin", "9,0,0", "--vcd", "uart.vcd", "--profile", "uart.csv")
    assert "elapsed=100 stop=limit pc=28" in result.stdout
    assert "uart_tx.pio:8  SM0 PC 28" in result.stderr and "TX FIFO empty" in result.stderr
    reference = subprocess.check_output([REFERENCE], text=True, cwd=directory, timeout=8)
    assert (directory / "uart.vcd").read_text() == reference
    profile = (directory / "uart.csv").read_bytes()
    assert b"0,delay,,62\n0,stalled,,20\n0,committed,,18\n" in profile
    assert b"0,pc_commits,30,8\n" in profile and b"0,waiting_clocks,tx,20\n" in profile
    run(*tx, "--profile", "only.csv")
    assert (directory / "only.csv").read_bytes() == profile
    hit = run(*tx, "--break-label", "bitloop", "--break-line", 11, "--expect-pin", "9,0,0")
    assert "elapsed=9 stop=breakpoint pc=30 breakpoint=0 hit_pc=30 line=11" in hit.stdout
    for option, arg in [("--execute-line", 11), ("--commit-label", "bitloop")]:
        hit = run(*tx, option, arg, "--expect-pin", "17,0,1")
        assert "elapsed=17 stop=breakpoint pc=31" in hit.stdout and "hit_pc=30" in hit.stdout
    hit = run(uart, "--cycles", 0, "--break-line", 8)
    assert "elapsed=0 stop=breakpoint" in hit.stdout
    assert "elapsed=1" in run(uart, "--cycles", 1, "--execute-line", 8).stdout
    run(uart, "--cycles", 1, "--commit-line", 8, status=1)
    early = run(*tx, "--break-line", 11, "--expect-pin", "10,0,0", status=1)
    assert "stopped before" in early.stderr
    run(*tx, "--break-line", 10, status=2)
    run(*tx, "--break-label", "BITLOOP", status=2)

    # A trigger keeps pre-trigger timestamps absolute and includes the failing clock.
    triggered = ("--history", 2, "--hz", 1000000000)
    run(*tx, *triggered, "--vcd", "quiet.vcd")
    assert not (directory / "quiet.vcd").exists()
    run(*tx, *triggered, "--vcd", "bp.vcd", "--break-label", "bitloop")
    run(*tx, *triggered, "--vcd", "stall.vcd", "--trigger-stall")
    bad = run(*tx, *triggered, "--expect-pin", "9,0,1", "--vcd", "fail.vcd",
              "--profile", "short.csv", status=1)
    assert "clock 9: GPIO 0 expected 1, got 0" in bad.stderr
    assert "0,samples,,9\n" in (directory / "short.csv").read_text()

    def timestamps(file):
        return [int(line[1:]) for line in (directory / file).read_text().splitlines()
                if line.startswith("#")]

    assert timestamps("bp.vcd") == timestamps("fail.vcd") == [7000, 8000, 9000]
    assert timestamps("stall.vcd") == list(range(79000, 100001, 1000))

    listed = run(FIXTURES / "ws2812.pio", "--list-constants").stdout
    assert listed == ("scope,name,value,line\nprogram,T1,0x00000002,8\n"
                      "program,T2,0x00000005,9\nprogram,T3,0x00000003,10\n")
    listed = run(FIXTURES / "symbols.pio", "--list-constants").stdout
    assert "global,WIDTH,0x00000004,2\nprogram,CONSTANT,0x00000001,4\n" in listed
    listed = run(FIXTURES / "scope.pio", "--program", "second_program", "--list-constants")
    assert "program,LOCAL,0x00000002,6" in listed.stdout
    run(FIXTURES / "scope.pio", "--program", "missing", "--list-constants", status=2)
    lazy = write("lazy.pio", ".program test\n.define public BAD BAD\nnop\n")
    run(lazy, "--cycles", 0)
    run(lazy, "--list-constants", status=2)

    echo = write("echo.pio", ".program echo\npull\nmov isr, osr\npush\n")
    run(echo, "--tx", 42, "--expect-rx", 42, "--cycles", 3)
    run(echo, "--tx", 42, "--expect-rx", 42, "--cycles", 2, status=1)
    run(echo, "--tx", 42, "--expect-rx", 43, "--cycles", 3, status=1)
    run(echo, "--tx", 42, "--expect-rx", 42, "--cycles", 3, "--sm", 3)
    run(echo, "--tx", 1, "--tx", 2, "--cycles", 6, "--expect-rx", 1, "--expect-rx", 2)
    actions = write("actions.csv", "cycle,action,index,value\r\n0,enable,1,0\r\n1,enable,1,1\r\n"
                    "1,tx,1,0xAB\r\n4,rx,1,171\r\n4,tx,1,42\r\n5,irq,7,1\r\n")
    run(echo, "--cycles", 7, "--actions", actions, "--sm", 1, "--expect-rx", 42)
    run(echo, "--cycles", 7, "--actions", actions, status=2)
    actions = write("fail.csv", "cycle,action,index,value\n3,rx,0,43\n")
    bad = run(echo, "--cycles", 4, "--tx", 42, "--actions", actions, status=1)
    assert "fail.csv:2: clock 3" in bad.stderr and "got 0x0000002A" in bad.stderr
    actions = write("empty.csv", "cycle,action,index,value\n0,rx,0,*\n")
    run(echo, "--cycles", 1, "--actions", actions, status=1)
    push = write("push.pio", ".program fill\npush\n")
    full = run(push, "--cycles", 5, *(["--expect-rx", 0] * 4))
    assert "RX FIFO full" in full.stderr

    nop = write("nop.pio", ".program test\nnop\n")
    events = write("events.csv", "cycle,pin,drive\r\n0,4,1\r\n3,4,1\r\n3,4,0\r\n3,5,1\r\n8,4,z\r\n")
    run(nop, "--cycles", 9, "--stimulus", events, "--expect-pin", "4,4,0",
        "--expect-pin", "0,4,0", "--expect-pin", "4,5,1", "--expect-pin", "1,4,1")
    wait = write("wait.pio", ".program test\nwait 0 pin 0\n")
    assert "waiting for pin" in run(wait, "--in", 4, "--initial", "4,1", "--cycles", 2).stderr
    driver = write("driver.pio", ".program driver\nset pins, 1\nset pins, 0\n")
    command = (driver, "--cycles", 4, "--set", "2,1", "--drive", 2)
    conflict = run(*command, "--initial", "2,0", "--warn-contention")
    assert "clock 1: GPIO 2 contention" in conflict.stderr and "SM0=1" in conflict.stderr
    run(*command, "--initial", "2,0", "--fail-contention", status=1)

    capture = write("logic.csv", "Time [ns],Channel 2,gpio7\n"
                    "0,0,1\n10,1,0\n20,0,1\n30,1,0\n40,0,1\n")
    replay = (*command, "--hz", 100000000, "--replay", capture, "--input", 7, "--compare", 2)
    run(*replay, "--expect-pin", "0,7,1", "--expect-pin", "1,7,0", "--expect-pin", "4,7,1")
    extra = write("extra.csv", "cycle,pin,drive\n1,8,1\n2,8,0\n")
    run(*replay, "--stimulus", extra, "--expect-pin", "2,8,1", "--expect-pin", "3,8,0")
    run(*replay, "--initial", "7,1", status=2)
    run(*command, "--replay", capture, "--compare", 9, status=2)
    run(*command, "--replay", capture, "--compare", 2, "--input", 2, status=2)
    slow = write("slow.pio", ".program slow\nnop\nset pins, 1\nnop\nset pins, 0\n")
    measured = write("measured.csv", "cycle,gpio2\n0,0\n1,1\n3,0\n4,0\n")
    compare = (slow, "--set", "2,1", "--drive", 2, "--cycles", 4,
               "--replay", measured, "--compare", 2)
    bad = run(*compare, status=1)
    assert "GPIO 2 edge timing mismatch" in bad.stderr
    run(*compare, "--tolerance", 1)
    malformed = write("bad-logic.csv", "cycle,D0\n0,1\n1,x\n")
    bad = run(nop, "--cycles", 1, "--replay", malformed, "--input", 0, status=2)
    assert "bad-logic.csv:3" in bad.stderr

    upper = (driver, "--gpio-base", 16, "--drive", 40, "--set", "40,1",
             "--expect-pin", "1,40,1", "--cycles", 1)
    run(*upper, status=0 if TARGET == "RP2350" else 2)
    if TARGET == "RP2350":
        upper_wait = write("upper.pio", ".program upper\nwait 1 gpio 40\n")
        context = run(upper_wait, "--cycles", 1, "--gpio-base", 16)
        assert "upper.pio:2" in context.stderr and "gpio 40" in context.stderr
        run(driver, "--cycles", 1, "--gpio-base", 16, "--drive", 15, status=2)
        run(driver, "--cycles", 1, "--out", "31,2", status=2)
    else:
        run(driver, "--cycles", 1, "--gpio-base", 16, status=2)

    for contents in ("cycle,pin\n0,0,1\n", "cycle,pin,drive\n0,0,2\n",
                     "cycle,pin,drive\n0,1,1,\n", "cycle,pin,drive\n1,1,1\n0,1,0",
                     "cycle,pin,drive\n2,0,1\n", "cycle,pin,drive\n0,48,0\n"):
        bad = write("bad.csv", contents)
        result = run(nop, "--cycles", 2, "--stimulus", bad, "--vcd", "invalid.vcd", status=2)
        assert "bad.csv:" in result.stderr
        assert not (directory / "invalid.vcd").exists()
    for contents in ("cycle,action,index,value\n0,tx,0,zzz", "cycle,action,index,value\n0,irq,9,1",
                     "cycle,action,index,value\n0,enable,0,2", "cycle,action,index,value\n0,bad,1,1"):
        run(nop, "--cycles", 2, "--actions", write("bad.csv", contents), status=2)
    for args in [
        [], ["--cycles"], ["--list-constants", "--cycles", 1], ["--cycles", -1],
        ["--cycles", 0, "--cycles", 1], ["--cycles", 2**64], ["--cycles", "0x"],
        ["--cycles", " 1"], ["--cycles", 1, "--sm", 4], ["--cycles", 1, "--bogus"],
        ["--cycles", 2, "--initial", "1,0", "--initial", "1,1"], ["--cycles", 0, "--tx", 2**32],
        ["--cycles", 0, "--expect-pin", "1,0,1"], ["--cycles", 0, "--side", 0],
        ["--cycles", 1, "--history", 0], ["--cycles", 1, "--trigger-stall"],
        ["--cycles", 1, "--out", "3,0"], ["--cycles", 1, "--set", "0,6"],
        ["--cycles", 1, "--vcd", "same", "--profile", "same"], ["--cycles", 1, "--hz", 0],
        ["--cycles", 1, "--gpio-base", 8], ["--cycles", 1] + ["--tx", 1] * 5,
    ]:
        run(nop, *args, status=2)
    run(write("nul.pio", b".program bad\nnop\n\0"), "--cycles", 1, status=2)
    run(write("invalid.pio", ".program bad\nbad_opcode\n"), "--cycles", 1, status=2)
    run("missing.pio", "--cycles", 1, status=3)
    run(nop, "--cycles", 1, "--profile", "missing/report.csv", status=3)
    original = write("exists.txt", "preserve\n")
    run(*tx, "--vcd", original, status=3)
    run(*tx, "--profile", original, status=3)
    run(*tx, "--vcd", original, "--history", 0, "--expect-pin", "9,0,1", status=3)
    assert original.read_bytes() == b"preserve\n"
    if Path("/dev/full").exists():
        with open("/dev/full", "wb") as full:
            run("--version", stdout=full, status=3)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        main(Path(temp))
