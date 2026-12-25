"""Where the time of the programs that push goes: in the program or in the system, with how many
page faults and calls for memory. Each program at four places in memory."""
import os, resource, statistics, subprocess, sys, re, time
versions = sys.argv[1:]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
FUNCTION = re.compile(r"^  \.p2align 6\n(?=_?loonie_fn_)", re.M)
SETTINGS = {
    "as it is": "",
    "never trim": "glibc.malloc.trim_threshold=1073741824",
    "trim off, 16 MB steps": "glibc.malloc.trim_threshold=1073741824:glibc.malloc.top_pad=16777216",
}
def run(file, tunables):
    env = dict(os.environ, GLIBC_TUNABLES=tunables) if tunables else dict(os.environ)
    before = resource.getrusage(resource.RUSAGE_CHILDREN); start = time.perf_counter()
    out = subprocess.run([file], env=env, capture_output=True, text=True, check=True).stdout
    wall = time.perf_counter() - start; after = resource.getrusage(resource.RUSAGE_CHILDREN)
    return (1000 * wall, 1000 * (after.ru_utime - before.ru_utime), 1000 * (after.ru_stime - before.ru_stime), after.ru_minflt - before.ru_minflt), out
for program in ("push_rows", "push_filter", "push_stack", "matrix"):
    outputs = set()
    for version in versions:
        text = subprocess.run([f"{version}/build/loonie", "--dump-asm", f"exp/{program}.loonie"], capture_output=True, text=True, check=True).stdout
        files = []
        for place in (0, 16, 32, 48):
            name = f"{program}_{version}_{place}"
            open(name + ".s", "w").write(FUNCTION.sub(f"  .p2align 6\n  .skip {place}, 0x90\n" if os.uname().machine == "x86_64" else f"  .p2align 6\n  .skip {place}\n", text))
            subprocess.run(["clang++", "-o", name, name + ".s", f"{version}/build/libloonie_runtime.a", "-lpthread", "-lm"], check=True)
            files.append("./" + name)
        for setting, tunables in SETTINGS.items():
            means = []
            for file in files:
                results = []
                for _ in range(9):
                    numbers, out = run(file, tunables); results.append(numbers); outputs.add(out)
                means.append([statistics.median(r[i] for r in results) for i in range(4)])
            wall, user, system, faults = (statistics.mean(m[i] for m in means) for i in range(4))
            print(f"{program:12} {version:10} {setting:22} {wall:7.2f} ms wall {user:7.2f} user {system:7.2f} system {faults:8.0f} faults   places {' '.join(f'{m[0]:.1f}' for m in means)}")
        calls = subprocess.run(["strace", "-f", "-c", "-e", "trace=brk,mmap,munmap,madvise", files[0]], capture_output=True, text=True).stderr
        print("   calls:", ", ".join(f"{l.split()[-1]} {l.split()[3]}" for l in calls.splitlines() if l.split() and l.split()[-1] in ("brk", "mmap", "munmap", "madvise")))
    print(program, "same output" if len(outputs) == 1 else "OUTPUTS DIFFER")
