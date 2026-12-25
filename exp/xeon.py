"""matrix on one kind of processor: which part of the loss against C comes from where?
Each variant with 1, 6, 30 and 60 products and at four places in memory. User time and system
time separately, because C returns its memory and Loonie keeps it.  Usage: xeon.py COMPILER"""
import importlib.util, json, os, pathlib, re, statistics, subprocess, sys
compiler = sys.argv[1]
print(" ".join(subprocess.run("lscpu | grep 'Model name'", shell=True, capture_output=True, text=True).stdout.split()))
print("huge pages:", open("/sys/kernel/mm/transparent_hugepage/enabled").read().strip())
ROUNDS = (1, 6, 30, 60)
LABEL = re.compile(r"(\.?Lblock_\w+):$")
JUMP = re.compile(r"  (?:j\w+) .*?(\.?Lblock_\w+)$")
def once(text, old, new):
    assert text.count(old) == 1, (text.count(old), old)
    return text.replace(old, new)
spec = importlib.util.spec_from_file_location("places", f"{compiler}/bench/places.py")
places = importlib.util.module_from_spec(spec); spec.loader.exec_module(places)

def aligned(text, power):
    lines, starts = text.split("\n"), []
    for i, line in enumerate(lines):
        if not (label := LABEL.match(line)): continue
        for j in range(i + 1, len(lines)):
            if LABEL.match(lines[j]): break
            jump = JUMP.match(lines[j])
            if jump and jump[1] == label[1]:
                if "xmmword ptr" in "\n".join(lines[i:j]): starts.append(i)
                break
    for i in reversed(starts): lines.insert(i, f"  .p2align {power}")
    return "\n".join(lines)
def clang_order(text):
    ours = "  mulpd xmm3, xmm0\n  mulpd xmm4, xmm0\n  addpd xmm1, xmm3\n  addpd xmm2, xmm4\n"
    theirs = "  mulpd xmm3, xmm0\n  addpd xmm3, xmm1\n  mulpd xmm4, xmm0\n  addpd xmm4, xmm2\n"
    swapped = once(text, ours, theirs)
    at = swapped.index(theirs) + len(theirs)
    stores = once(once(swapped[at:at + 400], "], xmm1", "], xmm3"), "], xmm2", "], xmm4")
    return swapped[:at] + stores + swapped[at + 400:]
source = pathlib.Path(compiler, "bench/matrix.loonie").read_text()
programs = {}
for n in ROUNDS:
    pathlib.Path("r.loonie").write_text(once(source, "for round in 0..6 {", f"for round in 0..{n} {{"))
    asm = subprocess.run([f"{compiler}/build/loonie", "--dump-asm", "r.loonie"], capture_output=True, text=True, check=True).stdout
    for name, change in (("loonie", lambda t: t), ("loops32", lambda t: aligned(t, 5)), ("order", clang_order)):
        programs[name, n] = places.build(change(asm), places.link_loonie(f"{compiler}/build/loonie"), f"r-{name}-{n}", move_functions=True)
c = pathlib.Path(compiler, "bench/matrix.c").read_text()
row = "double* row = malloc(n * sizeof(double));"
keeps = once(c, "free(matrix[i])", "(void)0")
like = once(keeps, row, "double* row = (double*)((char*)malloc(n * sizeof(double) + 32) + 32);")
thread = "#include <pthread.h>\n" + once(like, "int main(", "int work(") + """
static void* start(void* unused) { char* no[] = {0}; work(1, no); return unused; }
int main(void) {
  pthread_t thread; pthread_attr_t a;
  pthread_attr_init(&a); pthread_attr_setstacksize(&a, 64 << 20);
  pthread_create(&thread, &a, start, 0); pthread_join(thread, 0);
}
"""
for name, text in (("C", c), ("C-keeps", keeps), ("C-like", like), ("C-thread", thread)):
    for n in ROUNDS:
        pathlib.Path("r.c").write_text(once(text, "round < 6", f"round < {n}"))
        asm = subprocess.run(["clang", "-O2", "-S", "r.c", "-o", "-"], capture_output=True, text=True, check=True).stdout
        programs[name, n] = places.build(asm, ["clang", "{assembly}", "-o", "{output}", "-lm", "-pthread"], f"r-{name}-{n}")
def run(command):
    child = subprocess.Popen([command], stdout=subprocess.PIPE)
    out = child.stdout.read()
    _, status, usage = os.wait4(child.pid, 0)
    child.returncode = os.waitstatus_to_exitcode(status)
    assert child.returncode == 0, command
    return usage.ru_utime * 1000, usage.ru_stime * 1000, usage.ru_minflt, out
raw, outputs = {}, {}
for _ in range(15):
    for (who, n), files in programs.items():
        for place, file in enumerate(files):
            user, system, faults, out = run("./" + file)
            raw.setdefault(f"{who}|{n}|{place}", []).append((user, system, faults))
            assert outputs.setdefault(n, float(out)) == float(out), (who, n)
PARTS = {"user": lambda t: t[0], "system": lambda t: t[1], "both": lambda t: t[0] + t[1], "faults": lambda t: t[2]}
def at(who, n, part, place): return statistics.median(map(PARTS[part], raw[f"{who}|{n}|{place}"]))
def mean(who, n, part): return statistics.mean(at(who, n, part, p) for p in range(4))
for who in dict.fromkeys(w for w, _ in programs):
    print(f"{who:9}" + "".join(f"  {n}: {mean(who, n, 'both'):7.2f} ({mean(who, n, 'user'):6.2f} + {mean(who, n, 'system'):5.2f}, {mean(who, n, 'faults'):5.0f})" for n in ROUNDS)
          + f"  {mean(who, 6, 'both') / mean('C', 6, 'both'):.3f} of C at 6")
    for part in ("user", "both"):
        each = [(at(who, 60, part, p) - at(who, 30, part, p)) / 30 for p in range(4)]
        base = statistics.mean((at("C", 60, part, p) - at("C", 30, part, p)) / 30 for p in range(4))
        rest = mean(who, 6, part) - 6 * statistics.mean(each)
        print(f"{'':9}  {part:5} one more round {statistics.mean(each):.3f} ms ({' '.join(f'{e:.3f}' for e in each)}) = {statistics.mean(each) / base:.3f} of C, the rest {rest:5.2f} ms")
print("RAW " + json.dumps(raw))
