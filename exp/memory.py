"""How much memory a program holds: the peak, and the middle of the last quarter of its run.
Usage: memory.py VERSION...  The first one is the base."""
import os, pathlib, statistics, subprocess, sys, time
versions = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()), flush=True)
base = versions[0]
main = f"{base}/selfhost/main.loonie"
programs = {n: (f"exp/memory/{n}.loonie", []) for n in ("memory_spike", "memory_service", "memory_texts")}
programs |= {n: (f"exp/{n}.loonie", []) for n in ("binary_trees", "push_rows", "matrix", "bench_sieve", "strings", "one")}
programs |= {n: (f"{base}/examples/{n}.loonie", []) for n in ("chess", "lisp", "json")}
programs["compiler"] = main, ["save-bytecode", main]
def watch(command):
    output = open("memory-output", "w+b")  # not a pipe: that is full after 64 KB
    child = subprocess.Popen(command, stdout=output)
    seen, peak, start = [], 0, time.perf_counter()
    while True:
        try: status = pathlib.Path(f"/proc/{child.pid}/status").read_text()
        except (FileNotFoundError, ProcessLookupError): break
        fields = dict(line.split(":", 1) for line in status.splitlines() if ":" in line)
        if "VmRSS" not in fields or fields["Name"].strip().startswith("python"):
            if fields["State"].strip().startswith("Z"): break
            continue
        seen.append(int(fields["VmRSS"].split()[0])); peak = max(peak, int(fields["VmHWM"].split()[0]))
        time.sleep(0.002)
    child.wait(); output.seek(0); out = output.read()
    assert child.returncode == 0, command
    taken = (time.perf_counter() - start) * 1000
    return peak / 1024, statistics.median(seen[len(seen) * 3 // 4:]) / 1024 if seen else 0, taken, out
for name, (source, arguments) in programs.items():
    line, outputs = f"{name:15}", set()
    for v in versions:
        subprocess.run([f"{v}/build/loonie", "build", source, "-o", "./p"], check=True)
        rows = [watch(["./p", *arguments]) for _ in range(5)]
        outputs |= {r[3] for r in rows}
        peak, late, taken = (statistics.median(r[i] for r in rows) for i in range(3))
        line += f" | {v:5} peak {peak:6.1f} MB, late {late:6.1f} MB, {taken:7.1f} ms"
    assert len(outputs) == 1, name
    print(line, flush=True)
