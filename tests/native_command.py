#!/usr/bin/env python3
"""Tests how compiled programs and `loonie --native` go together: whoever stops one of them stops
both, and nothing stays behind. Both also read the limit of the heap in the same way. And on
Linux, a compiled program is a small file that needs no shared C++ library.

  native_command.py LOONIE
"""
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time

import programs

ENDLESS = 'import std.io { writeFile };\nwriteFile("started", "");\nwhile true {}\n'


def test(loonie, stop, sign):
    """Sends a signal as soon as there is a file with this name. Returns what is wrong, or None."""
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        temporary = folder / "temporary"
        (folder / "endless.loonie").write_text(ENDLESS)
        temporary.mkdir()
        process = programs.start(
            [loonie, "--native", "endless.loonie"], timeout=60, cwd=folder,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            env={**os.environ, "TMPDIR": str(temporary)})
        try:
            deadline = time.monotonic() + 60
            while not any(folder.glob(sign)):
                if process.poll() is not None:
                    return "the program did not start: " + process.stdout.read().decode()
                if time.monotonic() > deadline:
                    return "the program did not start in time"
                time.sleep(0.001)
            process.send_signal(stop)
            # Everything that it has started holds the other end of this pipe, too, so it only
            # closes when all of them are gone.
            process.communicate(timeout=30)
        except subprocess.TimeoutExpired:
            return "a program still runs"
        finally:
            programs.stop(process)
        if process.returncode != -stop:
            return f"the exit code is {process.returncode}"
        deadline = time.monotonic() + 30
        while left := os.listdir(temporary):
            if time.monotonic() > deadline:
                return f"these files are still there: {left}"
            time.sleep(0.01)
    return None


def test_limit(loonie):
    """Returns what is wrong, or None."""
    with tempfile.TemporaryDirectory() as folder:
        program = str(pathlib.Path(folder) / "one")
        source = program + ".loonie"
        pathlib.Path(source).write_text("print(1);\n")
        programs.run([loonie, "build", source, "-o", program], timeout=60, check=True)
        for limit, code in ("16", 0), ("many", 64), ("0", 64):
            for command, more in (([program], {"LOONIE_MAX_HEAP": limit}),
                                  ([loonie, "--max-heap", limit, source], {}),
                                  ([loonie, "--native", "--max-heap", limit, source], {})):
                ran = programs.run(command, timeout=60, text=True, env={**os.environ, **more})
                if ran.returncode != code or (code and "number of MB" not in ran.stderr):
                    return f"{command} with {limit}: exit code {ran.returncode}, {ran.stderr}"
    return None


def test_file(loonie):
    """Returns what is wrong, or None."""
    path = subprocess.run(["c++", "-print-file-name=libstdc++.a"], capture_output=True, text=True)
    if sys.platform != "linux" or "/" not in path.stdout:
        return None
    with tempfile.TemporaryDirectory() as folder:
        program = pathlib.Path(folder) / "one"
        source = program.with_suffix(".loonie")
        source.write_text("print(1);\n")
        programs.run([loonie, "build", str(source), "-o", str(program)], timeout=60, check=True)
        contents = program.read_bytes()
    if b"__asan_init" in contents:
        return None
    if b"libstdc++.so" in contents:
        return "it needs the shared C++ library"
    # A use of std::format or std::cin in the runtime library would add several hundred KB.
    if len(contents) > 600 << 10 and b"__llvm_profile" not in contents:
        return f"a program that prints 1 has {len(contents) >> 10} KB"
    return None


loonie = str(pathlib.Path(sys.argv[1]).resolve())
failed = False
if problem := test_file(loonie):
    print(f"compiled file: {problem}")
    failed = True
if problem := test_limit(loonie):
    print(f"limit of the heap: {problem}")
    failed = True
# While the program runs, and while the linker does.
for sign in "started", "temporary/*/program.s":
    # Nobody can pass on the last one.
    for stop in signal.SIGTERM, signal.SIGINT, signal.SIGHUP, signal.SIGKILL:
        if problem := test(loonie, stop, sign):
            print(f"{stop.name} at {sign}: {problem}")
            failed = True
sys.exit(failed)
