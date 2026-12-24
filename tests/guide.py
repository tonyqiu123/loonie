#!/usr/bin/env python3
"""Runs the examples in the language guide, so that the guide cannot be wrong.

  guide.py LOONIE FILE.md [flags...]

A block that starts with ```loonie is a program. If a ```output block comes right
after it, the program must print exactly that, errors included. Without one it only
has to run without an error.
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
    failures = count = 0
    with tempfile.TemporaryDirectory() as folder:
        program = pathlib.Path(folder) / "example.loonie"
        for match in EXAMPLE.finditer(text):
            count += 1
            program.write_text(match[1])
            result = subprocess.run([loonie, *flags, str(program)], capture_output=True, timeout=60)
            actual = (result.stdout + result.stderr).decode()
            passed = result.returncode == 0 if match[2] is None else actual == match[2]
            if not passed:
                failures += 1
                line = text[: match.start()].count("\n") + 1
                print(f"{guide}:{line}: expected\n{match[2] or 'no error'}\nbut got\n{actual}")
    print(f"{count} examples, {failures} wrong")
    return 1 if failures or count == 0 else 0


if __name__ == "__main__":
    sys.exit(main())
