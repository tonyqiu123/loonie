"""Fuzzes one pass: focus.py OLD NEW SEED TARGET SECONDS

Writes programs as tests/fuzz/fuzz.py does, but most statements are loops over arrays of numbers. A
program counts if the compilers OLD and NEW make different machine code for it: the pass is the only
difference between them. Such a program runs in the VM in all modes and as machine code in all
modes. Stops at the first difference, or after TARGET programs that count."""
import collections, pathlib, random, sys, time
sys.path.insert(0, "tests/fuzz"); sys.path.insert(0, "tests")
import fuzz, programs
old, new, seed, target, seconds = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), float(sys.argv[5])
class Focused(fuzz.Generator):
    def statement(self):
        return self.change_numbers() if self.rng.random() < 0.6 else super().statement()
path, module = pathlib.Path(f"focus-{seed}.loonie"), pathlib.Path(f"focus_{seed}_types.loonie")
module.write_text(fuzz.DECLARATIONS)
def run(compiler, flags, seconds=10):
    try: result = programs.run([compiler, "--max-heap", "64", *flags, str(path)], timeout=seconds)
    except fuzz.subprocess.TimeoutExpired: return None
    return result.returncode, result.stdout, result.stderr
counts = collections.Counter(); deadline = time.monotonic() + seconds; case = 0
while counts["use the pass"] < target and time.monotonic() < deadline:
    case += 1; rng = random.Random(f"focus/{seed}/{case}")
    path.write_text(Focused(rng, module.stem).program(), encoding="latin-1"); counts["written"] += 1
    code = [run(c, ["--dump-asm"]) for c in (old, new)]
    if None in code: counts["compiler too slow"] += 1; continue
    problem = None
    if code[0] == code[1]: continue
    if code[1][0] != 0 and code[0][0] == 0: problem = f"NEW does not compile it: {code[1][2][-500:]}"
    counts["use the pass"] += 1
    first = run(new, [])
    if first is None: counts["timeout"] += 1; continue
    runs = [(flags, run(new, flags)) for flags in fuzz.MODES[1:]]
    if b"stack overflow" not in first[2]:
        for extra in ([], *fuzz.NATIVE_MODES): runs.append((["--native", *extra], run(new, ["--native", "--verify-ir", *extra])))
    for flags, result in runs:
        if result is None: result = run(new, flags, 60)
        if result is None: counts["timeout"] += 1; continue
        if b"out of memory" in result[2] or b"out of memory" in first[2]: counts["out of memory"] += 1; continue
        counts["runs compared"] += 1
        if result != first and not problem: problem = f"{' '.join(flags)} gives something else than the VM (exit codes {first[0]} and {result[0]})"
    if problem:
        saved = path.rename(f"failure-{seed}-{case}.loonie")
        print(f"FOUND seed {seed}: {problem} after {counts['written']} programs, {counts['use the pass']} of them use the pass; {saved}", flush=True)
        sys.exit(3)
print(f"CLEAN seed {seed}: {dict(counts)}", flush=True)
