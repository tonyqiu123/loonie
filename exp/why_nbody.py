"""Why does nbody take longer than C? Usage: why_nbody.py COMPILER"""
import os, pathlib, platform, re, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
arm = platform.machine() == "aarch64"
programs = {}
def loonie(name, source, change=lambda asm: asm):
    pathlib.Path(f"n-{name}.loonie").write_text(source)
    asm = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", f"n-{name}.loonie"], capture_output=True, text=True, check=True).stdout
    pathlib.Path(f"n-{name}.s").write_text(change(asm))
    subprocess.run(["clang++", f"n-{name}.s", f"{compiler}/build/libloonie_runtime.a", "-o", f"n-{name}", "-pthread"], check=True)
    programs[name] = f"./n-{name}"
def c(name, source):
    pathlib.Path(f"n-{name}.c").write_text(source)
    subprocess.run(["clang", "-O2", f"n-{name}.c", "-o", f"n-{name}", "-lm"], check=True)
    programs[name] = f"./n-{name}"
source = pathlib.Path(compiler, "bench/nbody.loonie").read_text()
loonie("loonie", source)
# Other bodies in front of the real ones move those by one cell each. The last line uses them, so that they stay.
for k in (1, 2, 3, 4):
    front = """fn others(n: int) -> [Body] {
  let made: [Body] = [];
  for i in 0..n { push(made, Body(float(i), 1.0, 2.0, 3.0, 4.0, 5.0, 6.0)); }
  return made;
}
let front = others(%d);
let bodies = planets();""" % k
    assert source.count("let bodies = planets();") == 1
    loonie(f"loonie+{k}", source.replace("let bodies = planets();", front) + "if energy(front) == 0.125 { print(1); }\n")
# The mass in front of the velocities: vx and vy start at byte 48 and never lie in two cache lines.
def reordered(match):
    parts = [part.strip() for part in match[1].strip().rstrip(",").split(",")]
    assert len(parts) == 7, parts
    return f"Body({', '.join(parts[:3] + parts[6:] + parts[3:6])})"
old = "struct Body { x: float, y: float, z: float, vx: float, vy: float, vz: float, mass: float }"
assert source.count(old) == 1
other = source.replace(old, "struct Body { x: float, y: float, z: float, mass: float, vx: float, vy: float, vz: float }")
other, count = re.subn(r"Body\(([^()]*)\)", reordered, other)
assert count == 5, count
loonie("loonie-fields", other)
def aligned(asm):  # the inner loop of advance starts at a multiple of 64
    work = asm.rindex("fsqrt" if arm else "sqrtsd"); label = asm.rindex("\n.Lblock", 0, work) + 1
    return asm[:label] + "  .p2align 6\n" + asm[label:]
loonie("loonie-64", source, aligned)
text = pathlib.Path(compiler, "bench/nbody.c").read_text()
c("c", text)
call = "for (int i = 0; i < steps; i++) advance(bodies, count, 0.01);"
assert text.count(call) == 1
c("c-count", text.replace("int count = sizeof bodies / sizeof bodies[0];", "volatile int five = 5; int count = five;"))
c("c-apart", text.replace("static void advance", "__attribute__((noinline)) static void advance"))
# Like Loonie: an array of pointers to objects of 80 bytes, the first field at byte 16, the first object at BASE.
objects = text.replace("Body* a = &bodies[i];", "Body* a = bodies[i];").replace("Body* b = &bodies[j];", "Body* b = bodies[j];").replace("Body* b = &bodies[i];", "Body* b = bodies[i];")
objects = re.sub(r"static void advance\(Body\* bodies", "static void advance(Body** bodies", objects)
objects = re.sub(r"static double energy\(const Body\* bodies", "static double energy(Body** bodies", objects)
objects = re.sub(r"static void offsetMomentum\(Body\* bodies, int count\) \{", "static void offsetMomentum(Body** all, int count) {\n  Body bodies[5];\n  for (int i = 0; i < count; i++) bodies[i] = *all[i];", objects)
objects = objects.replace("  bodies[0].vz = -pz / bodies[0].mass;\n", "  bodies[0].vz = -pz / bodies[0].mass;\n  *all[0] = bodies[0];\n")
objects = objects.replace("static Body bodies[] = {", "static Body values[] = {").replace("sizeof bodies / sizeof bodies[0]", "sizeof values / sizeof values[0]")
for base in (0, 16, 32, 48):
    setup = f"""  offsetMomentum(bodies, count);"""
    more = f"""  _Alignas(64) static char memory[1024];
  static Body* volatile where[5];
  Body* bodies[5];
  for (int i = 0; i < count; i++) {{
    where[i] = (Body*)(memory + {base} + 80 * i + 16);
    *where[i] = values[i];
    bodies[i] = where[i];
  }}
"""
    assert objects.count(setup) == 1
    c(f"c-objects+{base}", objects.replace(setup, more + setup))
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return (usage.ru_utime + usage.ru_stime) * 1000, [float(line) for line in out.split()]
times, outputs = {name: [] for name in programs}, set()
for _ in range(9):
    for name, command in programs.items():
        taken, out = run(command); times[name].append(taken); outputs.add(tuple(out))
print("outputs:", len(outputs))
base = statistics.median(times["c"])
for name, t in times.items(): print(f"{name:14} {statistics.median(t):7.2f} ms  {statistics.median(t) / base:.3f}")
EVENTS = ["cycles:u", "instructions:u", "branch-misses:u"] + (
    ["stall_frontend:u", "stall_backend:u", "unaligned_ldst_spec:u", "mem_access:u", "l1d_cache_refill:u"] if arm else
    ["mem_inst_retired.split_loads:u", "mem_inst_retired.split_stores:u", "ld_blocks.store_forward:u"])
for event in EVENTS:
    row = []
    for name, command in programs.items():
        out = subprocess.run(["sudo", "perf", "stat", "-x,", "-r", "3", "-e", event, command], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
        count = next((line.split(",")[0] for line in out.splitlines() if "," in line), "?")
        row.append(f"{name} {float(count) / 1e6:.1f}M" if re.fullmatch(r"[\d.]+", count) else f"{name} ?")
    print(f"{event:30} " + "  ".join(row))
