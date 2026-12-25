"""Why is fib slower than C on some processors? Changes one thing at a time in its assembly.
Usage: fib_variants.py COMPILER"""
import json, os, pathlib, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
base = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", f"{compiler}/bench/fib.loonie"], capture_output=True, text=True, check=True).stdout
def change(text, *pairs):
    for old, new in pairs:
        assert text.count(old) == 1, (text.count(old), old)
        text = text.replace(old, new)
    return text
start, end = base.index("loonie_fn_0_fib:"), base.index("  ret\n", base.index("leave", base.index("loonie_fn_0_fib:"))) + 6
fib = base[start:end]
print(fib)
ENTER = """  push rbp
  mov rbp, rsp
  sub rsp, 32
  mov qword ptr [rsp + 0], rbx
  mov qword ptr [rsp + 8], r12
  mov qword ptr [rsp + 16], r13
"""
LEAVE = """  mov rbx, qword ptr [rsp + 0]
  mov r12, qword ptr [rsp + 8]
  mov r13, qword ptr [rsp + 16]
  leave
  ret
"""
PUSH = "  push rbp\n  mov rbp, rsp\n  push rbx\n  push r12\n  push r13\n  sub rsp, 8\n"
POP = "  add rsp, 8\n  pop r13\n  pop r12\n  pop rbx\n  pop rbp\n  ret\n"
fib = fib.replace("leave \n", "leave\n").replace("ret \n", "ret\n")
variants = {
    "as it is": fib,
    "pop rbp": change(fib, (LEAVE, LEAVE.replace("  leave\n", "  mov rsp, rbp\n  pop rbp\n"))),
    "add rsp": change(fib, (LEAVE, LEAVE.replace("  leave\n", "  add rsp, 32\n  pop rbp\n"))),
    "push": change(fib, (ENTER, PUSH), (LEAVE, LEAVE.replace("rsp + 0]", "rbp - 8]").replace("rsp + 8]", "rbp - 16]").replace("rsp + 16]", "rbp - 24]"))),
    "push and pop": change(fib, (ENTER, PUSH), (LEAVE, POP)),
    "no rbp": change(fib, (ENTER, "  push rbx\n  push r12\n  push r13\n"), (LEAVE, "  pop r13\n  pop r12\n  pop rbx\n  ret\n")),
}
FLAGS = {"clang": ["clang", "-O2"], "clang, frame": ["clang", "-O2", "-fno-omit-frame-pointer"], "gcc": ["gcc", "-O2"]}
commands = {}
for number, (name, text) in enumerate(variants.items()):
    for place in (0, 16, 32, 48):
        file = f"fib-{number}-{place}"
        whole = base[:start] + f"  .space {place}\n" + text + base[end:]
        open(file + ".s", "w").write(whole)
        subprocess.run(["clang++", file + ".s", f"{compiler}/build/libloonie_runtime.a", "-o", file, "-pthread"], check=True)
        commands[name, place] = ["./" + file]
for number, (name, flags) in enumerate(FLAGS.items()):
    subprocess.run([*flags, f"{compiler}/bench/fib.c", "-o", f"fib-c{number}"], check=True)
    commands[name, 0] = [f"./fib-c{number}"]
def run(command):
    child = subprocess.Popen(command, stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, out
times, outputs = {key: [] for key in commands}, set()
for _ in range(15):
    for key, command in commands.items():
        taken, out = run(command)
        times[key].append(taken)
        outputs.add(out)
assert len(outputs) == 1
EVENTS = "instructions:u,cycles:u,branch-misses:u,branches:u"
for name in dict.fromkeys(name for name, _ in commands):
    m = [statistics.median(t) for (n, _), t in times.items() if n == name]
    counted = subprocess.run(["sudo", "perf", "stat", "-x,", "-e", EVENTS, *commands[name, 0]], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
    numbers = [line.split(",")[0] for line in counted.splitlines() if ":u" in line]
    print(f"{name:14} {statistics.mean(m):7.2f} ms  ({' '.join(f'{x:.1f}' for x in m)})   " + "  ".join(f"{e[:-2]} {int(n) / 1e6:.1f}M" if n.isdigit() else f"{e[:-2]} ?" for e, n in zip(EVENTS.split(","), numbers)))
print("RAW", json.dumps({f"{n}+{p}": t for (n, p), t in times.items()}))
