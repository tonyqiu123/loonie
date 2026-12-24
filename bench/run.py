#!/usr/bin/env python3
"""Times every benchmark and prints a table of medians.

  bench/run.py [--runs 11] [--column NAME=COMMAND ...]

By default it compares Loonie, Loonie without optimizations, and the python3 on
the PATH. Each column is a command; the program file is added at the end. The
columns take turns, so a busy moment on the machine hits all of them alike. Times
are for the whole process, including start-up and compilation. The table shows
CPU time (user plus system), which other programs on the machine disturb less
than wall time. The wall medians are printed below it for comparison.
"""
import argparse
import os
import pathlib
import platform
import statistics
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).parent
PROGRAMS = ["fib", "nbody", "spectral_norm", "sieve", "binary_trees", "strings"]


def measure(command, program):
    """Runs once and returns (cpu seconds, wall seconds, output)."""
    suffix = ".py" if "python" in command[0] else ".loonie"
    start = time.perf_counter()
    child = subprocess.Popen([*command, str(HERE / (program + suffix))], stdout=subprocess.PIPE)
    output = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    wall = time.perf_counter() - start
    child.returncode = os.waitstatus_to_exitcode(status)
    if child.returncode != 0:
        sys.exit(f"{command} failed on {program}")
    return usage.ru_utime + usage.ru_stime, wall, output


def machine():
    if platform.system() == "Darwin":
        cpu = subprocess.check_output(["sysctl", "-n", "machdep.cpu.brand_string"], text=True).strip()
        return f"{cpu}, macOS {platform.mac_ver()[0]}"
    return f"{platform.processor() or platform.machine()}, {platform.system()} {platform.release()}"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runs", type=int, default=11)
    parser.add_argument("--column", action="append", default=[], metavar="NAME=COMMAND")
    args = parser.parse_args()
    loonie = str(HERE.parent / "build" / "loonie")
    columns = dict(c.split("=", 1) for c in args.column) or {
        "Loonie": loonie,
        "Loonie --no-opt": f"{loonie} --no-opt",
        "CPython": "python3",
    }
    names = list(columns)
    first = names[0]

    print(f"{machine()}. {platform.python_implementation()} {platform.python_version()}. "
          f"Median of {args.runs} runs.\n")
    print("| Benchmark | " + " | ".join(f"{n} (s)" for n in names) + " | "
          + " | ".join(f"{n} / {first}" for n in names[1:]) + " |")
    print("|---" * (2 * len(names)) + "|")
    walls = []
    for program in PROGRAMS:
        cpu = {n: [] for n in names}
        wall = {n: [] for n in names}
        outputs = set()
        for _ in range(args.runs):
            for name in names:
                c, w, output = measure(columns[name].split(), program)
                cpu[name].append(c)
                wall[name].append(w)
                outputs.add(output)
        if len(outputs) != 1:
            sys.exit(f"{program}: the columns disagree about the answer")
        medians = [statistics.median(cpu[n]) for n in names]
        print(f"| {program} | " + " | ".join(f"{m:.3f}" for m in medians) + " | "
              + " | ".join(f"{m / medians[0]:.2f}x" for m in medians[1:]) + " |", flush=True)
        walls.append(f"{program}: " + ", ".join(f"{statistics.median(wall[n]):.3f}" for n in names))
    print("\nWall medians in the same order:\n" + "\n".join(walls))


if __name__ == "__main__":
    main()
