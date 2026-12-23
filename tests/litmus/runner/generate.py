#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The litmus runner's code (LLD-01.3 §8.2), made from the .litmus files that check-litmus gives to
# herd7, so that what is proven is what runs. For each test and each of its two harts, a function
# that does the hart's column over an array of instances, and a table of the tests.
#
#   generate.py [--no-fences] <out.S> <x.litmus>...
# --no-fences leaves every fence out: the runner's control, in which a forbidden outcome is seen.
import re
import sys
from pathlib import Path

LINE = 64  # an instance is two locations, each in a cache line of its own
RESULTS = 16  # x8 and x9 of one hart


def parse(path):
    text = re.sub(r"\(\*.*?\*\)", "", path.read_text(), flags=re.S)
    init, rest = re.search(r"\{(.*?)\}(.*)", text, re.S).groups()
    code, cond = re.search(r"(.*?)exists\s*\((.*)\)", rest, re.S).groups()
    places, regs = [], ({}, {})
    for hart, reg, value in re.findall(r"([01]):x(\d+)=(\w+);", init):
        if not value.isdigit() and value not in places:
            places.append(value)
        regs[int(hart)][int(reg)] = value
    columns = ([], [])
    for row in code.strip().splitlines()[1:]:
        cells = row.rstrip().rstrip(";").split("|")
        assert len(cells) == 2, f"{path}: not two harts"
        for column, cell in zip(columns, cells):
            if cell.strip():
                column.append(cell.strip())
    want = []
    for term in cond.split("/\\"):
        hart, reg, value = re.fullmatch(r"\s*([01]):x([89])=(\d+)\s*", term).groups()
        want.append((int(hart), int(reg) - 8, int(value)))
    assert len(places) <= 2 and len(want) == 2, path
    return places, regs, columns, want


def main():
    args = sys.argv[1:]
    fences = args[0] != "--no-fences"
    out, *files = args if fences else args[1:]
    files = sorted(Path(f) for f in files)
    verdicts = dict(line.split() for line in (files[0].parent / "EXPECTED").read_text().splitlines()
                    if line.strip() and not line.startswith("#"))
    s = ["# Made by tests/litmus/runner/generate.py.", '.section .rodata.litmus, "a"', ".balign 8",
         ".globl litmus_tests, litmus_count", "litmus_tests:"]
    code = [".text"]
    for n, f in enumerate(files):
        places, regs, columns, want = parse(f)
        s += [f"\t.quad 9f, hart0_{n}, hart1_{n}, {int(verdicts[f.stem] == 'Never')}"]
        s += [f"\t.quad {hart}, {reg}, {value}" for hart, reg, value in want]
        s += [f'\t.pushsection .rodata.litmus.names, "a"', f'9:\t.asciz "{f.stem}"', "\t.popsection"]
        for hart in (0, 1):
            # a0: the instances; a1: how many; a2: the results; a3: turns to wait first
            code += [".balign 64", f"hart{hart}_{n}:", "\taddi sp, sp, -16", "\tsd s0, 0(sp)", "\tsd s1, 8(sp)",
                     "1:\tbeqz a3, 2f", "\taddi a3, a3, -1", "\tj 1b", "2:"]
            for reg, value in regs[hart].items():
                code.append(f"\tli x{reg}, {value}" if value.isdigit()
                            else f"\taddi x{reg}, a0, {places.index(value) * LINE}")
            code += ["\tli s0, 0", "\tli s1, 0"]
            code += [f"\t{i}" for i in columns[hart] if fences or not i.startswith("fence")]
            code += ["\tsd s0, 0(a2)", "\tsd s1, 8(a2)", f"\taddi a0, a0, {2 * LINE}",
                     f"\taddi a2, a2, {RESULTS}", "\taddi a1, a1, -1", "\tbnez a1, 2b",
                     "\tld s0, 0(sp)", "\tld s1, 8(sp)", "\taddi sp, sp, 16", "\tret"]
    s += ["litmus_count:", f"\t.quad {len(files)}"]
    Path(out).write_text("\n".join(s + code) + "\n")


main()
