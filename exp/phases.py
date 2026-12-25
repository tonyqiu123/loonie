"""When the collector runs depends on the first limit, and with that how much is alive each time.
This changes the first limit in 16 steps, so that a program that is lucky once does not count.
The runtime has to be built with exp/first_limit.py.  Usage: phases.py VERSION..."""
import json, os, pathlib, statistics, subprocess, sys
versions = sys.argv[1:]
root = pathlib.Path(versions[0])
main = root / "selfhost/main.loonie"
programs = {n: (root / f"examples/{n}.loonie", []) for n in ("lisp", "json", "chess")}
programs["compiler"] = main, ["save-bytecode", str(main)]
programs |= {n: (pathlib.Path(f"exp/{n}.loonie"), []) for n in ("binary_trees", "matrix_exact", "matrix", "int_dot")}
raw = {}
for name, (source, arguments) in programs.items():
    for v in versions: subprocess.run([f"{v}/build/loonie", "build", source, "-o", f"p-{name}-{v}"], check=True)
    times, outputs = {}, set()
    for _ in range(5):
        for step in range(16):
            for v in versions:
                child = subprocess.Popen([f"./p-{name}-{v}", *arguments], stdout=subprocess.PIPE, env=os.environ | {"FIRST_LIMIT": str(step * 65536)})
                outputs.add(child.stdout.read())
                _, status, usage = os.wait4(child.pid, 0); child.returncode = status
                assert status == 0
                times.setdefault((v, step), []).append((usage.ru_utime + usage.ru_stime) * 1000)
    assert len(outputs) == 1, name
    m = {key: statistics.median(t) for key, t in times.items()}
    raw[name] = {f"{v}|{s}": t for (v, s), t in times.items()}
    line = f"{name:14}"
    for v in versions:
        each = [m[v, s] for s in range(16)]
        mean = statistics.mean(each); first = first if v != versions[0] else mean
        line += f"  {v} {mean:7.2f} ms ({min(each):.2f} to {max(each):.2f}) {100 * (mean / first - 1):+5.1f}%"
    print(line, flush=True)
print("RAW", json.dumps(raw))
