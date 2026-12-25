"""Times small loops over arrays and texts of every length from 0 to 40, at four places in memory.
Usage: lengths.py VERSION... (the first one is the base). Prints the change of the mean, and all
times as JSON."""
import json, os, pathlib, re, statistics, subprocess, sys
versions = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
FUNCTION = re.compile(r"^  \.p2align 6\n(?=_?loonie_fn_)", re.M)
PLACES = (0, 16, 32, 48)
LENGTHS = (*range(0, 34), 36, 38, 40)
def run(command):
    child = subprocess.Popen(command, stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
def assembly(version, source):
    """The code of NAME. For NAME@scalar, without the passes that do several rounds at once."""
    compiler, _, change = version.partition("@")
    without = ["--disable-pass", "vector-loops", "--disable-pass", "count-bytes"] if change else []
    return subprocess.run([f"{compiler}/build/loonie", "--dump-asm", *without, source], capture_output=True, text=True, check=True).stdout
raw = {}
for source in sorted(pathlib.Path("exp/lengths").glob("*.loonie")):
    name = source.stem
    for version in versions:
        text = assembly(version, source)
        for place in PLACES:
            file = f"{name}-{version}-{place}"
            open(file + ".s", "w").write(FUNCTION.sub(f"  .p2align 6\n  .space {place}\n", text))
            subprocess.run(["clang++", file + ".s", f"{version.partition('@')[0]}/build/libloonie_runtime.a", "-o", file, "-pthread"], check=True)
    for length in LENGTHS:
        times, outputs = {}, set()
        for _ in range(5):
            for version in versions:
                for place in PLACES:
                    taken, out = run([f"./{name}-{version}-{place}", str(length)])
                    times.setdefault(f"{version}+{place}", []).append(taken)
                    outputs.add(out)
        assert len(outputs) == 1, (name, length)
        raw[f"{name} {length}"] = times
        m = {key: statistics.median(t) for key, t in times.items()}
        base = [m[f"{versions[0]}+{p}"] for p in PLACES]
        line = f"{name:8} {length:3} {statistics.mean(base):8.2f} ms"
        for version in versions[1:]:
            now = [m[f"{version}+{p}"] for p in PLACES]
            spread = " ".join(f"{100 * (n / b - 1):+.0f}" for n, b in zip(now, base))
            line += f"   {version} {100 * (statistics.mean(now) / statistics.mean(base) - 1):+6.1f}% ({spread})"
        print(line, flush=True)
print("RAW", json.dumps(raw))
