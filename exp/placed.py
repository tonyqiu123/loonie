"""Puts the innermost loops of a program for x86-64 at chosen places inside their cache lines.
Rules, by the length of the loop and the number of its instructions:
  align32, align64  every loop starts at a multiple of 32 or 64
  fit               a loop of at most 64 bytes does not cross a line
  lines             no loop touches more lines than it has to
  few               as `lines`, and if it can be, at most 12 instructions are in the first line
"""
import os, pathlib, re, subprocess, tempfile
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
def measure(lines, loops, pads):
    """Assembles, and returns for each loop its place, its length and where its instructions start."""
    marked, marks = [], {}
    for k, (a, b) in enumerate(loops): marks[a] = k
    inside = {i: k for k, (a, b) in enumerate(loops) for i in range(a, b + 1)}
    for i, line in enumerate(lines):
        if i in marks:
            if pads[marks[i]]: marked.append(f"  .nops {pads[marks[i]]}")
            marked.append(f"mark_{marks[i]}_start:")
        elif i in inside and CODE.match(line): marked.append(f"mark_{inside[i]}_{i}:")
        marked.append(line)
        if i in inside and i == loops[inside[i]][1]: marked.append(f"mark_{inside[i]}_end:")
    with tempfile.TemporaryDirectory() as folder:
        file = pathlib.Path(folder) / "a.s"; file.write_text("\n".join(marked))
        subprocess.run(["clang", "-c", str(file), "-o", folder + "/a.o"], check=True, capture_output=True)
        names = subprocess.run(["nm", folder + "/a.o"], check=True, capture_output=True, text=True).stdout
    starts, ends, codes = {}, {}, {}
    for line in names.splitlines():
        m = re.match(r"([0-9a-f]+) \w mark_(\d+)_(\w+)$", line)
        if not m: continue
        where, k = int(m[1], 16), int(m[2])
        if m[3] == "start": starts[k] = where
        elif m[3] == "end": ends[k] = where
        else: codes.setdefault(k, []).append(where)
    return [(starts[k], ends[k] - starts[k], sorted(c - starts[k] for c in codes[k])) for k in range(len(loops))]
def wanted(rule, start, length, codes):
    """How many bytes to put in front of a loop that would start at START."""
    s = start % 64
    if rule == "align32": return -s % 32
    if rule == "align64": return -s % 64
    if rule.startswith("at"): return (int(rule[2:]) - s) % 64
    if length > 64 and rule == "fit": return 0
    least = (length + 63) // 64
    def good(pad, few):
        at = (s + pad) % 64
        if (at + length + 63) // 64 > least: return False
        return not few or least == 1 or sum(c < 64 - at for c in codes) <= 12
    for few in ((True, False) if rule == "few" else (False,)):
        for pad in range(64):
            if good(pad, few): return pad
    return 0
def place(text, rule, only=None):
    """ONLY is the number of one loop that gets another rule, as (number, rule)."""
    lines = text.split("\n")
    loops = inner_loops(lines)
    pads = [0] * len(loops)
    for _ in range(6):
        found, moved, new = measure(lines, loops, pads), 0, []
        for k, (start, length, codes) in enumerate(found):
            here = only[1] if only and only[0] == k else rule
            pad = wanted(here, start - pads[k] + moved, length, codes)
            moved += pad - pads[k]
            new.append(pad)
        if new == pads: break
        pads = new
    for k in reversed(range(len(loops))):
        if pads[k]: lines.insert(loops[k][0], f"  .nops {pads[k]}")
    return "\n".join(lines), [(start % 64, length, len(codes)) for start, length, codes in found], sum(pads)
