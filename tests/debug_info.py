"""Tests `loonie build -g`.

  debug_info.py LOONIE [--gdb] [--lldb]

Asks the tools of the system whether they understand the debug information: lldb and
dwarfdump on macOS, objdump on Linux. With --gdb or --lldb, that debugger stops the program
and has to show the calls that led there, the inlined ones too, and the variables.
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

VARIABLES = """enum Color { Red, Green }
enum Shape { Dot, Circle(int, float), Label(string) }
struct Point { x: int, y: int }
struct Node { value: int, next: Option<Node> }

let shared = 5;

fn visit(times: int, name: string, ratio: float) -> int {
  let items = [10, 20, 30];
  let flags = [true, false];
  let color = Color.Green;
  let shape = Shape.Circle(7, 2.5);
  let point = Point(3, -4);
  let list = Node(1, Some(Node(2, None)));
  let changed = 1;
  let letter = 'q';
  for i in 0..3 {
    let i = "inner" + str(i);
    changed += len(i);
  }
  let add = fn(i: int) -> int {
    changed += i;
    return changed + times + shared;
  };
  let sum = 0;
  for i in 0..times {
    sum += add(i);
  }
  print(sum, name, ratio, items, flags, color, shape, point.x, list.value, letter);
  let last = [sum];
  return last[0];
}

visit(4, "me" + str(1), 0.5);
"""

# What both debuggers have to show at the lines of VARIABLES, in the order in which the program
# gets there.
VALUES = [
    (19, "i->text", r'"inner0'),
    (27, "i", r"\b0$"),
    (27, "sum", r"\b0$"),
    (23, "i", r"\b0$"),
    (23, "times", r"\b4$"),
    (23, "changed", r"\b19$"),
    (29, "times", r"\b4$"),
    (29, "sum", r"\b122$"),
    (29, "changed", r"\b25$"),
    (29, "shared", r"\b5$"),
    (29, "ratio", r"\b0\.5$"),
    (29, "letter", r"'q'$"),
    (29, "color", r"\bGreen$"),
    (29, "name->length", r"\b3$"),
    (29, "name->text", r'"me1'),
    (29, "items->length", r"\b3$"),
    (29, "items->items[2]", r"\b30$"),
    (29, "flags->items[0]", r"\btrue$"),
    (29, "point->y", r"-4$"),
    (29, "shape->variant", r"\bCircle$"),
    (29, "shape->Circle._0", r"\b7$"),
    (29, "shape->Circle._1", r"\b2\.5$"),
    (29, "list->next->value", r"\b2$"),
    (29, "list->next->next", r"(\b0x0+|nullptr|NULL)$"),
    # Nothing but the variables needs these anymore, and line 30 has collected garbage.
    (31, "name->text", r'"me1'),
    (31, "list->next->value", r"\b2$"),
    (31, "changed", r"\b25$"),
    (31, "last->items[0]", r"\b122$"),
]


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


def debugger_command(debugger, program):
    """Stops at every line of VALUES once and shows what is there."""
    isGdb = debugger == "gdb"
    command = ["gdb", "-batch", "-nx"] if isGdb else ["lldb", "-b", "-x"]
    lines = list(dict.fromkeys(line for line, _, _ in VALUES))
    steps = ["set debuginfod enabled off"] if isGdb else []
    for line in lines:
        steps.append(f"tbreak variables.loonie:{line}" if isGdb
                     else f"breakpoint set -o true -f variables.loonie -l {line}")
    for line in lines:
        steps.append("run" if line == lines[0] else "continue")
        for at, name, _ in VALUES:
            if at == line:
                steps.append(f"echo {name} is\\n" if isGdb else f"script print('{name} is')")
                steps.append(f"print {name}" if isGdb else f"frame variable {name}")
    for step in steps:
        command += ["-ex" if isGdb else "-o", step]
    return command + ["--args" if isGdb else "--", program]


def check_variables(loonie, debugger):
    with open("variables.loonie", "w") as file:
        file.write(VARIABLES)
    built = run(loonie, "build", "-g", "--no-opt", "variables.loonie", "-o", "variables")
    if built:
        sys.exit(f"build printed:\n{built}")
    # It collects before every allocation, so an object would be gone if the collector did not
    # know that a variable still refers to it.
    os.environ["LOONIE_GC_STRESS"] = "1"
    out = run(*debugger_command(debugger, "./variables"))
    del os.environ["LOONIE_GC_STRESS"]
    patterns = []
    last = None
    for line, name, value in VALUES:
        if line != last:
            patterns.append(rf"(?m)^(Thread .* hit|    frame #0).* at variables\.loonie:{line}\b")
            last = line
        # lldb repeats each command.
        patterns.append(rf"(?m)^{re.escape(name)} is\n(\(lldb\) .*\n)?.*{value}")
    check(debugger, out, *patterns)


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
        for debugger in "gdb", "lldb":
            if "--" + debugger in sys.argv:
                check_variables(loonie, debugger)


if __name__ == "__main__":
    main()
