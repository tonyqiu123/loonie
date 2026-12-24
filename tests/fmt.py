#!/usr/bin/env python3
"""Tests `loonie fmt` on every program in the repository that has no errors.

  fmt.py LOONIE [--seconds 5] [--seed 1]

For each program: formatting twice is the same as formatting once, and the formatted
program has the bytecode of the original. Then, until the time is up, the same for
programs whose line breaks, spaces and comments have been scrambled.
"""
import argparse
import pathlib
import random
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).parent.parent
FOLDERS = ["examples", "tests/golden/programs", "tests/golden/runtime_errors"]
# Strings, chars and comments stay as they are, and so do the values inside f"...".
KEEP = re.compile(r"""`[^`]*`|f?"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|//[^\n]*|\s+""")


def loonie(command, *args, text=""):
    # A listing can have a string with bytes that are no characters.
    result = subprocess.run([command, *args], input=text, capture_output=True, text=True,
                            errors="replace", timeout=300)
    return result.returncode, result.stdout, result.stderr


def format_twice(command, text, name):
    code, once, errors = loonie(command, "fmt", "-", text=text)
    if code != 0:
        sys.exit(f"{name}: fmt failed\n{errors}\n{text}")
    _, twice, _ = loonie(command, "fmt", "-", text=once)
    if twice != once:
        sys.exit(f"{name}: formatting again changes this\n{once}\nto this\n{twice}")
    return once


def bytecode(command, program):
    # Some files are only there to be imported and do not compile alone, which is code 65.
    code, listing, _ = loonie(command, "--dump-bytecode", str(program))
    # In front of an instruction there is the number of its line, which may have moved.
    return code, re.sub(r"^[ \d]{5}(?= *\d+  [A-Z])", "", listing, flags=re.M)


def scramble(text, rng):
    def change(match):
        if match[0].startswith("//"):
            return ""
        if not match[0].isspace():
            return match[0]
        # A comment needs its line break, wherever it moves.
        return rng.choice([" ", " ", "\n", "\n\n\n", "   ", match[0], f" // c{rng.randrange(9)}\n",
                           f"\n\n// c{rng.randrange(9)}\n"])

    return KEEP.sub(change, text)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("loonie")
    parser.add_argument("--seconds", type=float, default=5)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()

    programs = [p for folder in FOLDERS for p in sorted((ROOT / folder).glob("**/*.loonie"))]
    with tempfile.TemporaryDirectory() as folder:
        copies = pathlib.Path(folder)
        for name in FOLDERS:
            shutil.copytree(ROOT / name, copies / name)
        # All of them first, because some import others.
        for program in programs:
            copy = copies / program.relative_to(ROOT)
            copy.write_text(format_twice(args.loonie, program.read_text(), program.name))
        for program in programs:
            copy = copies / program.relative_to(ROOT)
            if bytecode(args.loonie, program) != bytecode(args.loonie, copy):
                sys.exit(f"{program.name}: the formatted program is another one")

    # The standard library does not run on its own.
    library = sorted((ROOT / "std").glob("**/*.loonie"))
    for program in library:
        format_twice(args.loonie, program.read_text(), program.name)
    programs += library

    rng = random.Random(args.seed)
    scrambled = 0
    end = time.monotonic() + args.seconds
    while time.monotonic() < end:
        program = rng.choice(programs)
        format_twice(args.loonie, scramble(program.read_text(), rng), f"{program.name}, scrambled")
        scrambled += 1
    print(f"{len(programs)} programs, {scrambled} scrambled ones")


if __name__ == "__main__":
    main()
