# SPDX-License-Identifier: MIT
"""Run reproducible debugger sessions over stdin."""

from pathlib import Path
import re
import tempfile

from cli_support import FIXTURES, TARGET, Runner


def clocks(result):
    return [int(t) for t in re.findall(r"clock=(\d+) SM", result.stdout)]


def test_uart(r):
    tx = (FIXTURES / "uart_tx.pio", "--out", "0,1", "--side", 0, "--drive", 0,
          "--tx", "0x41", "--cycles", 100, "--expect-uart", "0,8,0x41", "--expect-pin", "17,0,1")
    r.run(*tx, "--profile", "batch.csv", "--vcd", "batch.vcd")
    result = r.run(*tx, "--debug", "--profile", "session.csv", "--vcd", "session.vcd",
                   commands="""help
list
disasm
fifo
break bitloop
break commit line 11
continue
tick
continue
regs
pins 0
delete 1
breakpoints
delete all
break stall
continue
protocols
step
continue
protocols
fifo
quit
""")
    text = result.stdout
    assert clocks(result) == [0, 9, 10, 17, 81, 82, 100], text
    assert "step [N]" in text and "pull       side 1 [7]" in text
    assert "-> PC 28  0x9FA0" in text and "jmp x-- 30 [6]" in text
    assert "TX 1/4  0x00000041" in text
    assert "breakpoint 1  at PC 30" in text and "uart_tx.pio:11  bitloop" in text
    assert "breakpoint 2  commit PC 30" in text and "breakpoint 3  SM0 stall" in text
    assert "X=0x00000007" in text and "OSR=0x00000020" in text and "out_count=1" in text
    assert "OUT base=0 width=1 shift=right autopull=0 threshold=32  side base=0" in text
    assert "last    instruction delay" in text
    assert "GPIO 0 level=1 output=1" in text
    assert "TX FIFO empty" in text and "elapsed=100 stop=limit pc=28" in text
    assert "UART incomplete frame at clock 81" in text
    assert "GPIO 0  UART 0x41\nCaptured protocols match." in text
    for ext in ("csv", "vcd"):
        assert (r.directory / f"batch.{ext}").read_bytes() == (r.directory / f"session.{ext}").read_bytes()
    # A command-line breakpoint pauses without terminating the test. Editing
    # it at that prompt must not lose the history trigger or repeat a sample.
    result = r.run(*tx, "--debug", "--break-line", 11, "--history", 2, "--vcd", "pause.vcd",
                   "--hz", 1000000000, commands="bl\nc\ndelete 1\nb\ns\nc\nq\n")
    assert clocks(result) == [0, 9, 17, 100]
    assert "No breakpoints." in result.stdout
    trace = (r.directory / "pause.vcd").read_text()
    assert [int(s[1:]) for s in trace.splitlines() if s.startswith("#")] == list(range(7000, 100001, 1000))
    # Quitting cannot silently skip pending pin or protocol checks.
    early = r.run(*tx, "--debug", commands="s\nq\n", status=1)
    assert "stopped before GPIO assertion" in early.stderr
    early = r.run(*tx, "--debug", commands="s 3\nq\n", status=1)
    assert "incomplete frame at clock 17" in early.stderr


def test_steps(r):
    delay = r.write("delay.pio", ".program divider\n.clock_div 2.5\nset x, 3 [1]\nloop: jmp loop\n")
    result = r.run(delay, "--debug", "--cycles", 20,
                   commands="tick 2\nstep\ns\nb pc 31\nc\nc\nd 30 2\nq\n")
    assert clocks(result) == [0, 2, 3, 8, 10, 13], result.stdout
    assert "last    waiting for clock divider" in result.stdout
    assert "clock=3 SM0 pc=31 enabled=1 delay=1" in result.stdout
    assert "-> PC 31" in result.stdout
    # An injected word at a parked PC cannot trip a fetched breakpoint.
    source = r.write("inject.pio", ".program inject\npull\nout exec, 16\nnop\n")
    result = r.run(source, "--debug", "--cycles", 7, "--tx", "0xe023",
                   commands="b execute 4\ns 2\nd\nc\nregisters\nquit\n")
    assert clocks(result) == [0, 2, 4]
    assert "set x, 3" in result.stdout and "[EXEC]" in result.stdout
    assert "X=0x00000003" in result.stdout and "elapsed=4 stop=quit" in result.stdout
    assert "-> PC 31" not in result.stdout


def test_fifo(r):
    echo = r.write("echo.pio", ".program echo\npull\nmov isr, osr\npush\n")
    result = r.run(echo, "--debug", "--sm", 3, "--expect-rx", 42,
                   commands="step 12\ntx 42\nb rx\ns 10\nfifo\nfifo\nq\n")
    assert clocks(result) == [0, 1, 4]
    assert "SM3 PC 29 (pull block) TX FIFO empty" in result.stdout
    assert result.stdout.count("RX 1/4  0x0000002A") == 2
    result = r.run(echo, "--debug", "--cycles", 12,
                   commands="rx\ntx 1\ntx 2\ntx 3\ntx 4\ntx 5\nf\nr\nb tx\nc\nf\nrx\nf\nq")
    assert clocks(result) == [0, 10]
    assert "RX FIFO empty" in result.stderr and "TX FIFO full" in result.stderr
    assert "FDEBUG=0x00" in result.stdout
    assert "TX 4/4  0x00000001  0x00000002  0x00000003  0x00000004" in result.stdout
    assert "RX -> 0x00000001" in result.stdout
    assert "RX 2/4  0x00000002  0x00000003" in result.stdout
    retry = r.run(echo, "--debug", "--cycles", 10,
                  commands="b execute pc 29\nc\nc\nb commit 2\ndelete 1\ntx 1\nc\nq\n")
    assert clocks(retry) == [0, 1, 2, 3]
    joined = r.write("joined.pio", ".program joined\n.fifo tx\npull\n")
    result = r.run(joined, "--debug", *(["--tx", "0xBEEF"] * 8), commands="f\nq\n")
    assert "TX 8/8" in result.stdout and result.stdout.count("0x0000BEEF") == 8
    assert "RX 0/0" in result.stdout


def test_host_and_pins(r):
    source = r.write("wait.pio", ".program test\nwait 1 irq 2\nwait 1 gpio 4\nset x, 5\n")
    run = r.run(source, "--debug", "--cycles", 30, "--pull-up", 4, commands="""enable 0
step
enable 1
s
irq 2 1
r
pin 4 0
pins 4
step
tick 3
pin 4 z
p 4
tick 3
step
step
r
q
""")
    assert clocks(run) == [0, 1, 2, 3, 6, 9, 10, 11]
    assert "last    disabled" in run.stdout and "waiting for IRQ flag" in run.stdout
    assert "IRQ=0x04" in run.stdout and "IRQ=0x00" in run.stdout
    assert "GPIO 4 level=0 output=0 input=1" in run.stdout
    assert "GPIO 4 level=1 output=0 input=0" in run.stdout
    assert "X=0x00000005" in run.stdout

    echo = r.write("script.pio", ".program echo\npull\nmov isr, osr\npush\n")
    actions = r.write("actions.csv", "cycle,action,index,value\n0,tx,0,42\n1,irq,3,1\n3,rx,0,42\n")
    inputs = r.write("edges.csv", "cycle,pin,drive\n2,4,1\n")
    run = r.run(echo, "--debug", "--cycles", 5, "--actions", actions, "--stimulus", inputs,
                commands="break irq 3 1\nb pin 4 1\nc\nregs\nc\nf\nc\nf\nq\n")
    assert clocks(run) == [0, 2, 3, 5]
    assert "IRQ=0x08" in run.stdout and "RX 1/4  0x0000002A" in run.stdout
    assert "RX 0/4" in run.stdout
    # Early EOF in a scripted session still enforces the replay interval.
    replay = r.write("input.csv", "cycle,gpio0\n0,0\n10,0\n")
    run = r.run(echo, "--debug", "--cycles", 10, "--replay", replay, "--compare", 0,
                commands="tick 2\n", status=1)
    assert "comparison ended at clock 2 before clock 10" in run.stderr
    if TARGET == "RP2350":
        indexed = r.run(FIXTURES / "v1_indexed.pio", "--debug", commands="fifo\nq\n")
        assert "RX indexed" in indexed.stdout
        high = r.write("upper.pio", ".program upper\nwait 1 gpio 40\n")
        result = r.run(high, "--debug", "--gpio-base", 16, commands="d\ns\npin 40 1\np 40\nq\n")
        assert "wait 1 gpio 40" in result.stdout and "GPIO 40 level=1" in result.stdout


def test_input_and_limits(r):
    program = r.write("named.pio", ".program ignored\r\nnop\r\n.program actual\r\n"
                      "entry:\r\nset x, 1\r\njmp entry\r\n")
    args = (program, "--debug", "--program", "actual")
    run = r.run(*args, "--cycles", 0, commands="list 5\nregs\nstep\ntx 7\nfifo\nq\n")
    assert clocks(run) == [0] and "named.pio:5" in run.stdout
    assert "Run finished" in run.stderr and "TX 0/4" in run.stdout
    run = r.run(*args, "--cycles", 4, "--execute-line", 5,
                commands="c\nc\nc\nw\nq\n")
    assert clocks(run) == [0, 1, 3, 4, 4]
    assert "elapsed=4 stop=limit" in run.stdout
    run = r.run(*args, "--cycles", 12, "--expect-pin", "1,3,1",
                commands="continue\nregs\nq\n", status=1)
    assert "X=0x00000001" in run.stdout and "stop=failure" in run.stdout
    # Reject complete bad lines and recover without a partial action or tick.
    commands = [
        "junk", "step -1", "tick 0", "tick 18446744073709551616", "s 2 3", "b pc 32",
        "b execute line 4", "b commit label missing", "break pin 48 1", "break irq 8 0",
        "b pin 1 1 extra", "b commit pc 32", "delete 100", "list 4294967295", "list 0",
        "d 30 3", "d 31 0", "pins 48", "enable 2", "tx -1", "pin 7 foo", "irq 2 2",
        "step" + " " * 252, "step\x00hello", "\t# comment", "", "bl", "b label entry",
        "b line 6", "delete 1", "bl", "\t  tick 1    # advance once", "q",
    ]
    run = r.run(*args, commands="\r\n".join(commands))
    assert clocks(run) == [0, 1], run.stdout
    assert "No breakpoints." in run.stdout and "elapsed=1 stop=quit" in run.stdout
    assert run.stderr.count("overlong command") == 2
    assert "Invalid breakpoint" in run.stderr and "Unknown breakpoint ID" in run.stderr
    assert "elapsed=0 stop=quit" in r.run(*args).stdout
    r.run(*args, "--list-constants", status=2)
    r.run(*args, "--debug", status=2)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        runner = Runner(Path(temp))
        test_uart(runner)
        test_steps(runner)
        test_fifo(runner)
        test_host_and_pins(runner)
        test_input_and_limits(runner)
