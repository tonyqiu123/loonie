#!/usr/bin/env python3
"""Tests `loonie test`: which functions it runs, and what it reports.

  test_command.py LOONIE
"""
import pathlib
import re
import subprocess
import sys
import tempfile

FILES = {
    "stack_test.loonie": """\
let items = [1, 2];

fn check(ok: bool) { if !ok { print([0][1]); } }

fn testPush() {
  push(items, 3);
  check(len(items) == 3);
}

fn testStartsFresh() { check(len(items) == 2); }

fn testPops() {
  print("popped", pop(items));
  check(len(items) == 2);
}

fn testNumber(n: int) { check(false); }
""",
    "type_test.loonie": "fn testNothing() { let x: int = true; }\n",
    # Not a test file, so it only runs when it is named.
    "other.loonie": "fn testOther() {}\n",
}

FOLDER = """\
DIR/stack_test.loonie
  ok      testPush (T ms)
  ok      testStartsFresh (T ms)
  FAILED  testPops (T ms)
    popped 2
    runtime error: index 1 is out of range for an array of length 1
"""

TYPE_ERROR = """\
DIR/type_test.loonie
    error[E301]: the value of 'x' must be int, but this is bool
"""


def run(command, folder, *args):
    result = subprocess.run([command, "test", *args], capture_output=True, text=True, timeout=60)
    text = result.stdout.replace(str(folder), "DIR")
    return result.returncode, re.sub(r"\d+\.\d ms", "T ms", text)


def expect(condition, output):
    if not condition:
        sys.exit(f"unexpected output:\n{output}")


def main():
    loonie = sys.argv[1]
    with tempfile.TemporaryDirectory() as folder:
        for name, text in FILES.items():
            (pathlib.Path(folder) / name).write_text(text)

        code, output = run(loonie, folder, folder)
        expect(code == 1 and output.startswith(FOLDER) and TYPE_ERROR in output, output)
        expect(output.endswith("2 passed, 2 failed\n") and "other" not in output, output)
        # The trace leads from the failed check to the test.
        expect("at check (" in output and "at testPops (" in output, output)

        code, output = run(loonie, folder, "--filter", "Push", f"{folder}/stack_test.loonie")
        expect(code == 0 and output.endswith("1 passed, 0 failed\n"), output)
        code, output = run(loonie, folder, f"{folder}/other.loonie")
        expect(code == 0 and "testOther" in output, output)
    print("ok")


if __name__ == "__main__":
    main()
