"""same.py ONE TWO SEED COUNT: for how many of COUNT programs two compilers make different machine code."""
import pathlib, random, sys
sys.path.insert(0, "tests/fuzz"); sys.path.insert(0, "tests")
import fuzz, programs
one, two, seed, count = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
class Focused(fuzz.Generator):
    def statement(self):
        return self.change_numbers() if self.rng.random() < 0.6 else super().statement()
path, module = pathlib.Path(f"same-{seed}.loonie"), pathlib.Path(f"same_{seed}_types.loonie")
module.write_text(fuzz.DECLARATIONS); other = failed = 0
for case in range(1, count + 1):
    path.write_text(Focused(random.Random(f"focus/{seed}/{case}"), module.stem).program(), encoding="latin-1")
    a, b = (programs.run([c, "--dump-asm", str(path)], timeout=60) for c in (one, two))
    failed += a.returncode != 0
    other += (a.returncode, a.stdout) != (b.returncode, b.stdout)
print(f"SAME seed {seed}: {count} programs, {failed} do not compile, {other} get other machine code", flush=True)
