"""Checks the compiler in selfhost/ against the one in C++.

usage: selfhost.py LOONIE [--every N] [--damaged N] [--generated N] [--seed N] [compiler flags...]

The flags are for the compiler in Loonie, which runs in every mode like any other program. With
--native it is compiled once and then runs for each file. Both print the syntax tree, the typed
tree and the bytecode of every Loonie file in this repository, of N damaged ones, and of N from
the generator in tests/fuzz. Only tests/your_turn is left out, because that syntax is an
exercise for the C++ compiler. The places, the errors and the exit codes have to be the same,
too.
"""
import argparse
import concurrent.futures
import difflib
import os
import pathlib
import random
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).parent.parent
sys.path.insert(0, str(ROOT / "tests" / "fuzz"))
import fuzz  # noqa: E402

FOLDERS = ["bench", "examples", "selfhost", "std", "tests/golden"]
MAIN = ROOT / "selfhost" / "main.loonie"
SMALL = ROOT / "examples" / "walkthrough.loonie"
# The commands of the compiler in Loonie, and the options of the one in C++ for the same.
COMMANDS = {"dump-syntax": ["--dump-syntax"], "dump-ast": ["--dump-ast", "--no-opt"],
            "save-bytecode": ["--save-bytecode"]}


KEYWORDS = set("""as break const continue else enum extern false fn for if impl import in interface
let match return self struct true while""".split())
LITERALS = ["0", "1.5", "true", '"s"', "'c'", "[]", "None", "(1, 2)"]


def confuse(rng, text):
    """Swaps names and values for others from the same file. The syntax mostly stays valid, so
    that the checker finds the mistakes and not the parser."""
    tokens = re.findall(r'//[^\n]*|"(?:[^"\\\n]|\\.)*"|\w+|\s+|[^\w\s]', text)
    def isName(token):
        return re.fullmatch(r"[A-Za-z_]\w*", token) and token not in KEYWORDS
    names = [token for token in tokens if isName(token)]
    values = [i for i, token in enumerate(tokens) if isName(token) or token[0] in '"0123456789']
    for i in rng.sample(values, min(len(values), rng.randint(1, 4))):
        same = [name for name in names if name[0].isupper() == tokens[i][0].isupper()]
        isLiteral = not isName(tokens[i]) or rng.random() < 0.1
        tokens[i] = rng.choice(LITERALS if isLiteral or not same else same)
    return "".join(tokens)


def run(*command, seconds=120, **options):
    result = subprocess.run([str(part) for part in command], capture_output=True, timeout=seconds,
                            cwd=ROOT, **options)
    # The C++ one prints errors to stderr, and Loonie has only one output.
    return result.stdout + result.stderr, result.returncode


def port(loonie, flags, folder):
    """How to run the compiler in Loonie: the command, and the options for subprocess."""
    if "--native" not in flags:
        return [loonie, *flags, MAIN], {}
    # A compiled program reads this setting when it starts.
    stress = {"LOONIE_GC_STRESS": "1"} if "--gc-stress" in flags else {}
    flags = [flag for flag in flags if flag not in ("--native", "--gc-stress")]
    program = pathlib.Path(folder) / "port"
    output, code = run(loonie, "build", *flags, MAIN, "-o", program, seconds=600)
    if code != 0:
        sys.exit(f"cannot compile the compiler: {output.decode(errors='replace')}")
    return [program], {"env": {**os.environ, **stress}}


def difference(loonie, command, options, path, names):
    """What is different for this file, or nothing."""
    for name in names:
        wanted, wanted_code = run(loonie, *COMMANDS[name], path)
        got, got_code = run(*command, name, path, **options)
        if (wanted, wanted_code) != (got, got_code):
            lines = [text.decode(errors="replace").splitlines() for text in (wanted, got)]
            diff = list(difflib.unified_diff(*lines, "C++", "Loonie", lineterm="", n=2))
            codes = f"exit codes {wanted_code} and {got_code}"
            return "\n".join([f"{name} {path}: {codes}", *diff[:40]])
    return None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("loonie", type=lambda path: pathlib.Path(path).resolve())
    parser.add_argument("--damaged", type=int, default=0)
    parser.add_argument("--generated", type=int, default=0)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--every", type=int, default=1, help="take only every Nth file")
    args, flags = parser.parse_known_args()

    files = sorted(path for folder in FOLDERS for path in (ROOT / folder).rglob("*.loonie"))
    files = files[::args.every]
    stress = "--gc-stress" in flags
    if stress:
        # With a collection before every allocation, larger files take far too long.
        files = [path for path in files if path.stat().st_size < 2000 and path != SMALL]
        files.append(SMALL)

    def stages(path):
        """The checker reads the prelude each time. Under stress that takes 15 seconds."""
        return ["dump-syntax"] if stress and path != SMALL else list(COMMANDS)

    rng = random.Random(args.seed)
    corpus = [path.read_text(errors="surrogateescape") for path in files]
    with tempfile.TemporaryDirectory() as folder:
        command, options = port(args.loonie, flags, folder)
        folder, made = pathlib.Path(folder), []
        for number in range(args.damaged):
            path = folder / f"damaged{number}.loonie"
            text = rng.choice(corpus)
            text = confuse(rng, text) if number % 2 else fuzz.mutate(rng, text, corpus)
            path.write_text(text, errors="surrogateescape")
            made.append(path)
        (folder / "fuzz_types.loonie").write_text(fuzz.DECLARATIONS)
        for number in range(args.generated):
            path = folder / f"generated{number}.loonie"
            path.write_text(fuzz.Generator(rng, "fuzz_types").program(), encoding="latin-1")
            made.append(path)
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            compare = lambda path: (path, difference(args.loonie, command, options, path,
                                                     stages(path)))
            results = pool.map(compare, files + made)
            problems = [(path, problem) for path, problem in results if problem]
        for path, problem in problems[:10]:
            print(problem)
            if path in made:
                print(f"--- the program\n{path.read_text(errors='replace')}")
    print(f"{len(files)} files, {args.damaged} damaged and {args.generated} generated ones, "
          f"{len(problems)} differences")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
