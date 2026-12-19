# SPDX-License-Identifier: MIT
"""Compare public definitions with the C headers emitted by the SDK."""

import csv
from pathlib import Path
import re
import subprocess
import sys
import tempfile


CLI, ASSEMBLER, VERSION = sys.argv[1:]
FIXTURES = Path(__file__).resolve().parents[1] / "pio"


def compare(source, program, names):
    header = subprocess.check_output(
        [ASSEMBLER, "-o", "c-sdk", "-v", VERSION, source], text=True
    )
    macros = dict(re.findall(r"^#define (\w+) (-?\d+)$", header, re.MULTILINE))
    listing = subprocess.check_output(
        [CLI, source, "--program", program, "--list-constants"], text=True
    )
    records = list(csv.DictReader(listing.splitlines()))
    assert [r["name"] for r in records] == names, records
    for record in records:
        name = record["name"]
        if record["scope"] == "program":
            name = f"{program}_{name}"
        assert int(record["value"], 16) == int(macros[name]) & 0xFFFFFFFF, record


if __name__ == "__main__":
    compare(FIXTURES / "ws2812.pio", "ws2812", ["T1", "T2", "T3"])
    compare(FIXTURES / "symbols.pio", "symbol_names", ["WIDTH", "CONSTANT"])
    for selected in ("first_program", "second_program"):
        compare(FIXTURES / "scope.pio", selected, ["LOCAL"])
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp) / "signed.pio"
        path.write_text(".program export_signed\n.define *NEG (-6)\nnop\n")
        compare(path, "export_signed", ["NEG"])
