"""What does it cost to start a compiled program? Usage: startup.py COMPILER"""
import os, pathlib, re, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
pathlib.Path("one.loonie").write_text("print(1);\n")
pathlib.Path("one.c").write_text('#include <stdio.h>\nint main() { printf("%d\\n", 1); }\n')
pathlib.Path("one.cpp").write_text('#include <iostream>\nint main() { std::cout << 1 << "\\n"; }\n')
asm = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", "one.loonie"], capture_output=True, text=True, check=True).stdout
pathlib.Path("one.s").write_text(asm)
library = f"{compiler}/build/libloonie_runtime.a"
builds = {
    "c": ["clang", "-O2", "one.c"],
    "c++": ["clang++", "-O2", "one.cpp"],
    "loonie": ["clang++", "one.s", library, "-pthread"],
    "gc-sections": ["clang++", "one.s", library, "-pthread", "-Wl,--gc-sections,--as-needed"],
    "static c++": ["clang++", "one.s", library, "-pthread", "-static-libstdc++", "-static-libgcc"],
    "static": ["clang++", "one.s", library, "-pthread", "-static"],
    "static-pie": ["clang++", "one.s", library, "-pthread", "-static-pie"],
}
commands = {}
for name, command in builds.items():
    file = "one-" + re.sub(r"\W", "", name)
    done = subprocess.run([*command, "-o", file], capture_output=True, text=True)
    if done.returncode: print(name, "does not link:", done.stderr[:300].replace("\n", " ")); continue
    commands[name] = "./" + file
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0 and out == b"1\n", (command, out)
    return usage.ru_utime * 1000, usage.ru_stime * 1000
times = {name: [] for name in commands}
for _ in range(300):
    for name, command in commands.items(): times[name].append(run(command))
for name, t in times.items():
    row = []
    for event in ("page-faults", "cycles:u", "cycles:k", "instructions:u"):
        out = subprocess.run(["sudo", "perf", "stat", "-x,", "-r", "50", "-e", event, commands[name]], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
        count = next((line.split(",")[0] for line in out.splitlines() if "," in line), "?")
        row.append(f"{event} {float(count):.0f}" if re.fullmatch(r"[\d.]+", count) else f"{event} ?")
    print(f"{name:12} {statistics.mean(u + s for u, s in t):6.3f} ms (median {statistics.median(u + s for u, s in t):.3f})  size {os.path.getsize(commands[name]) >> 10} KB  " + "  ".join(row))
