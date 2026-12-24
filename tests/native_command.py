#!/usr/bin/env python3
"""Tests that a compiled program ends together with the `loonie --native` that runs it, and
that nothing of it stays behind.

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


loonie = str(pathlib.Path(sys.argv[1]).resolve())
failed = False
for stop in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
    if problem := test(loonie, stop):
        print(f"{stop.name}: {problem}")
        failed = True
sys.exit(failed)
