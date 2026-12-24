#!/usr/bin/env python3
"""Runs the examples in the language guide, so that the guide cannot be wrong.

  guide.py LOONIE FILE.md [flags...]

A block that starts with ```loonie is a program. If a ```output block comes right
after it, the program must print exactly that, errors included. Without one it only
has to run without an error.

With --native, the examples of a guide in tests/native/unsupported.txt may be refused, and at
least one of them has to be.
"""
import pathlib
import re
import subprocess
import sys
import tempfile

EXAMPLE = re.compile(r"^```loonie\n(.*?)^```\n(?:\n?^```output\n(.*?)^```$)?", re.S | re.M)


def main():
    loonie, guide, *flags = sys.argv[1:]
    text = pathlib.Path(guide).read_text()
    listed = (pathlib.Path(__file__).parent / "native/unsupported.txt").read_text().split()
    may_refuse = "--native" in flags and pathlib.Path(guide).stem in listed
    failures = count = refused = 0
    with tempfile.TemporaryDirectory() as folder:
        program = pathlib.Path(folder) / "example.loonie"
        for match in EXAMPLE.finditer(text):
            count += 1
            program.write_text(match[1])
            result = subprocess.run([pathlib.Path(loonie).resolve(), *flags, program],
                                    capture_output=True, timeout=60, cwd=folder)
            actual = (result.stdout + result.stderr).decode()
            passed = result.returncode == 0 if match[2] is None else actual == match[2]
            if may_refuse and "not supported by the native backend yet" in actual:
                refused += 1
                passed = True
            if not passed:
                failures += 1
                line = text[: match.start()].count("\n") + 1
                print(f"{guide}:{line}: expected\n{match[2] or 'no error'}\nbut got\n{actual}")
    if may_refuse and refused == 0:
        failures += 1
        print("this guide is in tests/native/unsupported.txt, but no example was refused")
    print(f"{count} examples, {failures} wrong")
    return 1 if failures or count == 0 else 0


if __name__ == "__main__":
    sys.exit(main())
