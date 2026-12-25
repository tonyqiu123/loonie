"""Recursive programs against C, compiled by two compilers. Every program at four places in memory.
Usage: recursion_c.py VERSION..."""
import json, os, pathlib, re, statistics, subprocess, sys
versions = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
PLACES = (0, 16, 32, 48)
commands = {}
def build(name, text, place, flags):
    file = "program-" + re.sub(r"\W", "", f"{name}{place}")
    pathlib.Path(file + ".s").write_text(text)
    subprocess.run(["clang++", file + ".s", *flags, "-o", file], check=True)
    commands[name, place] = ["./" + file]
for program in ("fib", "binary_trees"):
    for v in versions:
        text = subprocess.run([f"{v}/build/loonie", "--dump-asm", f"{v}/bench/{program}.loonie"], capture_output=True, text=True, check=True).stdout
        for place in PLACES:
            build(f"{program} {v}", f"  .text\n  .space {place}\n" + text, place, [f"{v}/build/libloonie_runtime.a", "-pthread"])
    for compiler in ("clang -O2", "gcc -O2", "gcc -O3"):
        text = subprocess.run([*compiler.split(), "-S", "-fno-pie", f"{versions[0]}/bench/{program}.c", "-o", "-"], capture_output=True, text=True, check=True).stdout
        for place in PLACES:
            build(f"{program} {compiler}", f"  .text\n  .space {place}\n" + text, place, ["-no-pie", "-lm"])
def run(command):
    child = subprocess.Popen(command, stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
times, outputs = {key: [] for key in commands}, {}
for _ in range(11):
    for key, command in commands.items():
        taken, out = run(command)
        times[key].append(taken)
        outputs.setdefault(key[0].split()[0], set()).add(out)
assert all(len(o) == 1 for o in outputs.values()), outputs
for name in dict.fromkeys(name for name, _ in commands):
    m = [statistics.median(t) for (n, _), t in times.items() if n == name]
    print(f"{name:24} {statistics.mean(m):7.2f} ms  ({' '.join(f'{x:.1f}' for x in m)})")
print("RAW", json.dumps({f"{n}+{p}": t for (n, p), t in times.items()}))
