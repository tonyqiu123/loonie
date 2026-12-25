"""How long does the compiler take for a small program and for a large one, in user time?  The
assembler and the linker are not part of it.  Usage: build_time.py VERSION..."""
import os, statistics, subprocess, sys
for source in ("exp/one.loonie", "base/examples/chess.loonie", "base/selfhost/main.loonie"):
    times = {v: [] for v in sys.argv[1:]}
    for _ in range(15):
        for v, t in times.items():
            child = subprocess.Popen([f"{v}/build/loonie", "--dump-asm", source], stdout=subprocess.DEVNULL)
            _, status, usage = os.wait4(child.pid, 0); child.returncode = status
            assert status == 0
            t.append((usage.ru_utime + usage.ru_stime) * 1000)
    m = {v: statistics.median(t) for v, t in times.items()}
    first = next(iter(m.values()))
    print(f"compile {source}: " + "  ".join(f"{v} {t:.1f} ms ({100 * (t / first - 1):+.1f}%)" for v, t in m.items()))
