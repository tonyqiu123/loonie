"""Page faults, the most memory in use, and user and system time.  Usage: resident.py VERSION..."""
import os, statistics, subprocess, sys
for name in ("one", "binary_trees", "list", "strings", "bench_matrix", "keywords", "bench_sieve", "hash"):
    for version in sys.argv[1:]:
        text = subprocess.run([f"{version}/build/loonie", "--dump-asm", f"exp/{name}.loonie"], capture_output=True, text=True, check=True).stdout
        open("p.s", "w").write(text)
        subprocess.run(["clang++", "p.s", f"{version}/build/libloonie_runtime.a", "-o", "p", "-pthread", "-static-libstdc++", "-static-libgcc", "-Wl,--gc-sections"], check=True)
        rows = []
        for _ in range(15):
            child = subprocess.Popen(["./p"], stdout=subprocess.DEVNULL)
            _, status, u = os.wait4(child.pid, 0)
            child.returncode = status
            assert status == 0, name
            rows.append((u.ru_utime * 1000, u.ru_stime * 1000, u.ru_minflt, u.ru_maxrss))
        m = [statistics.median(c) for c in zip(*rows)]
        print(f"{name:14} {version:8} user {m[0]:7.2f} ms  system {m[1]:6.2f} ms  {m[2]:6.0f} faults  {m[3] / 1024:6.1f} MB")
