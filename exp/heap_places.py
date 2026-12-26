"""Is a pass slow, or did it only move the objects? Every program with and without the pass, and with 0 to 40
other small arrays on the heap in front of its own objects.  Usage: heap_places.py COMPILER PASS PROGRAM..."""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
compiler, pass_name, *names = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
spec = importlib.util.spec_from_file_location("places", f"{compiler}/bench/places.py")
places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
link = places.link_loonie(f"{compiler}/build/loonie")
SHIFTS = (0, 1, 2, 3, 5, 8, 13, 21, 40)
front = """let shifted: [[int]] = [];
for n in 0..%d { let row: [int] = []; for j in 0..n %% 9 { push(row, j); } push(shifted, row); }
"""
behind = "\nif len(shifted) == 999 { print(shifted); }\n"
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
def count(event, command):
    out = subprocess.run(["sudo", "perf", "stat", "-x,", "-r", "3", "-e", event, command], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
    n = next((line.split(",")[0] for line in out.splitlines() if "," in line), "?")
    return float(n) / 1e6 if re.fullmatch(r"[\d.]+", n) else -1
for name in names:
    source = pathlib.Path(compiler, "examples", f"{name}.loonie").read_text()
    commands = {}
    for shift in SHIFTS:
        file = f"h-{name}-{shift}"
        pathlib.Path(file + ".loonie").write_text(front % shift + source + behind)
        for flags, version in ((["--no-pass", pass_name], "without"), ([], "with")):
            text = subprocess.run([f"{compiler}/build/loonie", *flags, "--dump-asm", file + ".loonie"], capture_output=True, text=True, check=True).stdout
            pathlib.Path(f"{file}-{version}.s").write_text(text)
            subprocess.run([word.format(assembly=f"{file}-{version}.s", output=f"{file}-{version}") for word in link], check=True)
            commands[version, shift] = f"./{file}-{version}"
    times, outputs = {key: [] for key in commands}, set()
    for _ in range(11):
        for key, command in commands.items():
            taken, out = run(command); times[key].append(taken); outputs.add(out)
    assert len(outputs) == 1, name
    m = {key: statistics.median(t) for key, t in times.items()}
    print(f"{name}  arrays in front:   " + " ".join(f"{s:7}" for s in SHIFTS) + "     mean")
    for version in ("without", "with"):
        print(f"   {version:8} ms         " + " ".join(f"{m[version, s]:7.2f}" for s in SHIFTS) + f"  {statistics.mean(m[version, s] for s in SHIFTS):7.2f}")
    print("   with against without " + " ".join(f"{100 * (m['with', s] / m['without', s] - 1):+6.1f}%" for s in SHIFTS) + f"  {100 * (sum(m['with', s] for s in SHIFTS) / sum(m['without', s] for s in SHIFTS) - 1):+6.1f}%")
    for event in ("instructions:u", "branch-misses:u", "L1-dcache-load-misses:u", "cycles:u"):
        for version in ("without", "with"):
            print(f"   {version:8} {event:24}" + " ".join(f"{count(event, commands[version, s]):7.2f}" for s in SHIFTS))
