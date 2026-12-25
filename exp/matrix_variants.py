"""Why does matrix take longer than C on some x86-64 processors? One change at a time.
Usage: matrix_variants.py COMPILER"""
import json, os, pathlib, re, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
print("huge pages:", open("/sys/kernel/mm/transparent_hugepage/enabled").read().strip())
programs = {}
def once(text, old, new):
    assert text.count(old) == 1, (text.count(old), old)
    return text.replace(old, new)

# --- Loonie ---
source = pathlib.Path(compiler, "bench/matrix.loonie").read_text()
def assembly(rounds):
    text = once(source, "for round in 0..6 {", f"for round in 0..{rounds} {{")
    pathlib.Path("m.loonie").write_text(text)
    return subprocess.run([f"{compiler}/build/loonie", "--dump-asm", "m.loonie"], capture_output=True, text=True, check=True).stdout
def loonie(name, text, env=None):
    pathlib.Path(f"m-{name}.s").write_text(text)
    subprocess.run(["clang++", f"m-{name}.s", f"{compiler}/build/libloonie_runtime.a", "-o", f"m-{name}", "-pthread"], check=True)
    programs[name] = [f"./m-{name}"], env
six = assembly(6)
loonie("loonie", six)
loonie("loonie-1", assembly(1)); loonie("loonie-30", assembly(30))
splat = "  unpcklpd xmm0, xmm0\n"
loonie("vzeroupper", once(six, splat, splat + "  vzeroupper\n"))
theirs = """  mulpd xmm3, xmm0
  addpd xmm3, xmm1
  mulpd xmm4, xmm0
  addpd xmm4, xmm2
"""
ours = """  mulpd xmm3, xmm0
  mulpd xmm4, xmm0
  addpd xmm1, xmm3
  addpd xmm2, xmm4
"""
swapped = once(six, ours, theirs)
at = swapped.index(theirs) + len(theirs)
stores = swapped[at:at + 400].replace("], xmm1", "], xmm3", 1).replace("], xmm2", "], xmm4", 1)
loonie("clang-order", swapped[:at] + stores + swapped[at + 400:])
loonie("top-pad", six, {"GLIBC_TUNABLES": "glibc.malloc.top_pad=67108864"})
loonie("huge", six, {"GLIBC_TUNABLES": "glibc.malloc.hugetlb=1"})
loonie("bind-now", six, {"LD_BIND_NOW": "1"})

# --- C ---
c = pathlib.Path(compiler, "bench/matrix.c").read_text()
def clang(name, text, env=None):
    pathlib.Path(f"m-{name}.c").write_text(text)
    subprocess.run(["clang", "-O2", f"m-{name}.c", "-o", f"m-{name}", "-pthread"], check=True)
    programs[name] = [f"./m-{name}"], env
def rounds(text, n): return once(text, "round < 6", f"round < {n}")
clang("c", c); clang("c-1", rounds(c, 1)); clang("c-30", rounds(c, 30))
row = "double* row = malloc(n * sizeof(double));"
like = once(c, row, "double* row = (double*)((char*)malloc(n * sizeof(double) + 32) + 32);")
like = once(like, "free(matrix[i])", "(void)0")
clang("c-like-loonie", like); clang("c-like-30", rounds(like, 30))
thread = "#include <pthread.h>\n" + once(c, "int main(", "int work(") + """
static void* start(void* unused) { char* no[] = {0}; work(1, no); return unused; }
int main(void) {
  pthread_t thread; pthread_attr_t a;
  pthread_attr_init(&a); pthread_attr_setstacksize(&a, 64 << 20);
  pthread_create(&thread, &a, start, 0); pthread_join(thread, 0);
}
"""
clang("c-thread", thread); clang("c-thread-vzero", once(thread, "work(1, no);", '__asm__("vzeroupper"); work(1, no);'))

def run(command, env):
    child = subprocess.Popen(command, stdout=subprocess.PIPE, env={**os.environ, **(env or {})})
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return usage.ru_utime * 1000, usage.ru_stime * 1000, usage.ru_minflt, out
times, outputs = {n: [] for n in programs}, {}
for _ in range(25):
    for name, (command, env) in programs.items():
        user, system, faults, out = run(command, env)
        times[name].append((user, system, faults))
        kind = name.rsplit("-", 1)[-1] if name.rsplit("-", 1)[-1] in ("1", "30") else "6"
        assert outputs.setdefault(kind, out) == out, (name, out)
total = {n: statistics.median(u + s for u, s, _ in t) for n, t in times.items()}
for name, t in times.items():
    quartiles = statistics.quantiles([u + s for u, s, _ in t], n=4)
    print(f"{name:16} {total[name]:7.2f} ms ({quartiles[0]:.1f} to {quartiles[2]:.1f})  {total[name] / total['c']:.2f} of c   system {statistics.mean(s for _, s, _ in t):5.2f} ms   {statistics.median(f for *_, f in t):6.0f} faults")
for a, b in (("loonie", "loonie-30"), ("c", "c-30"), ("c-like-loonie", "c-like-30")):
    each = (total[b] - total[a]) / 24
    print(f"{a:16} {each:.3f} ms for each round, {total[a] - 6 * each:.2f} ms for the rest")
print("RAW " + json.dumps(times))
