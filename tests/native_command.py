#!/usr/bin/env python3
"""Tests how compiled programs and `loonie --native` go together: they stop at the same time, and
nothing stays behind. Both also read the limit of the heap in the same way.

  native_command.py LOONIE
"""
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time

ENDLESS = 'import std.io { writeFile };\nwriteFile("started", "");\nwhile true {}\n'


def test(loonie, stop):
    """Returns what is wrong, or None."""
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        (folder / "endless.loonie").write_text(ENDLESS)
        (folder / "temporary").mkdir()
        process = subprocess.Popen(
            [loonie, "--native", "endless.loonie"], cwd=folder, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, env={**os.environ, "TMPDIR": str(folder / "temporary")},
            start_new_session=True)
        try:
            deadline = time.monotonic() + 60
            while not (folder / "started").exists():
                if process.poll() is not None:
                    return "the program did not start: " + process.stdout.read().decode()
                if time.monotonic() > deadline:
                    return "the program did not start in time"
                time.sleep(0.01)
            process.send_signal(stop)
            # Both hold the other end of this pipe, so it only closes when both are gone.
            process.communicate(timeout=30)
        except subprocess.TimeoutExpired:
            return "the program still runs"
        finally:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except (ProcessLookupError, PermissionError):
                pass  # as it should be: there is nobody left
        if process.returncode != 128 + stop:
            return f"the exit code is {process.returncode}"
        if left := os.listdir(folder / "temporary"):
            return f"these files are still there: {left}"
    return None


def test_limit(loonie):
    """Returns what is wrong, or None."""
    with tempfile.TemporaryDirectory() as folder:
        program = str(pathlib.Path(folder) / "one")
        source = program + ".loonie"
        pathlib.Path(source).write_text("print(1);\n")
        subprocess.run([loonie, "build", source, "-o", program], check=True)
        for limit, code in ("16", 0), ("many", 64), ("0", 64):
            for command, more in (([program], {"LOONIE_MAX_HEAP": limit}),
                                  ([loonie, "--max-heap", limit, source], {}),
                                  ([loonie, "--native", "--max-heap", limit, source], {})):
                ran = subprocess.run(command, capture_output=True, text=True, timeout=60,
                                     env={**os.environ, **more})
                if ran.returncode != code or (code and "number of MB" not in ran.stderr):
                    return f"{command} with {limit}: exit code {ran.returncode}, {ran.stderr}"
    return None


loonie = str(pathlib.Path(sys.argv[1]).resolve())
failed = False
if problem := test_limit(loonie):
    print(f"limit of the heap: {problem}")
    failed = True
for stop in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
    if problem := test(loonie, stop):
        print(f"{stop.name}: {problem}")
        failed = True
sys.exit(failed)
