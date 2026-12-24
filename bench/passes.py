#!/usr/bin/env python3
"""Measures what each pass of the native optimizer is worth.

  bench/passes.py [--loonie PATH] [--runs 11] [--json FILE]

Builds every program once with all passes, once with --no-opt, and once for each pass with
only that one turned off. The table shows how much longer the program takes then:

  +12%      the median is that much higher, and the slowest quarter of the runs with all
            passes is still faster than the fastest quarter without this one. -12% means that
            the program is faster without the pass
  ~         there is a difference, but it is not larger than the noise
  (empty)   the machine code is the same, so there is nothing to measure

One pass often makes work for another, so the numbers do not add up to the last row, and a
pass that shows little here can still be what another one needs.

The row "nothing" runs the program with all passes a second time. What it shows is an error of
the measurement, and other numbers of that size in the same column mean as little.

A pass also moves the code behind it, and that alone can matter. On a Neoverse N2, the same
loops of the sieve have 1.3 million wrongly predicted branches or up to 11 million, depending
on where they are in memory. If many passes show the same number for a program, it is that.

All versions of a program have to print the same. They take turns in a random order, and the
times are CPU time, as in run.py. Short programs run several times for each number.
"""
import argparse
import json
import math
import pathlib
import random
import statistics
import subprocess
import sys
import tempfile

from run import HERE, commit, machine, measure, text_of

ROOT = HERE.parent
SELF = ROOT / "selfhost" / "main.loonie"
PROGRAMS = {
    **{name: (HERE / f"{name}.loonie", []) for name in
       ("fib", "nbody", "spectral_norm", "sieve", "binary_trees", "strings")},
    **{name: (ROOT / "examples" / f"{name}.loonie", []) for name in
       ("chess", "lisp", "raytracer")},
    # The compiler that is written in Loonie, compiling itself.
    "compiler": (SELF, ["save-bytecode", str(SELF)]),
}
ALL, AGAIN, NONE = "all passes", "nothing", "no passes"
SHORTEST = 0.05  # seconds for one number


def passes_of(loonie, folder):
    """In the order in which they run for the first time."""
    program = pathlib.Path(folder) / "empty.loonie"
    program.write_text("print(1);\n")
    lines = text_of([loonie, "--dump-ir", str(program)]).splitlines()
    names = dict.fromkeys(line.removeprefix("; after ") for line in lines
                          if line.startswith("; after "))
    # These always run: the back end needs them.
    return [name for name in names if name not in ("lower", "mem2reg", "bypass-checks")]


def cell(times, without):
    base = statistics.quantiles(times, n=4)
    other = statistics.quantiles(without, n=4)
    if base[0] <= other[2] and other[0] <= base[2]:
        return "~"
    return f"{(statistics.median(without) / statistics.median(times) - 1) * 100:+.0f}%"


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--loonie", default=ROOT / "build" / "loonie", metavar="PATH")
    parser.add_argument("--runs", type=int, default=11)
    parser.add_argument("--json", metavar="FILE")
    args = parser.parse_args()
    loonie = str(pathlib.Path(args.loonie).resolve())

    times = {}  # by program and by the pass that is turned off
    with tempfile.TemporaryDirectory() as folder:
        passes = passes_of(loonie, folder)
        options = {ALL: [], **{name: ["--no-pass", name] for name in passes}, NONE: ["--no-opt"]}
        for program, (source, arguments) in PROGRAMS.items():
            commands, code = {}, {}
            for name, option in options.items():
                code[name] = text_of([loonie, "--dump-asm", *option, str(source)])
                if name != ALL and code[name] == code[ALL]:
                    continue
                output = f"{folder}/{program}-{name.replace(' ', '-')}"
                subprocess.run([loonie, "build", *option, str(source), "-o", output], check=True)
                commands[name] = [output, *arguments]
            commands[AGAIN] = commands[ALL]
            times[program] = {name: [] for name in commands}
            repeat = math.ceil(SHORTEST / measure(commands[ALL])[0])
            printed = set()
            for _ in range(args.runs):
                for name in random.sample(list(commands), len(commands)):
                    results = [measure(commands[name]) for _ in range(repeat)]
                    times[program][name].append(statistics.mean(cpu for cpu, _, _ in results))
                    printed.update(output for _, _, output in results)
            if len(printed) != 1:
                sys.exit(f"{program} does not always print the same")
            print(f"{program} done", file=sys.stderr)

    report = {"machine": machine(), "commit": commit(), "runs": args.runs, "passes": passes,
              "times": times}
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps(report, indent=1) + "\n")
    print(f"{report['machine']}, commit {report['commit'] or 'unknown'}, "
          f"median of {args.runs} runs.\n")
    print("| Without | " + " | ".join(PROGRAMS) + " |\n|---|" + "---|" * len(PROGRAMS))
    for name in [AGAIN, *passes, NONE]:
        cells = [cell(t[ALL], t[name]) if name in t else "" for t in times.values()]
        print(f"| {name} | " + " | ".join(cells) + " |")
    base = [f"{statistics.median(t[ALL]) * 1000:.0f} ms" for t in times.values()]
    print(f"| {ALL} | " + " | ".join(base) + " |")


if __name__ == "__main__":
    main()
