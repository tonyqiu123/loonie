"""Checks the compiler front in selfhost/ against the one in C++.

usage: selfhost.py LOONIE [--damaged N] [--seed N] [compiler flags...]

The flags are for the front in Loonie, which runs in every mode like any other program. With
--native it is compiled once and then runs for each file. Both print the syntax tree of every Loonie file in this repository, and of N damaged ones.
Only tests/your_turn is left out, because that syntax is an exercise for the C++ compiler.
The places, the errors and the exit codes have to be the same, too.
"""
import argparse
import concurrent.futures
import difflib
import os
import pathlib
import random
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).parent.parent
sys.path.insert(0, str(ROOT / "tests" / "fuzz"))
import fuzz  # noqa: E402

FOLDERS = ["bench", "examples", "selfhost", "std", "tests/golden"]
MAIN = ROOT / "selfhost" / "main.loonie"


def run(*command, **options):
    result = subprocess.run([str(part) for part in command], capture_output=True, timeout=120,
                            **options)
    # The C++ one prints errors to stderr, and Loonie has only one output.
    return result.stdout + result.stderr, result.returncode


def front(loonie, flags, folder):
    """How to run the front in Loonie: the command, and the options for subprocess."""
    if "--native" not in flags:
        return [loonie, *flags, MAIN], {}
    # A compiled program reads this setting when it starts.
    stress = {"LOONIE_GC_STRESS": "1"} if "--gc-stress" in flags else {}
    flags = [flag for flag in flags if flag not in ("--native", "--gc-stress")]
    program = pathlib.Path(folder) / "front"
    output, code = run(loonie, "build", *flags, MAIN, "-o", program)
    if code != 0:
        sys.exit(f"cannot compile the front: {output.decode(errors='replace')}")
    return [program], {"env": {**os.environ, **stress}}


def difference(loonie, command, options, path):
    """What is different for this file, or nothing."""
    wanted, wanted_code = run(loonie, "--dump-syntax", path)
    got, got_code = run(*command, "dump-syntax", path, **options)
    if (wanted, wanted_code) == (got, got_code):
        return None
    lines = [text.decode(errors="replace").splitlines() for text in (wanted, got)]
    diff = list(difflib.unified_diff(*lines, "C++", "Loonie", lineterm="", n=2))
    return "\n".join([f"{path}: exit codes {wanted_code} and {got_code}", *diff[:40]])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("loonie", type=pathlib.Path)
    parser.add_argument("--damaged", type=int, default=0)
    parser.add_argument("--seed", type=int, default=1)
    args, flags = parser.parse_known_args()

    files = sorted(path for folder in FOLDERS for path in (ROOT / folder).rglob("*.loonie"))
    if "--gc-stress" in flags:
        # A collection before every allocation takes far too long in the larger files.
        files = [path for path in files if path.stat().st_size < 2000]
    rng = random.Random(args.seed)
    corpus = [path.read_text(errors="surrogateescape") for path in files]
    with tempfile.TemporaryDirectory() as folder:
        command, options = front(args.loonie, flags, folder)
        damaged = []
        for number in range(args.damaged):
            path = pathlib.Path(folder) / f"damaged{number}.loonie"
            text = fuzz.mutate(rng, rng.choice(corpus), corpus)
            path.write_text(text, errors="surrogateescape")
            damaged.append(path)
        with concurrent.futures.ThreadPoolExecutor(3) as pool:
            compare = lambda path: (path, difference(args.loonie, command, options, path))
            results = pool.map(compare, files + damaged)
            problems = [(path, problem) for path, problem in results if problem]
        for path, problem in problems[:10]:
            print(problem)
            if path in damaged:
                print(f"--- the program\n{path.read_text(errors='replace')}")
    print(f"{len(files)} files and {len(damaged)} damaged ones, {len(problems)} differences")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
