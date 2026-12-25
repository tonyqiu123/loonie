#!/usr/bin/env python3
"""Starts programs for the test scripts, and makes sure that none of them stays behind.

A compiler starts other programs, and a compiled program can be an endless loop. So each command
gets a process group of its own, and all of it ends when the time is up or somebody stops the
script. A script that is killed cannot do that anymore. Then the limit of the processor time
still ends the loop, because the system looks after that one.

  programs.py    tests this file
"""
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import threading
import time

# What the signal handler has to know. It runs in the main thread, and sees only the values of that.
state = threading.local()


def on_sigterm(*_):
    """Without this, SIGTERM would end the script at once, and `run` could not clean up."""
    if getattr(state, "starting", False):
        state.stopped = True  # `run` does it, as soon as it knows the new process
    else:
        sys.exit("stopped")


signal.signal(signal.SIGTERM, on_sigterm)


def start(command, timeout, **options):
    """Like subprocess.Popen. `stop` ends the process, and it cannot calculate for much longer
    than the time that it should take."""
    limited = ["/bin/sh", "-c", f'ulimit -t {2 * timeout}; exec "$@"', "sh", *command]
    return subprocess.Popen(limited, start_new_session=True, **options)


def run(command, timeout, input=None, check=False, **options):
    """Like subprocess.run with capture_output=True."""
    process = None
    state.starting = True
    try:
        process = start(command, timeout, stdin=None if input is None else subprocess.PIPE,
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE, **options)
        state.starting = False
        if getattr(state, "stopped", False):
            sys.exit("stopped")
        out, errors = process.communicate(input, timeout=timeout)
    except BaseException:
        state.starting = False
        if process:
            stop(process)
        raise
    result = subprocess.CompletedProcess(command, process.returncode, out, errors)
    if check:
        result.check_returncode()
    return result


def stop(process):
    """Ends a process of `start` and everything that it has started."""
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass  # there is nobody left
    process.communicate()


def is_gone(pid):
    # On a busy machine it takes a while to use up the processor time.
    for _ in range(12000):
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return True
        time.sleep(0.01)
    return False


# Makes it take a while until `run` knows a new process.
SLOW_START = """
start = programs.start
def slow(*args, **options):
    process = start(*args, **options)
    time.sleep(0.5)
    return process
programs.start = slow
"""


def main():
    # A program that starts another one, which would run for ever.
    endless = ["/bin/sh", "-c", "(while true; do :; done) & echo $! > child; wait"]
    with tempfile.TemporaryDirectory() as folder:
        child = pathlib.Path(folder) / "child"
        try:
            run(endless, timeout=1, cwd=folder)
            sys.exit("the time was not limited")
        except subprocess.TimeoutExpired:
            if not is_gone(int(child.read_text())):
                sys.exit("a program is still there after the time was up")

        # The same if somebody stops the script. With SIGKILL it is the system that ends the loop.
        for how, timeout, setup in ((signal.SIGTERM, 1000, ""), (signal.SIGTERM, 1000, SLOW_START),
                                    (signal.SIGKILL, 1, "")):
            child.unlink()
            script = (f"import programs, time\n{setup}\n"
                      f"programs.run({endless}, timeout={timeout}, cwd={folder!r})")
            process = subprocess.Popen([sys.executable, "-c", script], stderr=subprocess.DEVNULL,
                                       cwd=pathlib.Path(__file__).parent)
            while not child.exists() or not child.read_text().endswith("\n"):
                time.sleep(0.01)
            process.send_signal(how)
            process.wait()
            if not is_gone(int(child.read_text())):
                sys.exit(f"a program is still there after {how.name}")


if __name__ == "__main__":
    main()
