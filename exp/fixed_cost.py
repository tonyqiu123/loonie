"""What does a compiled program cost besides its own work? Ways to link it, and ways to get memory.
Usage: fixed_cost.py OLD NEW"""
import json, os, pathlib, statistics, subprocess, sys
old, new = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
pathlib.Path("one.loonie").write_text("print(1);\n")
pathlib.Path("one.c").write_text('#include <stdio.h>\nint main() { printf("%d\\n", 1); }\n')
sources = {"one": "one.loonie", "matrix": f"{old}/bench/matrix.loonie", "trees": f"{old}/bench/binary_trees.loonie", "strings": f"{old}/bench/strings.loonie"}
links = {"dynamic": [], "static": ["-static-libstdc++", "-static-libgcc"], "static-gc": ["-static-libstdc++", "-static-libgcc", "-Wl,--gc-sections"]}
memory = {"": {}, " arena": {"GLIBC_TUNABLES": "glibc.malloc.arena_max=1"}, " pad": {"GLIBC_TUNABLES": "glibc.malloc.top_pad=1048576"},
          " both": {"GLIBC_TUNABLES": "glibc.malloc.arena_max=1:glibc.malloc.top_pad=1048576"}}
programs = {}  # program -> way -> (command, environment)
for program, source in sources.items():
    ways = programs[program] = {}
    c = "one.c" if program == "one" else source.replace(".loonie", ".c")
    subprocess.run(["clang", "-O2", c, "-o", f"f-{program}-c", "-lm"], check=True)
    ways["C"] = f"./f-{program}-c", {}
    for name, compiler in (("old", old), ("new", new)):
        asm = f"f-{program}-{name}.s"
        text = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", source], capture_output=True, text=True, check=True).stdout
        pathlib.Path(asm).write_text(text)
        for link, flags in links.items():
            file = f"f-{program}-{name}-{link}"
            subprocess.run(["clang++", asm, f"{compiler}/build/libloonie_runtime.a", "-o", file, "-pthread", *flags], check=True)
            if program == "one": print(f"size {name} {link}: {os.path.getsize(file) >> 10} KB")
            for m, env in memory.items():
                if m and link != ("dynamic" if name == "old" else "static-gc"): continue
                ways[f"{name} {link}{m}"] = f"./{file}", env
def run(command, env):
    child = subprocess.Popen([command], stdout=subprocess.PIPE, env={**os.environ, **env})
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, usage.ru_minflt, out
raw = {}
for program, ways in programs.items():
    times, faults, outputs = {w: [] for w in ways}, {}, set()
    for _ in range(300 if program == "one" else 21):
        for way, (command, env) in ways.items():
            ms, faults[way], out = run(command, env)
            times[way].append(ms); outputs.add(out)
    assert len(outputs) == 1, (program, outputs)
    raw[program] = times
    print(f"--- {program}")
    for way, t in times.items():
        command, env = ways[way]
        calls = subprocess.run(["strace", "-f", "-c", "-o", "calls.txt", command], stdout=subprocess.DEVNULL, env={**os.environ, **env})
        counts = {l.split()[-1]: int(l.split()[3]) for l in open("calls.txt") if l.strip() and l.split()[0][0].isdigit() and l.split()[-1] != "total"}
        many = " ".join(f"{k} {counts[k]}" for k in ("brk", "mprotect", "mmap", "munmap", "madvise", "openat") if k in counts)
        print(f"{way:22} {statistics.median(t):8.3f} ms  mean {statistics.mean(t):8.3f}  {faults[way]:5} faults  {many}")
print("RAW " + json.dumps(raw))
