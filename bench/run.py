#!/usr/bin/env python3
"""Times every benchmark and prints a table of medians.

  bench/run.py [--runs 11] [--only fib,sieve] [--json FILE] [--before PATH]
               [--column NAME=COMMAND ...]

By default it compares seven ways to run the same algorithm on the same input:

  native   bench/*.loonie, compiled with `loonie build`
  C        bench/*.c, compiled with `clang -O2`
  Go       bench/go/*.go, compiled with `go build`
  LuaJIT   bench/lua/*.lua
  Node.js  bench/js/*.js
  VM       bench/*.loonie, run by the bytecode VM
  CPython  bench/*.py, run by the python3 on the PATH

A tool that is not installed loses its column. All versions of a program must print
exactly the same, digit for digit, or the run stops.

--before adds native code from another compiler, such as one that was built from an older
commit. Two runs on two machines would not tell what a change has done.

--column compares other commands instead; the .loonie file is added at the end of each.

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
import os
import pathlib
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
PROGRAMS = ["fib", "nbody", "spectral_norm", "sieve", "binary_trees", "strings"]


@dataclasses.dataclass
class Column:
    """One way to run the programs. In the commands, {loonie} is the compiler, {source} the
    file of the program and {output} a place for what `build` makes of it."""
    id: str
    name: str
    how: str                  # for the reader
    source: str               # the file in this folder; {} is the name of the program
    run: list[str]
    build: list[str] = None   # runs before the clock starts
    version: list[str] = None

    def tool(self):
        return (self.build or self.run)[0]


COLUMNS = [
    Column("native", "Loonie native", "loonie build", "{}.loonie", ["{output}"],
           build=["{loonie}", "build", "{source}", "-o", "{output}"]),
    Column("c", "C", "clang -O2", "{}.c", ["{output}"],
           build=["clang", "-O2", "{source}", "-o", "{output}", "-lm"],
           version=["clang", "--version"]),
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
    """Medians in milliseconds, and each column as a multiple of the first one."""
    first = columns[0].name
    heads = ["Benchmark", *(f"{c.name} (ms)" for c in columns),
             *(f"{c.name} / {first}" for c in columns[1:])]
    print("| " + " | ".join(heads) + " |\n|" + "---|" * len(heads))
    for benchmark in benchmarks:
        medians = [statistics.median(benchmark[kind][c.id]) for c in columns]
        cells = [*(f"{m * 1000:.1f}" for m in medians),
                 *(f"{m / medians[0]:.2f}x" for m in medians[1:])]
        print(f"| {benchmark['name']} | " + " | ".join(cells) + " |")
    print()


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runs", type=int, default=11)
    parser.add_argument("--only", default=",".join(PROGRAMS), metavar="NAMES")
    parser.add_argument("--json", metavar="FILE")
    parser.add_argument("--loonie", default=HERE.parent / "build" / "loonie", metavar="PATH")
    parser.add_argument("--before", metavar="PATH", type=pathlib.Path)
    parser.add_argument("--column", action="append", default=[], metavar="NAME=COMMAND")
    args = parser.parse_args()

    columns = [column_from(text) for text in args.column] or list(COLUMNS)
    if args.before:
        compiler = str(args.before.resolve())
        columns.append(dataclasses.replace(COLUMNS[0], id="before", name="Loonie before",
                                           version=[compiler, "--version"],
                                           build=[compiler, *COLUMNS[0].build[1:]]))
    for column in columns:
        if column.tool() != "{loonie}" and not shutil.which(column.tool()):
            print(f"{column.name} is left out: there is no {column.tool()}", file=sys.stderr)
    columns = [c for c in columns if c.tool() == "{loonie}" or shutil.which(c.tool())]

    load = os.getloadavg()[0]
    with tempfile.TemporaryDirectory() as folder:
        def command(column, words, program):
            return [word.format(loonie=args.loonie, source=HERE / column.source.format(program),
                                output=f"{folder}/{program}-{column.id}") for word in words]

        benchmarks = []
        for program in args.only.split(","):
            for column in columns:
                if column.build:
                    subprocess.run(command(column, column.build, program), check=True)
            commands = {c.id: command(c, c.run, program) for c in columns}
            times = {"cpu": {c.id: [] for c in columns}, "wall": {c.id: [] for c in columns}}
            outputs = {}  # each different one, with the first column that printed it
            for _ in range(args.runs):
                for id, words in commands.items():
                    cpu, wall, output = measure(words)
                    times["cpu"][id].append(cpu)
                    times["wall"][id].append(wall)
                    outputs.setdefault(output, id)
            if len(outputs) != 1:
                shown = "".join(f"\n--- {id}\n{out.decode()}" for out, id in outputs.items())
                sys.exit(f"{program}: the columns disagree about the answer{shown}")
            benchmarks.append({"name": program, **times})
            print(f"{program} done", file=sys.stderr)

    in_ci = "GITHUB_ACTIONS" in os.environ
    versions = {c.id: text_of(c.version).splitlines()[0] if c.version else "" for c in columns}
    report = {
        "machine": machine(), "arch": platform.machine(), "ci": in_ci,
        "date": datetime.date.today().isoformat(), "commit": commit(), "runs": args.runs,
        "load": round(load, 1),
        "columns": [{"id": c.id, "name": c.name, "version": versions[c.id], "how": c.how}
                    for c in columns],
        "benchmarks": benchmarks,
    }
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps(report, indent=1) + "\n")

    print(report["machine"] + (", a shared GitHub runner" if in_ci else ""))
    print(f"Commit {report['commit'] or 'unknown'}, {report['date']}. Median of {args.runs} "
          f"runs, load average {load:.1f} at the start.")
    for column in columns:
        version = versions[column.id]
        print(f"{column.name}: {column.how}" + (f", {version}" if version else ""))
    print("\nCPU time, user plus system:\n")
    table(columns, benchmarks, "cpu")
    print("Wall time:\n")
    table(columns, benchmarks, "wall")


if __name__ == "__main__":
    main()
