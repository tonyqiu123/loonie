#!/usr/bin/env python3
"""Lets the compiler in selfhost/ compile itself.

  bootstrap.py LOONIE

There are three generations. The C++ compiler makes the first one, the first makes the second,
and the second makes the third. All three have to be the same, byte for byte, and what the last
one compiles has to run.
"""
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).parent.parent
COMPILER = "selfhost/main.loonie"
EXAMPLE = "examples/lisp.loonie"


def output(command):
    return subprocess.run(command, check=True, capture_output=True, timeout=250, cwd=ROOT).stdout


def main():
    loonie = pathlib.Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as folder:
        saved = pathlib.Path(folder) / "saved"

        def compiled_by(compiler, program):
            saved.write_bytes(compiler)
            return output([loonie, "--run-bytecode", saved, "save-bytecode", program])

        first = output([loonie, "--save-bytecode", COMPILER])
        second = compiled_by(first, COMPILER)
        third = compiled_by(second, COMPILER)
        if not first == second == third:
            print("the generations differ:", len(first), len(second), len(third), "bytes")
            return 1
        saved.write_bytes(compiled_by(third, EXAMPLE))
        if output([loonie, "--run-bytecode", saved]) != output([loonie, EXAMPLE]):
            print(f"{EXAMPLE} does not run as it should")
            return 1
    print(f"three generations with the same {len(first)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
