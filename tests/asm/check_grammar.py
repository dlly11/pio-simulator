# SPDX-License-Identifier: MIT
"""Compare acceptance and encodings of generated programs with SDK pioasm."""

from itertools import chain, permutations, product
from pathlib import Path
import random
import subprocess
import sys
import tempfile


def instructions(version):
    forms = [
        "nop", "jmp 0", "jmp pin 0", "jmp !x 0", "jmp ! x 0", "jmp ! y 0",
        "jmp ! osre 0", "jmp x -- 0", "jmp y -- 0", "jmp x != y 0", "jmp pin 0 + 1",
        "jmp pin (0 + 1)", "jmp x-- 0", "jmp x!=y 0", "wait 0 pin 2", "wait 1 gpio 0",
        "wait irq 2", "wait irq 2 rel", "wait 0 irq 2 rel", "wait 1 irq 2", "wait pin 1",
        "in x 1", "out pins 1", "set x 0", "mov x :: y", "mov y ! x", "mov isr x",
        "push iffull block", "pull ifempty noblock", "irq wait 3 rel", "irq 1", "irq clear 1",
    ]
    if version == "1":
        forms.extend([
            "wait irq prev 2", "wait 1 irq next 0", "wait 0 irq prev 1", "irq next wait 0",
            "wait 1 jmppin + 2", "wait jmppin", "mov rxfifo [1] isr", "mov osr rxfifo [y]",
            "mov pindirs x",
        ])
    # Try every comma position, including before and after each instruction.
    for form, suffix in product(forms, ("", " side 1 [2]", " [2] side 1")):
        header = ".side_set 1 opt\n"
        if "rxfifo" in form:
            header += ".fifo putget\n"
        words = (form + suffix).split()
        yield header + form + suffix + "\nnop"
        for i, comma in product(range(len(words) + 1), (", ", ",")):
            yield header + " ".join(words[:i]) + comma + " ".join(words[i:]) + "\nnop"


def fifo_modes(version):
    joins = ["txrx", "tx", "rx"]
    if version == "1":
        joins.extend(["txput", "txget", "putget"])
    shifts = [".in 32 manual", ".in 32 right auto 1", ".out 4 left auto 1"]
    ops = ["nop", "in x, 2", "push", "push iffull noblock", "pull", "pull noblock", ".word 0x8020"]
    for join, shift, op in product(joins, shifts, ops):
        for first, second in permutations((".fifo " + join, shift)):
            yield f"{first}\n{second}\n{op}"


def expressions():
    contexts = ["jmp {}\nnop\nnop", "nop [{}]", "set x, ({})", ".define VAL {}\nset x, VAL"]
    signs = ["1- -1", "1--1", "--1", "- -1", "----1", "- - - - 1", "-(1--1)", "1 -- 1",
             "1-- 1", "1 - - 1"]
    for context, sign in product(contexts, signs):
        yield context.format(sign)
    for prefix, digits in (("", "11"), ("0x", "1f"), ("0b", "11111")):
        for zeros in (0, 1, 16, 29, 30, 31, 32, 33, 34, 35, 40, 64, 100, 209):
            literal = prefix + "0" * zeros + digits
            yield f".define TESTVAL {literal}\nset x, TESTVAL"
            yield f".define TESTVAL {literal}t\nnop"
            yield f".word ({literal} + 1)"

    prefixes = ["1 + ", "- ", "3 * ", "1 - ", "0 | ", "4 ^ ", "2 & ", "", "::", "(9) + ",
                "1 + -", "(1<<27) + ", "31 - ::0 + "]
    operands = ["0", "2", "-3", "5", "-1", "1 << 28", "1 << 30", "(1 << 29)", "4 - 1 << 27",
                "::1 + 2", "2 + 3 * 4", "- 2 ^ 3", "(1 + 3) << 24", "-1 >> 28", "1 - -1",
                "0 + (1 << 30)", "(1 << 29) + 2"]
    for prefix, operand in product(prefixes, operands):
        yield f".define V {prefix}::{operand}\nset x, (V & 31)"
        yield f"set x, (({prefix}::{operand}) & 31)"

    # Unused definitions still have to parse. Some values cannot be evaluated.
    starts = ["0", "1", "1+", "", "foo", "undef", "::", "(", "1 - -", "1- -1", "1--1",
              "1 + -", "1 * ::", "x", "set", "0x1a", "(0+1)", "n + "]
    ends = ["", "0", "1", "1/0", "1 << 32", "-1", "+ 1", "++", "--1", " - -1", "::2",
            "::0 + (1<<30)", "a", "(- 1)", "undef", "/0", "*2", ",", ", 1", "1)"]
    for start, end in product(starts, ends):
        yield f".define ARG ({start} {end})\nnop"


def nested_expressions():
    rng = random.Random(588)

    def expression(depth):
        if depth == 0 or rng.randrange(4) == 0:
            return rng.choice(["0", "1", "2", "-1", "8", "15", "0xabcd", "(1<<30)",
                               "(1<<28)", "one", "zero"])
        if rng.randrange(5) == 0:
            return "(" + expression(depth - 1) + ")"
        left = rng.choice(["", "- ", "::", ":: - "]) + expression(depth - 1)
        op = rng.choice(["+", "-", "*", "|", "&", "^"])
        right = rng.choice(["", "::", "- "]) + expression(depth - 1)
        return f"{left} {op} {right}"

    for _ in range(650):
        yield f".define TESTVAL ({expression(3)})\n.word (TESTVAL & 65535)"


def assemble(command, source=None):
    result = subprocess.run(command, input=source, text=True, capture_output=True, timeout=10)
    if result.returncode == 1 and result.stderr and (source is not None or ".pio:" in result.stderr):
        return None
    result.check_returncode()
    return [int(word, 16) for word in result.stdout.split()]


def main(probe, pioasm, version):
    cases = dict.fromkeys(chain(instructions(version), fifo_modes(version),
                                expressions(), nested_expressions()))
    accepted = 0
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "input.pio"
        for body in cases:
            source = ".program demo\n" + body + "\n"
            path.write_text(source, encoding="ascii")
            expected = assemble([pioasm, "-o", "hex", "-v", version, path])
            actual = assemble([probe], source)
            if actual != expected:
                raise SystemExit(f"{source}pioasm returned {expected}, simulator returned {actual}")
            accepted += actual is not None
    print(f"PIO v{version} matched {accepted} accepted and {len(cases) - accepted} rejected sources")


if __name__ == "__main__":
    main(*sys.argv[1:])
