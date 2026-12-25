#!/usr/bin/env python3
"""Looks into compiled programs for x86-64: no short loop may cross into a second cache line. The
compiler has to know the exact length of each instruction for that, and the assembler has the last
word on it.

  x64_places.py LOONIE FILE...    only on Linux
"""
import concurrent.futures
import platform
import re
import shutil
import sys
import tempfile

import programs

LINE = 64
JUMP = re.compile(r"j\w+ +([0-9a-f]+) ")


def inner_loops(program):
    """(start, end) of the loops in the compiled part of the program that have none inside."""
    symbols = programs.run(["nm", program], timeout=60, text=True, check=True).stdout
    place = {name: int(at, 16) for at, name in re.findall(r"^(\w+) \w (\w+)$", symbols, re.M)}
    first, end = place["loonie_text"], place["loonie_text_end"]
    listing = programs.run(["objdump", "-d", "--no-show-raw-insn", f"--start-address={first}",
                            f"--stop-address={end}", program], timeout=60, text=True, check=True)
    code = [(int(at, 16), text)
            for at, text in re.findall(r"^ *([0-9a-f]+):\t(.*)$", listing.stdout, re.M)]
    behind = dict(zip([at for at, _ in code], [at for at, _ in code[1:]] + [end]))
    ends = {}
    for at, text in code:
        if (jump := JUMP.match(text)) and first <= int(jump[1], 16) <= at:
            ends[int(jump[1], 16)] = behind[at]
    return [(start, stop) for start, stop in ends.items()
            if not any(start < other <= ends[other] <= stop for other in ends)]


def check(loonie, file, program):
    programs.run([loonie, "build", file, "-o", program], timeout=120, text=True, check=True)
    loops = [(start % LINE, stop - start) for start, stop in inner_loops(program)]
    short = [(start, length) for start, length in loops if length <= LINE]
    return len(short), [place for place in short if sum(place) > LINE]


if sys.platform != "linux" or platform.machine() != "x86_64" or not shutil.which("objdump"):
    print("nothing to do here")
    sys.exit()
loonie, *files = sys.argv[1:]
total, failed = 0, False
with tempfile.TemporaryDirectory() as folder, concurrent.futures.ThreadPoolExecutor(2) as pool:
    checks = [pool.submit(check, loonie, file, f"{folder}/{i}") for i, file in enumerate(files)]
    for file, result in zip(files, checks):
        count, wrong = result.result()
        total += count
        for start, length in wrong:
            print(f"{file}: a loop of {length} bytes starts at byte {start} of its line")
            failed = True
print(f"{total} short loops in {len(files)} programs")
sys.exit(failed or total == 0)
