#!/usr/bin/env python3
"""Golden tests: run a program and compare everything it prints with a saved file.

  golden.py LOONIE FILE [flags...]    check one program
  golden.py LOONIE --update           rewrite every expected file (read the diff!)

The expected file sits next to the program and ends in .out. It holds stdout, then
stderr, then the exit code if that is not 0.
"""
import difflib
import pathlib
import subprocess
import sys


def run(loonie, program, flags):
    result = subprocess.run([loonie, *flags, str(program)], capture_output=True, timeout=300)
    output = (result.stdout + result.stderr).decode("utf-8", "replace")
    if result.returncode != 0:
        output += f"exit code {result.returncode}\n"
    return output


def main():
    loonie, target, *flags = sys.argv[1:]
    if target == "--update":
        root = pathlib.Path(__file__).parent.parent
        for program in [*root.glob("tests/golden/*/*.loonie"), *root.glob("examples/*.loonie")]:
            program.with_suffix(".out").write_text(run(loonie, program, []))
        return 0
    program = pathlib.Path(target)
    expected = program.with_suffix(".out").read_text()
    actual = run(loonie, program, flags)
    if actual == expected:
        return 0
    diff = difflib.unified_diff(expected.splitlines(True), actual.splitlines(True), "expected", "actual")
    sys.stdout.writelines(diff)
    return 1


if __name__ == "__main__":
    sys.exit(main())
