"""Programs of many kinds in Loonie and C with the same algorithm: how far apart are they?  Every one is built at
four places in memory, in both languages.  Usage: kinds.py COMPILER [NAME...]"""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
compiler, *only = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
spec = importlib.util.spec_from_file_location("places", f"{compiler}/bench/places.py")
places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
link = places.link_loonie(f"{compiler}/build/loonie")
FUNCTION = re.compile(r"^  \.p2align 6\n(?=_?loonie_fn_)", re.M)
C_FUNCTION = re.compile(r"^(?=[a-z]\w*:)", re.M)
PLACES = (0, 16, 32, 48)
FLAGS = {"C": ["-O2"], "C without vectors": ["-O2", "-fno-vectorize", "-fno-slp-vectorize"]}
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
def count(command):
    out = subprocess.run(["sudo", "perf", "stat", "-x,", "-e", "instructions:u,branch-misses:u", command], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
    n = [line.split(",")[0] for line in out.splitlines() if ":u" in line]
    return " / ".join(f"{int(x) / 1e6:.1f}" if x.isdigit() else "?" for x in n)
raw = {}
for source in sorted(pathlib.Path("exp/kinds").glob("*.loonie")):
    name = source.stem
    if only and name not in only: continue
    commands = {}
    text = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", source], capture_output=True, text=True, check=True).stdout
    for place in PLACES:
        file = f"k-{name}-{place}"
        open(file + ".s", "w").write(FUNCTION.sub(f"  .p2align 6\n  .space {place}\n" if place else "  .p2align 6\n", text))
        subprocess.run([word.format(assembly=file + ".s", output=file) for word in link], check=True)
        commands["Loonie", place] = "./" + file
    for version, flags in FLAGS.items():
        code = subprocess.run(["clang", *flags, "-S", source.with_suffix(".c"), "-o", "-"], capture_output=True, text=True, check=True).stdout
        for place in PLACES:
            file = f"k-{name}-c{len(flags)}-{place}"
            open(file + ".s", "w").write(C_FUNCTION.sub(f"  .p2align 6\n  .space {place}\n" if place else "  .p2align 6\n", code))
            subprocess.run(["clang", file + ".s", "-lm", "-o", file], check=True)
            commands[version, place] = "./" + file
    repeat = max(1, round(60 / run(commands["Loonie", 0])[0]))
    times, outputs = {key: [] for key in commands}, set()
    for _ in range(7):
        for key, command in commands.items():
            total = 0
            for _ in range(repeat):
                taken, out = run(command); total += taken; outputs.add(out)
            times[key].append(total / repeat)
    assert len(outputs) == 1, (name, outputs)
    raw[name] = {f"{v}+{p}": t for (v, p), t in times.items()}
    m = {key: statistics.median(t) for key, t in times.items()}
    mean = {v: statistics.mean(m[v, p] for p in PLACES) for v in ("Loonie", *FLAGS)}
    ratios = [mean["Loonie"] / mean[v] for v in FLAGS]
    print(f"{name:15} {mean['Loonie']:8.2f} ms   C {mean['C']:8.2f}  {ratios[0]:5.2f} times   without vectors {mean['C without vectors']:8.2f}  {ratios[1]:5.2f} times"
          f"   M instructions / M wrong branches: {count(commands['Loonie', 0])}, C {count(commands['C', 0])}", flush=True)
print("RAW", json.dumps(raw))
