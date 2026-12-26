#!/usr/bin/env python3
"""Times every benchmark and prints a table.

  bench/run.py [--rounds 3] [--only fib,sieve] [--json FILE] [--before PATH]
               [--kinds] [--column NAME=COMMAND ...]

By default it compares these ways to run the same algorithm on the same input:

  native   bench/*.loonie, compiled with `loonie build`
  C        bench/*.c, compiled with `clang -O2`
  scalar   the same, but clang may not use vector instructions. Usually C is slower then, and in
           some loops faster, so this says what a comparison with C is worth
  Go       bench/go/*.go, compiled with `go build`
  LuaJIT   bench/lua/*.lua
  Node.js  bench/js/*.js
  VM       bench/*.loonie, run by the bytecode VM
  CPython  bench/*.py, run by the python3 on the PATH

  rounded  only on arm64: C with `-ffp-contract=off`. By default clang computes a product and a sum
           there in one step, and rounds once. Loonie and the others round after both, so this is C
           under the same rule. x86-64 has no such step without -march

A tool that is not installed loses its column. All versions of a program must print
exactly the same, digit for digit, or the run stops. Only C with joined steps may differ, and
only in the last digits.

--kinds times the programs in bench/kinds instead. They do many more kinds of work, and exist
only in Loonie and C, so the other languages have no column.

--before adds native code from another compiler, such as one that was built from an older
commit. Two runs on two machines would not tell what a change has done.

--column compares other commands instead; the .loonie file is added at the end of each.

Native code and C are built four times, each time at another place in memory (see places.py),
and the runs go through the places in turn: run i is at place i % 4. The number in the table is
the mean over the places of the median at each.

The columns take turns, so a busy moment on the machine hits all of them alike. Times
are for the whole process with its start-up. Compiling counts for the VM and CPython, but
not for native and C, which are built before the clock starts. The table shows CPU time
(user plus system), which other programs on the machine disturb less than wall time.
The JSON file has every single time of both kinds, in seconds.
"""
import argparse
import dataclasses
import datetime
import json
import math
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile
import time

import places

HERE = pathlib.Path(__file__).resolve().parent
PROGRAMS = ["fib", "nbody", "spectral_norm", "sieve", "binary_trees", "strings", "matrix",
            "maximum"]
KINDS = sorted(path.stem for path in (HERE / "kinds").glob("*.loonie"))


@dataclasses.dataclass
class Column:
    """One way to run the programs. In the commands, {loonie} is the compiler, {source} the
    file of the program and {output} what `build` makes of it, or `link` of the assembly."""
    id: str
    name: str
    how: str                  # for the reader
    source: str               # the file in the folder of the programs; {} is the program
    run: list[str]
    build: list[str] = None   # runs before the clock starts
    assembly: list[str] = None  # or this prints assembly, and `link` builds it at each place
    link: list[str] = None
    version: list[str] = None
    joins: bool = False       # may round once after a product and a sum

    def tool(self):
        return (self.build or self.assembly or self.run)[0]


def native(id, name, loonie, **more):
    return Column(id, name, "loonie build", "{}.loonie", ["{output}"],
                  assembly=[str(loonie), "--dump-asm", "{source}"],
                  link=places.link_loonie(loonie), **more)


def clang(id, name, *flags, **more):
    return Column(id, name, " ".join(["clang -O2", *flags]), "{}.c", ["{output}"],
                  assembly=["clang", "-O2", *flags, "-S", "{source}", "-o", "-"],
                  link=["clang", "{assembly}", "-o", "{output}", "-lm"], **more)


IS_ARM = platform.machine() in ("aarch64", "arm64")
C_COLUMNS = [
    clang("c", "C", joins=IS_ARM, version=["clang", "--version"]),
    *([clang("rounded", "C, rounding every step", "-ffp-contract=off")] if IS_ARM else []),
    clang("scalar", "C without vectors", "-fno-vectorize", "-fno-slp-vectorize", joins=IS_ARM),
]
OTHER_LANGUAGES = [
    Column("go", "Go", "go build", "go/{}.go", ["{output}"],
           build=["go", "build", "-o", "{output}", "{source}"], version=["go", "version"]),
    Column("luajit", "LuaJIT", "luajit", "lua/{}.lua", ["luajit", "{source}"],
           version=["luajit", "-v"]),
    Column("node", "Node.js", "node", "js/{}.js", ["node", "{source}"],
           version=["node", "--version"]),
    Column("vm", "Loonie VM", "loonie", "{}.loonie", ["{loonie}", "{source}"]),
    Column("cpython", "CPython", "python3", "{}.py", ["python3", "{source}"],
           version=["python3", "--version"]),
]


def column_from(text):
    name, command = text.split("=", 1)
    return Column(name, name, command, "{}.loonie", [*command.split(), "{source}"])


def agree(output, other):
    """Whether two outputs are the same but for the last digits of their numbers."""
    output, other = output.split(), other.split()
    return len(output) == len(other) and all(
        a == b or math.isclose(float(a), float(b), rel_tol=1e-9) for a, b in zip(output, other))


def text_of(command):
    return subprocess.run(command, capture_output=True, text=True, check=True).stdout.strip()


def measure(command):
    """Runs once and returns (cpu seconds, wall seconds, output)."""
    start = time.perf_counter()
    child = subprocess.Popen(command, stdout=subprocess.PIPE)
    output = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    wall = time.perf_counter() - start
    child.returncode = os.waitstatus_to_exitcode(status)
    if child.returncode != 0:
        sys.exit(f"{command[0]} failed on {command[-1]}")
    return usage.ru_utime + usage.ru_stime, wall, output


# arm64 Linux gives only the number of the processor.
ARM_PROCESSORS = {
    "0xd0c": "Neoverse N1", "0xd49": "Neoverse N2", "0xd8e": "Neoverse N3",
    "0xd40": "Neoverse V1", "0xd4f": "Neoverse V2", "0xd84": "Neoverse V3",
}


def machine():
    if platform.system() == "Darwin":
        cpu = text_of(["sysctl", "-n", "machdep.cpu.brand_string"])
        return f"{cpu}, macOS {platform.mac_ver()[0]}"
    cpu = platform.processor() or platform.machine()
    if os.path.exists("/proc/cpuinfo"):
        for line in open("/proc/cpuinfo"):
            key, _, value = (part.strip() for part in line.partition(":"))
            if key == "model name":
                cpu = value
                break
            if key == "CPU part":
                cpu = ARM_PROCESSORS.get(value, f"{cpu} {value}")
                break
    return f"{cpu}, {platform.system()} {platform.release()}"


def commit():
    """The checked-out commit, with a + if files differ from it. Empty outside of git."""
    if not shutil.which("git") or not (HERE.parent / ".git").exists():
        return ""
    git = ["git", "-C", str(HERE.parent)]
    changed = text_of([*git, "status", "--porcelain", "--untracked-files=no"])
    return text_of([*git, "rev-parse", "--short=7", "HEAD"]) + ("+" if changed else "")


def table(columns, benchmarks, kind):
    """Milliseconds, and each column as a multiple of the first one."""
    first = columns[0].name
    heads = ["Benchmark", *(f"{c.name} (ms)" for c in columns),
             *(f"{c.name} / {first}" for c in columns[1:])]
    print("| " + " | ".join(heads) + " |\n|" + "---|" * len(heads))
    for benchmark in benchmarks:
        times = [places.typical(benchmark[kind][c.id]) for c in columns]
        cells = [*(f"{t * 1000:.1f}" for t in times),
                 *(f"{t / times[0]:.2f}x" for t in times[1:])]
        print(f"| {benchmark['name']} | " + " | ".join(cells) + " |")
    print()


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--rounds", type=int, default=3, help="runs at each place in memory")
    parser.add_argument("--kinds", action="store_true", help="the programs in bench/kinds")
    parser.add_argument("--only", metavar="NAMES")
    parser.add_argument("--json", metavar="FILE")
    parser.add_argument("--loonie", default=HERE.parent / "build" / "loonie", metavar="PATH")
    parser.add_argument("--before", metavar="PATH", type=pathlib.Path)
    parser.add_argument("--column", action="append", default=[], metavar="NAME=COMMAND")
    args = parser.parse_args()
    runs = args.rounds * len(places.PLACES)
    sources = HERE / "kinds" if args.kinds else HERE
    programs = args.only.split(",") if args.only else KINDS if args.kinds else PROGRAMS
    others = C_COLUMNS if args.kinds else [*C_COLUMNS, *OTHER_LANGUAGES]

    loonie = pathlib.Path(args.loonie).resolve()
    columns = ([column_from(text) for text in args.column]
               or [native("native", "Loonie native", loonie), *others])
    if args.before:
        before = args.before.resolve()
        columns.append(native("before", "Loonie before", before, version=[before, "--version"]))
    for column in columns:
        if column.tool() != "{loonie}" and not shutil.which(column.tool()):
            print(f"{column.name} is left out: there is no {column.tool()}", file=sys.stderr)
    columns = [c for c in columns if c.tool() == "{loonie}" or shutil.which(c.tool())]

    load = os.getloadavg()[0]
    with tempfile.TemporaryDirectory() as folder:
        def fill(words, column, program, output):
            source = sources / column.source.format(program)
            return [str(word).format(loonie=loonie, source=source, output=output)
                    for word in words]

        def build(column, program):
            """The commands that run it, one for each place."""
            output = f"{folder}/{program}-{column.id}"
            built = [output]
            if column.build:
                subprocess.run(fill(column.build, column, program, output), check=True)
            if column.assembly:
                assembly = text_of(fill(column.assembly, column, program, output))
                built = places.build(assembly, column.link, output)
            return [fill(column.run, column, program, path) for path in built]

        benchmarks = []
        for program in programs:
            commands = {c.id: build(c, program) for c in columns}
            times = {"cpu": {c.id: [] for c in columns}, "wall": {c.id: [] for c in columns}}
            expected = None  # what the first column printed in its first run
            for run in range(runs):
                for column in columns:
                    at_places = commands[column.id]
                    cpu, wall, output = measure(at_places[run % len(at_places)])
                    times["cpu"][column.id].append(cpu)
                    times["wall"][column.id].append(wall)
                    expected = output if expected is None else expected
                    if output != expected and not (column.joins and agree(output, expected)):
                        sys.exit(f"{program}: the columns disagree about the answer\n"
                                 f"--- {columns[0].id}\n{expected.decode()}\n"
                                 f"--- {column.id}\n{output.decode()}")
            benchmarks.append({"name": program, **times})
            print(f"{program} done", file=sys.stderr)

    in_ci = "GITHUB_ACTIONS" in os.environ
    versions = {c.id: text_of(c.version).splitlines()[0] if c.version else "" for c in columns}
    report = {
        "machine": machine(), "arch": platform.machine(), "ci": in_ci,
        "date": datetime.date.today().isoformat(), "commit": commit(), "runs": runs,
        "places": len(places.PLACES), "load": round(load, 1),
        "columns": [{"id": c.id, "name": c.name, "version": versions[c.id], "how": c.how}
                    for c in columns],
        "benchmarks": benchmarks,
    }
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps(report, indent=1) + "\n")

    print(report["machine"] + (", a shared GitHub runner" if in_ci else ""))
    print(f"Commit {report['commit'] or 'unknown'}, {report['date']}. {runs} runs "
          f"at {len(places.PLACES)} places in memory, load average {load:.1f} at the start.")
    for column in columns:
        version = versions[column.id]
        print(f"{column.name}: {column.how}" + (f", {version}" if version else ""))
    print("\nCPU time, user plus system:\n")
    table(columns, benchmarks, "cpu")
    print("Wall time:\n")
    table(columns, benchmarks, "wall")


if __name__ == "__main__":
    main()
