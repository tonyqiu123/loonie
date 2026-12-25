"""matrix with 1, 6, 30 and 60 products: what does one more take, and what does the rest take?
Each program at four places in memory.  Usage: rounds.py VERSION..."""
import importlib.util, json, os, pathlib, statistics, subprocess, sys
versions = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
ROUNDS = (1, 6, 30, 60)
def once(text, old, new):
    assert text.count(old) == 1, (text.count(old), old)
    return text.replace(old, new)
def module(version):
    spec = importlib.util.spec_from_file_location("places_" + version, f"{version}/bench/places.py")
    places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)
    return places
newest = module(versions[-1])
programs = {}
for version in versions:
    source = pathlib.Path(version, "bench/matrix.loonie").read_text()
    for n in ROUNDS:
        # The program reads rows 1 to 6 of the products, whatever the number of rounds.
        text = once(source, "for round in 0..6 {", f"for round in 0..{n} {{")
        pathlib.Path("r.loonie").write_text(text)
        asm = subprocess.run([f"{version}/build/loonie", "--dump-asm", "r.loonie"], capture_output=True, text=True, check=True).stdout
        programs[version, n] = newest.build(asm, module(version).link_loonie(f"{version}/build/loonie"), f"r-{version}-{n}", move_functions=True)
c = pathlib.Path(versions[-1], "bench/matrix.c").read_text()
kinds = {"C": c, "C never frees": once(c, "free(matrix[i])", "(void)0")}
for kind, text in kinds.items():
    for n in ROUNDS:
        pathlib.Path("r.c").write_text(once(text, "round < 6", f"round < {n}"))
        asm = subprocess.run(["clang", "-O2", "-S", "r.c", "-o", "-"], capture_output=True, text=True, check=True).stdout
        programs[kind, n] = newest.build(asm, ["clang", "{assembly}", "-o", "{output}", "-lm"], f"r-{kind.replace(' ', '')}-{n}")
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return usage.ru_utime * 1000, usage.ru_stime * 1000, usage.ru_minflt, out
raw, outputs = {}, {}
for _ in range(11):
    for (who, n), files in programs.items():
        for place, file in enumerate(files):
            user, system, faults, out = run("./" + file)
            raw.setdefault(f"{who}|{n}|{place}", []).append((user, system, faults))
            # C prints 17 digits and Loonie the shortest text, so compare the numbers.
            assert outputs.setdefault(n, float(out)) == float(out), (who, n)
def mean(who, n, part=lambda t: t[0] + t[1]):
    return statistics.mean(statistics.median(map(part, raw[f"{who}|{n}|{p}"])) for p in range(4))
for who in dict.fromkeys(w for w, _ in programs):
    each = (mean(who, 60) - mean(who, 30)) / 30
    each_c = (mean("C", 60) - mean("C", 30)) / 30
    print(f"{who:14} " + "  ".join(f"{n}: {mean(who, n):7.2f} ms (system {mean(who, n, lambda t: t[1]):5.2f}, {mean(who, n, lambda t: t[2]):5.0f} faults)" for n in ROUNDS))
    print(f"{'':14} one more round {each:.3f} ms = {each / each_c:.3f} of C, the rest at 6 rounds {mean(who, 6) - 6 * each:.2f} ms")
print("RAW " + json.dumps(raw))
