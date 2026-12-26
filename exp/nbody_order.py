"""The inner loop of nbody on arm64 with its instructions in other orders. Usage: nbody_order.py COMPILER"""
import os, pathlib, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
# As Loonie writes it. Each line has a name, so that an order is a list of names.
LOOP = """
body  ldr x7, [x1, x6, lsl #3]
lxy   ldr q4, [x7, #16]
dxy   fsub v4.2d, v1.2d, v4.2d
lz    ldr d5, [x7, #32]
dz    fsub d5, d2, d5
sxy   fmul v6.2d, v4.2d, v4.2d
add1  faddp d6, v6.2d
sz    fmul d7, d5, d5
add2  fadd d6, d6, d7
sqrt  fsqrt d7, d6
cube  fmul d6, d6, d7
div   fdiv d6, d0, d6
lav   ldur q7, [x5, #40]
lbm   ldr d16, [x7, #64]
axy1  fmul v17.2d, v4.2d, v16.d[0]
axy2  fmul v17.2d, v17.2d, v6.d[0]
axy3  fsub v7.2d, v7.2d, v17.2d
sav   stur q7, [x5, #40]
lavz  ldr d7, [x5, #56]
az1   fmul d16, d5, d16
az2   fmul d16, d6, d16
az3   fsub d7, d7, d16
savz  str d7, [x5, #56]
lbv   ldur q7, [x7, #40]
bxy1  fmul v4.2d, v4.2d, v3.d[0]
bxy2  fmul v4.2d, v4.2d, v6.d[0]
bxy3  fadd v4.2d, v7.2d, v4.2d
sbv   stur q4, [x7, #40]
lbvz  ldr d4, [x7, #56]
bz1   fmul d5, d5, d3
bz2   fmul d5, d6, d5
bz3   fadd d4, d4, d5
sbvz  str d4, [x7, #56]
""".strip().split("\n")
code = {line.split()[0]: "  " + line.split(None, 1)[1] for line in LOOP}
names = list(code)
# The same with a register of its own for every value, so that every order is right.
own = dict(code)
own.update({
    "sxy": "  fmul v20.2d, v4.2d, v4.2d", "add1": "  faddp d20, v20.2d", "sz": "  fmul d21, d5, d5",
    "add2": "  fadd d20, d20, d21", "sqrt": "  fsqrt d21, d20", "cube": "  fmul d20, d20, d21", "div": "  fdiv d6, d0, d20",
    "lav": "  ldur q22, [x5, #40]", "axy1": "  fmul v17.2d, v4.2d, v16.d[0]", "axy3": "  fsub v22.2d, v22.2d, v17.2d",
    "sav": "  stur q22, [x5, #40]", "lavz": "  ldr d23, [x5, #56]", "az1": "  fmul d24, d5, d16", "az2": "  fmul d24, d6, d24",
    "az3": "  fsub d23, d23, d24", "savz": "  str d23, [x5, #56]", "lbv": "  ldur q25, [x7, #40]",
    "bxy1": "  fmul v26.2d, v4.2d, v3.d[0]", "bxy2": "  fmul v26.2d, v26.2d, v6.d[0]", "bxy3": "  fadd v26.2d, v25.2d, v26.2d",
    "sbv": "  stur q26, [x7, #40]", "lbvz": "  ldr d27, [x7, #56]", "bz1": "  fmul d28, d5, d3", "bz2": "  fmul d28, d6, d28",
    "bz3": "  fadd d27, d27, d28", "sbvz": "  str d27, [x7, #56]",
})
def moved(order, what, before):
    rest = [n for n in order if n not in what]
    i = rest.index(before)
    return rest[:i] + list(what) + rest[i:]
z_first = moved(names, ["lz", "dz", "sz"], "lxy")
mass = moved(names, ["lbm", "az1"], "sxy")
speeds = moved(names, ["lavz"], "sxy")
clang = "body lz dz sz lbm lavz az1 lxy dxy sxy add1 add2 sqrt cube div lav axy1 axy2 axy3 sav az2 az3 savz lbv bxy1 bxy2 bxy3 sbv lbvz bz1 bz2 bz3 sbvz".split()
products = moved(names, ["lbm", "axy1", "az1", "bxy1", "bz1"], "sqrt")   # all that does not need the root goes in front of it
behind = moved(moved(names, ["lbm", "axy1", "az1", "bxy1", "bz1", "lav", "lavz", "lbv", "lbvz"], "axy2"), [], "axy2")
orders = {"loonie": names, "z-first": z_first, "mass": mass, "speed-early": speeds, "z+mass": moved(z_first, ["lbm", "az1"], "lxy"),
          "z+mass+speed": moved(z_first, ["lbm", "lavz", "az1"], "lxy"), "clang": clang, "products": products, "loads-late": behind}
for name, order in orders.items(): assert sorted(order) == sorted(names), name
asm = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", f"{compiler}/bench/nbody.loonie"], capture_output=True, text=True, check=True).stdout
old = "\n".join(code[n] for n in names) + "\n"
print("copies of the loop:", asm.count(old))
assert asm.count(old) >= 1
programs = {}
def link(name, text):
    pathlib.Path(f"o-{name}.s").write_text(text)
    subprocess.run(["clang++", f"o-{name}.s", f"{compiler}/build/libloonie_runtime.a", "-o", f"o-{name}", "-pthread"], check=True)
    programs[name] = f"./o-{name}"
link("unchanged", asm)
for name, order in orders.items(): link(name, asm.replace(old, "\n".join(own[n] for n in order) + "\n"))
subprocess.run(["clang", "-O2", f"{compiler}/bench/nbody.c", "-o", "o-c", "-lm"], check=True); programs["c"] = "./o-c"
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, tuple(float(line) for line in out.split())
times, outputs = {name: [] for name in programs}, set()
for _ in range(11):
    for name, command in programs.items():
        taken, out = run(command); times[name].append(taken); outputs.add(out)
print("outputs:", len(outputs))
base = statistics.median(times["c"])
for name, t in times.items(): print(f"{name:14} {statistics.median(t):7.2f} ms  {statistics.median(t) / base:.3f}")
