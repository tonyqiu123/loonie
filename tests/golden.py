#!/usr/bin/env python3
"""Golden tests: run a program and compare everything it prints with a saved file.

  golden.py LOONIE FILE [flags...]    check one program
  golden.py LOONIE --update           rewrite every expected file (read the diff!)

The expected file sits next to the program and ends in .out. It holds stdout, then
stderr, then the exit code if that is not 0. A file ending in .in is the input of the
program, and one ending in .args has its arguments. Each program runs in an empty folder.

With --native the program is compiled to machine code first. Programs in
tests/native/unsupported.txt need something that the native back end cannot do yet.
They must be refused with a clear message, and the list must not name programs that
work.

With --saved the program is compiled to a file with bytecode, and then that file runs.
"""
import difflib
import pathlib
import re
import sys
import tempfile

import programs


def run(loonie, program, flags):
    program = program.resolve()
    given, words = program.with_suffix(".in"), program.with_suffix(".args")
    text = given.read_bytes() if given.exists() else b""
    arguments = words.read_text().split() if words.exists() else []
    loonie = pathlib.Path(loonie).resolve()
    with tempfile.TemporaryDirectory() as folder, tempfile.NamedTemporaryFile() as saved:
        if "--saved" in flags:
            command = [loonie, "--save-bytecode", program]
            saved.write(programs.run(command, timeout=300, check=True).stdout)
            saved.flush()
            flags, program = ["--run-bytecode"], saved.name
        command = [loonie, *flags, program, *arguments]
        result = programs.run(command, timeout=300, input=text, cwd=folder)
    output = (result.stdout + result.stderr).decode("utf-8", "replace")
    if result.returncode != 0:
        output += f"exit code {result.returncode}\n"
    return output


def check_unsupported(output):
    refused = "not supported by the native backend yet" in output and "exit code 65" in output
    if not refused:
        print("this program is in tests/native/unsupported.txt, but it was not refused:")
        print(output)
    return 0 if refused else 1


def main():
    loonie, target, *flags = sys.argv[1:]
    if target == "--update":
        root = pathlib.Path(__file__).parent.parent
        for program in [*root.glob("tests/golden/*/*.loonie"), *root.glob("examples/*.loonie")]:
            program.with_suffix(".out").write_text(run(loonie, program, []))
        return 0
    program = pathlib.Path(target)
    expected = program.with_suffix(".out").read_text()
    if program.parent.name != "compile_errors" and expected.endswith("exit code 65\n"):
        print("this program does not compile, so it tests nothing")
        return 1
    actual = run(loonie, program, flags)
    if "--native" in flags:
        listed = (pathlib.Path(__file__).parent / "native/unsupported.txt").read_text().split()
        if program.stem in listed:
            return check_unsupported(actual)
        # AddressSanitizer prints this when a signal handler ends the program, which is
        # how a compiled program reports a stack overflow.
        actual = re.sub(r"==\d+==WARNING: ASan is ignoring requested __asan_handle_no_return"
                        r".*?sanitizers/issues/189\n", "", actual, flags=re.DOTALL)
        # How deep a recursion can go is the one thing that may differ.
        expected, actual = (re.sub(r"\d+ more calls", "N more calls", text)
                            for text in (expected, actual))
    if actual == expected:
        return 0
    diff = difflib.unified_diff(expected.splitlines(True), actual.splitlines(True), "expected", "actual")
    sys.stdout.writelines(diff)
    return 1


if __name__ == "__main__":
    sys.exit(main())
