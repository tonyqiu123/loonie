"""How long does `loonie build` take?  Usage: build_time.py VERSION..."""
import os, statistics, subprocess, sys, time
times = {v: [] for v in sys.argv[1:]}
for _ in range(40):
    for v, t in times.items():
        start = time.perf_counter()
        subprocess.run([f"{v}/build/loonie", "build", "exp/one.loonie", "-o", "built"], check=True)
        t.append((time.perf_counter() - start) * 1000)
for v, t in times.items(): print(f"build {v}: {statistics.median(t):.1f} ms, file {os.path.getsize('built') >> 10} KB (the last)")
print(subprocess.run("file built; ldd built; strace -f -c ./built 2>&1 | head -20", shell=True, capture_output=True, text=True).stdout)
