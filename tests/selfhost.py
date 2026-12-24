"""Checks the compiler front in selfhost/ against the one in C++.

usage: selfhost.py LOONIE [--damaged N] [--seed N]

Both print the syntax tree of every Loonie file in this repository, and of N damaged ones.
Only tests/your_turn is left out, because that syntax is an exercise for the C++ compiler.
The places, the errors and the exit codes have to be the same, too.
"""
import argparse
import concurrent.futures
import difflib
import pathlib
import random
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).parent.parent
sys.path.insert(0, str(ROOT / "tests" / "fuzz"))
import fuzz  # noqa: E402

FOLDERS = ["bench", "examples", "selfhost", "std", "tests/golden"]


def run(*command):
    result = subprocess.run([str(part) for part in command], capture_output=True, timeout=120)
    # The C++ one prints errors to stderr, and Loonie has only one output.
    return result.stdout + result.stderr, result.returncode


def difference(loonie, path):
    """What is different for this file, or nothing."""
    wanted, wanted_code = run(loonie, "--dump-syntax", path)
    got, got_code = run(loonie, ROOT / "selfhost" / "main.loonie", "dump-syntax", path)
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
    args = parser.parse_args()

    files = sorted(path for folder in FOLDERS for path in (ROOT / folder).rglob("*.loonie"))
    rng = random.Random(args.seed)
    corpus = [path.read_text(errors="surrogateescape") for path in files]
    with tempfile.TemporaryDirectory() as folder:
        damaged = []
        for number in range(args.damaged):
            path = pathlib.Path(folder) / f"damaged{number}.loonie"
            text = fuzz.mutate(rng, rng.choice(corpus), corpus)
            path.write_text(text, errors="surrogateescape")
            damaged.append(path)
        with concurrent.futures.ThreadPoolExecutor(3) as pool:
            results = pool.map(lambda path: (path, difference(args.loonie, path)), files + damaged)
            problems = [(path, problem) for path, problem in results if problem]
        for path, problem in problems[:10]:
            print(problem)
            if path in damaged:
                print(f"--- the program\n{path.read_text(errors='replace')}")
    print(f"{len(files)} files and {len(damaged)} damaged ones, {len(problems)} differences")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
