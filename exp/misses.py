"""Counts what recursive programs do.  Usage: misses.py VERSION..."""
import re, subprocess, sys
versions = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
for program in ("ninety_one", "tak", "ackermann", "halves"):
    for v in versions:
        subprocess.run([f"{v}/build/loonie", "build", f"exp/{program}.loonie", "-o", "counted"], check=True)
        out = subprocess.run(["sudo", "perf", "stat", "-x,", "-r", "5", "-e", "cycles:u,instructions:u,branches:u,branch-misses:u", "./counted"], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
        row = [(line.split(",")[2], line.split(",")[0]) for line in out.splitlines() if line.count(",") > 3]
        print(f"{program:12} {v:8} " + "  ".join(f"{e} {int(n) / 1e6:.2f}M" if n.isdigit() else f"{e} ?" for e, n in row))
