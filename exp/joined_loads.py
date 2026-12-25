"""arm64: what would vector loops gain if two neighbouring loads or stores of 16 bytes were one
instruction? Changes the assembly of the compiler as text.  Usage: joined_loads.py COMPILER"""
import json, os, pathlib, re, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
PAIR = re.compile(r"  (ldr|str) q(\d+), \[(x\d+), #(\d+)\]\n  \1 q(\d+), \[\3, #(\d+)\]\n")
def join(match, which=("ldr", "str")):
    op, a, base, at, b, next = match.groups()
    if op not in which: return match.group(0)
    if int(next) != int(at) + 16 or a == b: return match.group(0)
    return f"  {op[:2]}p q{a}, q{b}, [{base}, #{at}]\n"
programs = {p.stem: p for p in [*pathlib.Path("exp").glob("*.loonie"), pathlib.Path(compiler, "bench/matrix.loonie"), pathlib.Path(compiler, "bench/maximum.loonie"), pathlib.Path(compiler, "bench/spectral_norm.loonie")]}
commands = {}
for name, path in sorted(programs.items()):
    text = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", str(path)], capture_output=True, text=True).stdout
    joined = PAIR.sub(join, text)
    count = len(re.findall(r"  (?:ldp|stp) q", joined))
    if not count: continue
    print(f"{name}: {count} joined")
    for variant, code in (("as it is", text), ("joined", joined), ("loads", PAIR.sub(lambda m: join(m, ("ldr",)), text)), ("stores", PAIR.sub(lambda m: join(m, ("str",)), text))):
        for place in (0, 16, 32, 48):
            file = f"j-{name}-{variant[:3].strip()}-{place}"
            pathlib.Path(file + ".s").write_text(f"  .text\n  .space {place}\n" + code)
            subprocess.run(["clang++", file + ".s", f"{compiler}/build/libloonie_runtime.a", "-o", file, "-pthread"], check=True)
            commands[name, variant, place] = ["./" + file]
def run(command):
    child = subprocess.Popen(command, stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
times, outputs = {key: [] for key in commands}, {}
for _ in range(9):
    for key, command in commands.items():
        taken, out = run(command)
        times[key].append(taken)
        outputs.setdefault(key[0], set()).add(out)
assert all(len(o) == 1 for o in outputs.values())
for name in dict.fromkeys(key[0] for key in commands):
    a, *others = ([statistics.median(times[name, v, p]) for p in (0, 16, 32, 48)] for v in ("as it is", "joined", "loads", "stores"))
    print(f"{name:16} {statistics.mean(a):7.2f} ms" + "".join(f"  {v} {100 * (statistics.mean(b) / statistics.mean(a) - 1):+5.1f}%  ({' '.join(f'{100 * (y / x - 1):+.0f}' for x, y in zip(a, b))})" for v, b in zip(("joined", "loads", "stores"), others)))
print("RAW", json.dumps({"+".join(map(str, k)): t for k, t in times.items()}))
