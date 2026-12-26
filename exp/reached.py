"""Counts what the fuzzer reaches: the first programs of a seed, how many have each shape, and of how
many the machine code of two compilers differs. BASE NOW FUZZ.PY SEED PROGRAMS"""
import importlib.util, pathlib, random, subprocess, sys
base, now, fuzzer, seed, wanted = sys.argv[1:]
spec = importlib.util.spec_from_file_location("fuzz", fuzzer)
sys.path.insert(0, str(pathlib.Path(fuzzer).resolve().parent))
fuzz = importlib.util.module_from_spec(spec); spec.loader.exec_module(fuzz)
shapes = {"late_index": "late", "reuse_neighbours": "neighbours"}
used = set()
for method, name in shapes.items():
    def counting(self, old=getattr(fuzz.Generator, method), name=name):
        used.add(name)
        return old(self)
    setattr(fuzz.Generator, method, counting)
module = pathlib.Path(f"fuzz_{seed}_types.loonie"); module.write_text(fuzz.DECLARATIONS)
path = pathlib.Path(f"reached-{seed}.loonie")
count = {"programs": 0, "late": 0, "neighbours": 0, "changed": 0, "neighbours and changed": 0, "not compiled": 0}
def assembly(compiler):
    done = subprocess.run([compiler, "--dump-asm", str(path)], capture_output=True)
    return done.stdout if done.returncode == 0 else None
for number in range(1, int(wanted) + 1):
    used.clear()
    path.write_text(fuzz.Generator(random.Random(f"{seed}/{2 * number}"), module.stem).program(), encoding="latin-1")
    count["programs"] += 1
    for name in used: count[name] += 1
    old, new = assembly(base), assembly(now)
    if old is None or new is None: count["not compiled"] += 1
    elif old != new:
        count["changed"] += 1
        count["neighbours and changed"] += "neighbours" in used
print(f"seed {seed}:", ", ".join(f"{name} {n}" for name, n in count.items()))
