"""Compares compilers without the luck of the place: every program of each one is built at four
places in memory. The change is that of the means of the four medians. Also counts instructions."""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
import placed
measure_all = "--all" in sys.argv  # also where only the runtime library differs
only = [a[7:].split(",") for a in sys.argv if a.startswith("--only=")]  # starts of names
versions = [a for a in sys.argv[1:] if not a.startswith("--")]  # the first one is the base
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
FUNCTION = re.compile(r"^  \.p2align 6\n(?=_?loonie_fn_)", re.M)
PLACES = tuple(range(0, 64, int(os.environ.get("STEP", 16))))
LONG = re.compile(r"  mov(?:abs)? rdx, (-?\d+)\n  imul rdx\n")
LABEL = re.compile(r"(\.?Lblock_\w+):$")
JUMP = re.compile(r"  (?:j\w+|b\.\w+|b|cbn?z|tbn?z) .*?(\.?Lblock_\w+)$")
VECTOR = re.compile(r"xmmword ptr|\b(?:ldp|ldr|stp|str) q\d+")
def align_vector_loops(text, bytes):
    """Puts the start of each loop of one block that reads 16 bytes at once at a multiple of BYTES."""
    lines, starts = text.split("\n"), []
    for i, line in enumerate(lines):
        if not (label := LABEL.match(line)): continue
        for j in range(i + 1, len(lines)):
            if LABEL.match(lines[j]): break
            jump = JUMP.match(lines[j])
            if jump and jump[1] == label[1]:
                if VECTOR.search("\n".join(lines[i:j])): starts.append(i)
                break
    for i in reversed(starts): lines.insert(i, f"  .p2align {bytes.bit_length() - 1}")
    print(f"aligned {len(starts)} loops to {bytes}", file=sys.stderr)
    return "\n".join(lines)
# The end of the inner loop of an edit distance: a jump out, reloads, and a jump back.
BOTTOM = re.compile(r"  jge (\.Lblock_\w+)\n(\.Lblock_\w+):\n((?:  mov \w+, qword ptr \[rsp \+ \d+\]\n)+)  jmp (\.Lblock_\w+)\n(?=\1:)")
def change_bottom(text, change):
    def edit(m):
        leave, _, reloads, again = m.groups()
        if change == "late": return f"{reloads}  jl {again}\n"
        if change == "r9": return f"  jl {again}\n"
        return m[0].replace("  jmp", "  mov r9, qword ptr [rsp + 40]\n  jmp")
    text, count = BOTTOM.subn(edit, text)
    assert count == 1, count
    if change == "r9":  # the second name of rdi gets a register of its own
        start = text.index("  lea rdi, [rcx + 1]\n  cmp r8, r13\n"); end = text.index("  cmovge rax, rdi\n", start) + 19
        text = text[:start] + text[start:end].replace("rdi", "r9") + text[end:]
    return text
BOTTOMS = ("late", "r9", "reload")
CHANGES = {"nop": "  nop\n", "read": "  mov r11, qword ptr [rcx + r8*8 - 8]\n"}
def add_to_loop(text, line):
    """Puts one more instruction into the inner loop of back_one, in front of its comparison."""
    text, count = re.subn(r"(?m)^(?=  cmp \w+, 2000\n  jl )", lambda m: line, text)
    assert count == 1, count
    return text
def assembly(version, source):
    """The code of NAME, or for NAME@memory the same code with the long constants in memory."""
    compiler, _, change = version.partition("@")
    text = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", source], capture_output=True, text=True, check=True).stdout
    if change in BOTTOMS: return change_bottom(text, change)
    if change in CHANGES: return add_to_loop(text, CHANGES[change])
    if change.startswith("loops"): return align_vector_loops(text, int(change[5:]))
    if change == "memory":
        numbers = dict.fromkeys(LONG.findall(text))
        text = LONG.sub(lambda m: f"  imul qword ptr [rip + .Lnumber_{list(numbers).index(m[1])}]\n", text)
        if numbers:
            text += "\n  .section .rodata\n  .p2align 3\n" + "".join(f".Lnumber_{i}:\n  .quad {n}\n" for i, n in enumerate(numbers))
    return text
def link(version, file):
    """As `loonie build` of this version does it."""
    compiler = version.partition("@")[0]
    spec = importlib.util.spec_from_file_location("places", f"{compiler}/bench/places.py")
    places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
    command = places.link_loonie(f"{compiler}/build/loonie")
    subprocess.run([word.format(assembly=file + ".s", output=file) for word in command], check=True)
def run(command):
    child = subprocess.Popen(command, stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
def instructions(command):
    result = subprocess.run(["sudo", "perf", "stat", "-x,", "-e", "instructions:u,branch-misses:u", *command],
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    numbers = [line.split(",")[0] for line in result.stderr.splitlines() if ":u" in line]
    return [int(n) if n.isdigit() else 0 for n in numbers] or [0, 0]
examples = pathlib.Path(versions[0] + "/examples")
main = pathlib.Path(versions[0] + "/selfhost/main.loonie")
programs = {p.stem: (p, []) for p in sorted(pathlib.Path("exp").glob("*.loonie"))}
programs |= {"k_" + p.stem: (p, []) for p in sorted(pathlib.Path(versions[0] + "/bench/kinds").glob("*.loonie"))}
programs |= {n: (examples / f"{n}.loonie", []) for n in ("chess", "json", "lisp", "raytracer")}
programs["compiler"] = main, ["save-bytecode", str(main)]
if only: programs = {n: p for n, p in programs.items() if n.startswith(tuple(only[0]))}
raw, ratios = {}, {}
for name, (source, arguments) in programs.items():
    commands, sizes, texts = {}, {}, {}
    for version in versions:
        text = texts[version] = assembly(version, source)
        for place in PLACES:
            file = f"{name}-{version}-{place}"
            code = FUNCTION.sub(f"  .p2align 6\n  .space {place}\n" if place else "  .p2align 6\n", text)
            if "@" in version and version.partition("@")[2] not in (*CHANGES, *BOTTOMS): code = placed.place(code, version.partition("@")[2])
            open(file + ".s", "w").write(code)
            link(version, file)
            commands[version, place] = ["./" + file, *arguments]
        sizes[version] = int(subprocess.run(["size", f"{name}-{version}-0"], capture_output=True, text=True).stdout.split("\n")[1].split()[0])
    if len(set(texts.values())) == 1 and not measure_all:
        print(f"{name:14} the same code"); continue
    in_c = source.with_suffix(".c")
    if in_c.exists():
        for number, flags in enumerate((["-O2"], ["-O2", "-ffp-contract=off", "-DFLAT"], ["-O2", "-fno-vectorize", "-fno-slp-vectorize"])):
            file = f"{name}-c{number}"
            subprocess.run(["clang", *flags, in_c, "-o", file, "-lm"], check=True)
            commands[f"C {' '.join(flags)}", 0] = ["./" + file]
    repeat = max(1, round(60 / run(commands[versions[0], 0])[0]))
    times, outputs = {key: [] for key in commands}, set()
    for _ in range(9):
        for key, command in commands.items():
            total = 0
            for _ in range(repeat):
                taken, out = run(command)
                total += taken
                if not key[0].startswith("C "): outputs.add(out)
            times[key].append(total / repeat)
    assert len(outputs) == 1, name
    raw[name] = {f"{v}+{p}": t for (v, p), t in times.items()}
    m = {key: statistics.median(t) for key, t in times.items()}
    mean = {v: statistics.mean(m[v, p] for p in PLACES) for v in versions}
    counted = {v: instructions(commands[v, 0]) for v in versions}
    base = versions[0]
    line = f"{name:14} {mean[base]:8.2f} ms"
    for v in versions[1:]:
        ratio = mean[v] / mean[base]
        ratios.setdefault(v, []).append(ratio)
        apart = max(m[v, p] for p in PLACES) < min(m[base, p] for p in PLACES) or min(m[v, p] for p in PLACES) > max(m[base, p] for p in PLACES)
        spread = " ".join(f"{100 * (m[v, p] / m[base, p] - 1):+.1f}" for p in PLACES)
        line += f"   {v} {100 * (ratio - 1):+5.1f}%{'*' if apart else ' '} ({spread})  instr {100 * (counted[v][0] / max(counted[base][0], 1) - 1):+5.1f}%  size {100 * (sizes[v] / sizes[base] - 1):+.1f}%"
    for version, place in commands:
        if version.startswith("C "): line += f"   {version} {m[version, place]:.2f} ms, Loonie takes {mean[versions[-1]] / m[version, place]:.2f} times that"
    print(line, flush=True)
print("geometric mean", "  ".join(f"{v} {100 * (statistics.geometric_mean(r) - 1):+.2f}%" for v, r in ratios.items()))
print("RAW", json.dumps(raw))
