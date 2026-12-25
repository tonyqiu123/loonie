"""Puts the innermost loops of a program for x86-64 at chosen places inside their cache lines.
Rules, by the length of the loop and the number of its instructions:
  align32, align64  every loop starts at a multiple of 32 or 64
  fit               a loop of at most 64 bytes does not cross a line
  lines             no loop touches more lines than it has to
  page              all loops stay, but the program starts on a new page
  few               as `lines`, and if it can be, at most 12 instructions are in the first line
"""
import os, pathlib, re, subprocess, tempfile
import loads
LABEL = re.compile(r"(\.Lblock_\w+):$")
JUMP = re.compile(r"  j\w+ (\.Lblock_\w+)$")
CODE = re.compile(r"  [a-z]\w*( |$)")
def inner_loops(lines):
    """(first line, last line) of the loops without another one inside."""
    at = {m[1]: i for i, line in enumerate(lines) if (m := LABEL.match(line))}
    last = {}
    for i, line in enumerate(lines):
        if (m := JUMP.match(line)) and at.get(m[1], i) < i: last[at[m[1]]] = i
    return [(a, b) for a, b in sorted(last.items()) if not any(a < c and d <= b for c, d in last.items())]
def measure(text):
    """For each inner loop its place, its length and where its instructions start."""
    lines = text.split("\n")
    loops = inner_loops(lines)
    marked = []
    first, last = {a: k for k, (a, b) in enumerate(loops)}, {}
    for k, (a, b) in enumerate(loops): last.setdefault(b, []).append(k)
    for i, line in enumerate(lines):
        if i in first: marked.append(f"mark_{first[i]}_start:")
        elif CODE.match(line): marked.append(f"mark_0_line{i}:")
        marked.append(line)
        marked += [f"mark_{k}_end:" for k in last.get(i, [])]
    with tempfile.TemporaryDirectory() as folder:
        file = pathlib.Path(folder) / "a.s"; file.write_text("\n".join(marked))
        subprocess.run(["clang", "-c", str(file), "-o", folder + "/a.o"], check=True, capture_output=True)
        names = subprocess.run(["nm", folder + "/a.o"], check=True, capture_output=True, text=True).stdout
    starts, ends, codes = {}, {}, []
    for line in names.splitlines():
        m = re.match(r"([0-9a-f]+) \w mark_(\d+)_(\w+)$", line)
        if not m: continue
        where, k = int(m[1], 16), int(m[2])
        if m[3] == "start": starts[k] = where
        elif m[3] == "end": ends[k] = where
        else: codes.append(where)
    codes.sort()
    return [(starts[k], ends[k] - starts[k], [c - starts[k] for c in codes if starts[k] <= c < ends[k]]) for k in range(len(loops))]
def directives(rule, length, codes, straight=False):
    """What goes in front of a loop."""
    if rule == "inner":  # as in src/native/x64_places.cpp
        if length > 64 and not straight: return []
        if 64 < length <= 112: return ["  .p2align 6", "  nop", "  .p2align 4"]
    if rule == "align32": return ["  .p2align 5"]
    if rule == "align64": return ["  .p2align 6"]
    if rule.startswith("at"): return ["  .p2align 6"] + ([f"  .nops {rule[2:]}"] if rule != "at0" else [])
    if length > 64 and rule == "fit": return []
    if rule == "few" and length > 64:
        room = -length % 64  # the last start without another line
        for start in range(room + 1):
            if sum(c < 64 - start for c in codes) <= 12: return ["  .p2align 6"] + ([f"  .nops {start}"] if start else [])
    return [f"  .p2align 6,,{(length - 1) % 64}"] if length % 64 != 1 else []
def fold_loads(text):
    """Of a version that places its loops: they are shorter afterwards."""
    text = text.replace("  .p2align 6\n  nop\n  .p2align 4\n", "")
    text = re.sub(r"  \.p2align 6,,\d+\n", "", text)
    return place(loads.fold(text)[0], "inner")
def place(text, rule, only=None):
    """ONLY is the number of one loop that gets another rule, as (number, rule)."""
    if rule == "loads": return fold_loads(text)
    if rule == "page": return text.replace("  .p2align 6\n", "  .p2align 12\n", 1)
    lines = text.split("\n")
    loops = inner_loops(lines)
    found = measure(text)
    for k in reversed(range(len(loops))):
        here = only[1] if only and only[0] == k else rule
        first, last = loops[k]
        straight = not any(line.endswith(":") for line in lines[first + 1:last])
        lines[first:first] = directives(here, *found[k][1:], straight)
    return "\n".join(lines)
