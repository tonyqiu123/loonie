"""int_ten runs its vector loop only once per round of the outer one. On an EPYC 9V74 it takes 17% longer if
12 to 44 bytes of nops stand in front of that loop, although the loops are at the same places. Is it the nops?
Everything stays where it is here, but some of the filler is behind an unconditional jump, where nobody runs it.
Usage: fillers.py COMPILER"""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()), flush=True)
spec = importlib.util.spec_from_file_location("places", f"{compiler}/bench/places.py")
places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
link = places.link_loonie(f"{compiler}/build/loonie")
LONG = {1: "nop", 2: "xchg ax, ax", 3: "nop dword ptr [rax]", 4: "nop dword ptr [rax + 8]", 5: "nop dword ptr [rax + rax + 8]", 6: "nop word ptr [rax + rax + 8]", 7: "nop dword ptr [rax + 512]", 8: "nop dword ptr [rax + rax + 512]", 9: "nop word ptr [rax + rax + 512]"}
def fill(kind, n):
    if kind == "assembler": return [f"  .nops {n}"] if n else []
    if kind == "short": return ["  nop"] * n
    if kind == "threes": return ["  " + LONG[3]] * (n // 3) + ["  nop"] * (n % 3)
    if kind == "eights": return ["  " + LONG[8]] * (n // 8) + (["  " + LONG[n % 8]] if n % 8 else [])
    if kind == "jump": return ["  jmp .Lover", f"  .space {n - 2}, 0x90", ".Lover:"] if n >= 4 else ["  nop"] * n
def program(name, kind, n):
    text = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", f"exp/{name}.loonie"], capture_output=True, text=True, check=True).stdout
    lines = text.split("\n")
    first = next(i for i, l in enumerate(lines) if "paddq" in l or "movupd xmm4" in l)
    head = max(i for i in range(first) if lines[i].endswith(":"))          # of the vector loop
    jump = max(i for i in range(head) if lines[i].startswith("  jmp"))     # before it
    between = [l for l in lines[jump + 1:head] if not l.startswith("  .p2align") and l.strip() != "nop"]
    assert not any(l.startswith("  .") for l in between), between
    # The loop starts with a line: what is between, then N bytes of filler, end at a multiple of 64.
    lines[jump + 1:head] = ["  .p2align 6", "  .space 128 - ((.Lthere - .Lhere) + %d), 0x90" % n, ".Lhere:", *between, ".Lthere:", *fill(kind, n)]
    return "\n".join(lines)
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
for name in ("int_ten", "int_twenty"):
    commands, where = {}, set()
    for kind in ("assembler", "short", "threes", "eights", "jump"):
        for n in (0, 4, 8, 12, 16, 20, 28, 36, 44):
            file = f"f-{name}-{kind}-{n}"
            pathlib.Path(file + ".s").write_text(program(name, kind, n))
            subprocess.run([word.format(assembly=file + ".s", output=file) for word in link], check=True)
            commands[kind, n] = "./" + file
    shown = subprocess.run(["objdump", "-d", "-M", "intel", "--no-show-raw-insn", f"f-{name}-assembler-44"], capture_output=True, text=True).stdout.split("\n")
    at = next(i for i, l in enumerate(shown) if "paddq" in l)
    print("\n".join(shown[at - 24:at + 12]))
    times, outputs = {k: [] for k in commands}, set()
    for _ in range(9):
        for key, command in commands.items():
            taken, out = run(command); times[key].append(taken); outputs.add(out)
    assert len(outputs) == 1
    for kind in dict.fromkeys(k for k, _ in commands):
        print(f"FILL {name:10} {kind:10}", " ".join(f"{n}: {statistics.median(t):6.2f} " for (k, n), t in times.items() if k == kind), flush=True)
