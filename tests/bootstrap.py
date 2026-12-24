#!/usr/bin/env python3
"""Lets the compiler in selfhost/ compile itself.

  bootstrap.py LOONIE

There are three generations. The C++ compiler makes the first one, the first makes the second,
and the second makes the third. All three have to be the same, byte for byte, and what the last
one compiles has to run.
"""
import hashlib
import pathlib
import subprocess
import sys
import tempfile
import time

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

        makers = {
            "the C++ compiler": lambda: output([loonie, "--save-bytecode", COMPILER]),
            "generation 1": lambda: compiled_by(generations[0], COMPILER),
            "generation 2": lambda: compiled_by(generations[1], COMPILER),
        }
        generations = []
        for number, (maker, make) in enumerate(makers.items(), 1):
            start = time.perf_counter()
            generations.append(make())
            seconds = time.perf_counter() - start
            size, digest = len(generations[-1]), hashlib.sha256(generations[-1]).hexdigest()
            print(f"generation {number}, made by {maker} in {seconds:.2f} s: "
                  f"{size} bytes, sha256 {digest[:16]}")
        if len(set(generations)) != 1:
            print("they are not the same")
            return 1
        saved.write_bytes(compiled_by(generations[2], EXAMPLE))
        if output([loonie, "--run-bytecode", saved]) != output([loonie, EXAMPLE]):
            print(f"what generation 3 makes of {EXAMPLE} does not run as it should")
            return 1
    print(f"all the same, and what generation 3 makes of {EXAMPLE} runs")
    return 0


if __name__ == "__main__":
    sys.exit(main())
