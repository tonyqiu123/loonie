"""Tests `loonie build -g`.

  debug_info.py LOONIE [--gdb]

Asks the tools of the system whether they understand the debug information: lldb and
dwarfdump on macOS, objdump on Linux. With --gdb, that debugger stops the program inside of
an inlined function and has to show the calls that led there.
"""
import os
import re
import subprocess
import sys
import tempfile

PROGRAM = """fn square(x: int) -> int {
  return x * x;
}

fn sum(n: int) -> int {
  let total = 0;
  for i in 0..n {
    total += square(i + n);
  }
  return total;
}

fn walk(depth: int) -> int {
  if depth == 0 {
    print("bottom");
    return sum(1000);
  }
  return walk(depth - 1) * 3 + 1;
}

print(walk(3));
"""

EARLY = """fn count(n: int) -> int {
  if n == 0 {
    return 7;
  }
  return count(n - 1) * 3 + 1;
}

print(count(3));
"""


def run(*command):
    result = subprocess.run(command, capture_output=True, text=True, timeout=120)
    return result.stdout + result.stderr


def check(what, text, *patterns):
    """Each pattern has to come behind the one before it."""
    at = 0
    for pattern in patterns:
        found = re.compile(pattern).search(text, at)
        if not found:
            sys.exit(f"{what}: no {pattern!r} in\n{text}")
        at = found.end()


def check_file(program):
    if sys.platform == "darwin":
        check("dwarfdump", run("dwarfdump", "--verify", program + ".dSYM"), "No errors")
        # Without `run`: a debugger may start a program only where a person has allowed it.
        out = run("lldb", "-b", program, "-o", "breakpoint set -f calls.loonie -l 8",
                  "-o", "breakpoint set -n walk", "-o", "breakpoint list")
        check("lldb", out, r"\n1: ", r"\bsum\b.* at calls\.loonie:8",
              r"\n2: ", r"\bwalk\b.* at calls\.loonie:14")
        return
    lines = run("objdump", "--dwarf=decodedline", program)
    for line in (8, 14, 15, 18, 21):
        check("lines", lines, rf"calls\.loonie\s+{line}\s+0x")
    entries = run("objdump", "--dwarf=info", program)
    check("entries", entries, r"DW_AT_producer\s*: loonie", r"DW_AT_name\s*: walk")


def check_early_stop(loonie):
    """Stops in a call that returns without a stack frame of its own. A debugger that takes the
    first instructions of a function for the start of its frame gets lost here."""
    with open("early.loonie", "w") as file:
        file.write(EARLY)
    # Inlined, the innermost call would share the frame of its caller.
    built = run(loonie, "build", "-g", "--no-pass", "inline", "early.loonie", "-o", "early")
    if built:
        sys.exit(f"build printed:\n{built}")
    out = run("gdb", "-batch", "-nx", "-ex", "set debuginfod enabled off",
              "-ex", "break early.loonie:3", "-ex", "run", "-ex", "backtrace", "./early")
    frames = [r"#0 .*\bcount \(.*\) at early\.loonie:3"]
    frames += [r"\bcount \(.*\) at early\.loonie:5"] * 3
    check("gdb", out, *frames, r"\bscript \(.*\) at early\.loonie:8")


def check_calls(program):
    out = run("gdb", "-batch", "-nx", "-ex", "set debuginfod enabled off",
              "-ex", "break calls.loonie:8", "-ex", "run", "-ex", "backtrace", program)
    frames = [r"#0 .*\bsum \(.*\) at calls\.loonie:8"]
    frames += [r"\bwalk \(.*\) at calls\.loonie:16"] + [r"\bwalk \(.*\) at calls\.loonie:18"] * 3
    check("gdb", out, *frames, r"\bscript \(.*\) at calls\.loonie:21")


def main():
    loonie = os.path.abspath(sys.argv[1])
    with tempfile.TemporaryDirectory() as directory:
        os.chdir(directory)
        with open("calls.loonie", "w") as file:
            file.write(PROGRAM)
        for options in ([], ["--no-opt"]):
            built = run(loonie, "build", "-g", *options, "calls.loonie", "-o", "calls")
            if built:
                sys.exit(f"build {options} printed:\n{built}")
            check("output", run("./calls"), r"^bottom\n\d+\n$")
            check_file("./calls")
            if "--gdb" in sys.argv:
                check_calls("./calls")
        if "--gdb" in sys.argv:
            check_early_stop(loonie)


if __name__ == "__main__":
    main()
