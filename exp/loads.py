"""Lets instructions for x86-64 read their second operand from memory, in finished assembly: an
estimate of what it would bring if the compiler did it. Not for programs that stop with an error."""
import re
NAMES = {}
for i, group in enumerate(("rax eax ax al", "rcx ecx cx cl", "rdx edx dx dl", "rbx ebx bx bl", "rsi esi si sil", "rdi edi di dil", "rbp ebp bp bpl", "rsp esp sp spl")):
    for name in group.split(): NAMES[name] = group.split()[0]
for i in range(8, 16):
    for end in ("", "d", "w", "b"): NAMES[f"r{i}{end}"] = f"r{i}"
for i in range(16): NAMES[f"xmm{i}"] = f"xmm{i}"
WORD = re.compile(r"\b(?:r[a-ds][xip]|r[sb]p|e[a-ds][xip]|e[sb]p|[a-d]l|[sd]il|r\d+[dwb]?|xmm\d+)\b")
ALL = set(NAMES.values())
ONLY_WRITES = ("mov", "lea", "movsd", "movupd", "movapd", "movzx", "movabs", "movd", "movq", "sqrtsd", "sqrtpd", "pshufd", "cvttsd2si")
LOAD = re.compile(r"  (mov|movsd) (\w+), (qword ptr \[.*\])$")
def registers(text): return {NAMES[w] for w in WORD.findall(text) if w in NAMES}
def effect(line):
    """(reads, writes, falls through, label it can jump to)"""
    op, _, rest = line.strip().partition(" ")
    if op.startswith("."): return set(), set(), True, None
    if op == "ret": return set(ALL), set(), False, None
    if op == "ud2": return set(), set(), False, None
    if op == "call": return set(ALL), set(), True, None
    if op[0] == "j": return set(), set(), op != "jmp", rest
    if op in ("leave", "push", "pop"): return {"rbp", "rsp"} | registers(rest), {"rbp", "rsp"}, True, None
    if op == "cqo": return {"rax"}, {"rdx"}, True, None
    if op == "idiv" or op == "imul" and "," not in rest: return {"rax", "rdx"} | registers(rest), {"rax", "rdx"}, True, None
    parts = rest.split(", ")
    if op in ("xor", "xorpd", "pxor", "pcmpeqd") and len(parts) == 2 and parts[0] == parts[1]: return set(), registers(parts[0]), True, None
    if op in ("cmp", "test", "ucomisd"): return registers(rest), set(), True, None
    if parts[0].endswith("]"): return registers(rest), set(), True, None
    target = registers(parts[0])
    whole = op in ONLY_WRITES or op == "imul" and len(parts) == 3
    # The upper half of a float register stays with a move between registers.
    if op == "movsd" and not parts[1].endswith("]"): whole = False
    return registers(", ".join(parts[1:])) | (set() if whole else target), target, True, None
def fold(text):
    lines, count = text.split("\n"), 0
    while True:
        labels = {line[:-1]: i for i, line in enumerate(lines) if line.endswith(":") and not line.startswith(" ")}
        effects = [effect(line) if line.startswith("  ") else (set(), set(), True, None) for line in lines]
        end = next(i for i, line in enumerate(lines) if "loonie_text_end" in line)
        live = [set() for _ in range(end + 1)]
        changed = True
        while changed:
            changed = False
            for i in range(end - 1, -1, -1):
                reads, writes, falls, label = effects[i]
                after = set(live[i + 1]) if falls else set()
                if label and "fail_" not in label: after |= live[labels[label]] if label in labels else ALL
                new = (after - writes) | reads
                if new != live[i]: live[i], changed = new, True
        done, used = 0, -1
        for i in range(end):
            m = LOAD.match(lines[i])
            if not m or i <= used: continue
            reg, place = NAMES[m[2]], m[3]
            if m[1] == "movsd" and not reg.startswith("xmm"): continue
            for j in range(i + 1, min(i + 9, end)):
                line = lines[j]
                if not line.startswith("  ") or line.startswith("  .") or effects[j][3] or line.startswith(("  call", "  ret", "  ud2")): break
                if reg not in effects[j][0] | effects[j][1]:
                    store = line.split(", ")[0].endswith("]") and not line.startswith(("  cmp", "  test"))
                    if store or effects[j][1] & registers(place): break
                    continue
                falls = effects[j][2]
                op, _, rest = line.strip().partition(" ")
                parts = rest.split(", ")
                if reg in live[j + 1] or len(parts) != 2: break
                ints = ("add", "sub", "and", "or", "xor", "imul", "cmp")
                floats = ("addsd", "subsd", "mulsd", "divsd")
                new = None
                if op in ints + floats and parts[1] == m[2] and parts[0] != m[2] and not parts[0].endswith("]"): new = f"  {op} {parts[0]}, {place}"
                elif op == "cmp" and parts[0] == m[2] and parts[1] != m[2] and not parts[1].endswith("]"): new = f"  cmp {place}, {parts[1]}"
                if new:
                    lines[j], lines[i] = new, None
                    done, used = done + 1, j
                break
        lines = [line for line in lines if line is not None]
        count += done
        if not done: return "\n".join(lines), count
if __name__ == "__main__":
    import sys
    text = open(sys.argv[1]).read()
    out, count = fold(text)
    print(out); print(count, "loads folded", file=sys.stderr)
