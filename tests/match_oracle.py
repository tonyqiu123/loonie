"""Checks match against an independent implementation.

usage: match_oracle.py LOONIE [--programs N] [--seed N]

Makes random matches over types with few enough values to list them all. For each
value, this script finds out by itself which arm has to run, whether any value is not
covered, and which patterns can never match. The compiler has to agree on all of it.
"""
import argparse
import itertools
import pathlib
import random
import re
import subprocess
import sys
import tempfile

# Each type is a list of (variant or struct name, types inside).
TYPES = {
    "bool": [("true", []), ("false", [])],
    "Color": [("Red", []), ("Green", []), ("Blue", [])],
    "Leaf": [("Off", []), ("On", ["bool"])],
    "Pair": [("Pair", ["bool", "Leaf"])],
    "Tree": [("Tip", []), ("One", ["Leaf"]), ("Two", ["Leaf", "bool"]), ("Both", ["Pair", "Color"])],
    "Leaf?": [("Some", ["Leaf"]), ("None", [])],
    "string?": [("Some", ["string"]), ("None", [])],
    "string": [('"a"', []), ('"b"', []), ('"c"', [])],
}
DECLARATIONS = """
enum Color { Red, Green, Blue }
enum Leaf { Off, On(bool) }
struct Pair { left: bool, right: Leaf }
enum Tree { Tip, One(Leaf), Two(Leaf, bool), Both(Pair, Color) }
"""
OPEN = {"string"}  # types whose values cannot all be listed in patterns


def values(type_):
    for name, inside in TYPES[type_]:
        for parts in itertools.product(*(list(values(t)) for t in inside)):
            yield (name, parts)


def show(value, is_code=False):
    name, parts = value
    if not parts:
        return name
    if name == "Pair" and not is_code:
        return f"Pair(left: {show(parts[0])}, right: {show(parts[1])})"
    return f"{name}({', '.join(show(p, is_code) for p in parts)})"


class Maker:
    def __init__(self, rng):
        self.rng = rng
        self.variables = []

    def pattern(self, type_, depth=0, can_declare=True):
        """A pattern as (kind, ...): any, var, make or or."""
        r = self.rng
        if r.random() < 0.25 + 0.1 * depth:
            if can_declare and r.random() < 0.5:
                name = f"v{len(self.variables)}"
                self.variables.append(name)
                return ("var", name)
            return ("any",)
        if r.random() < 0.15:
            count = r.randint(2, 3)
            return ("or", [("any",) if r.random() < 0.05 else self.pattern_of(type_, depth + 1, False)
                           for _ in range(count)])
        return self.pattern_of(type_, depth, can_declare)

    def pattern_of(self, type_, depth, can_declare):
        name, inside = self.rng.choice(TYPES[type_])
        return ("make", name, [self.pattern(t, depth + 1, can_declare) for t in inside])


def text(pattern):
    if pattern[0] == "any":
        return "_"
    if pattern[0] == "var":
        return pattern[1]
    if pattern[0] == "or":
        return " | ".join(text(p) for p in pattern[1])
    _, name, parts = pattern
    return f"{name}({', '.join(text(p) for p in parts)})" if parts else name


def fits(pattern, value, found):
    if pattern[0] == "any":
        return True
    if pattern[0] == "var":
        found[pattern[1]] = value
        return True
    if pattern[0] == "or":
        return any(fits(p, value, found) for p in pattern[1])
    return pattern[1] == value[0] and all(fits(p, v, found) for p, v in zip(pattern[2], value[1]))


def read_example(source):
    """Parses an example of an uncovered value, such as Some(On(_))."""
    tokens = re.findall(r'"\w+"|\w+|[(),]', source)

    def one():
        name = tokens.pop(0)
        parts = []
        if tokens and tokens[0] == "(":
            tokens.pop(0)
            while True:
                parts.append(one())
                if tokens.pop(0) == ")":
                    break
        return ("any",) if name == "_" else ("make", name, parts)

    examples = [one()]
    while tokens:
        assert tokens.pop(0) == ","
        examples.append(one())
    return examples


def check(loonie, rng, path):
    type_ = rng.choice(["bool", "Color", "Leaf", "Pair", "Tree", "Tree", "Tree", "Leaf?", "string?"])
    arms = []
    for _ in range(rng.randint(1, 7)):
        maker = Maker(rng)
        pattern = maker.pattern(type_)
        guard = rng.randrange(3) if rng.random() < 0.2 else None
        arms.append((pattern, guard, maker.variables))
    if rng.random() < 0.6:
        arms.append((("any",), None, []))

    lines = [DECLARATIONS, f"fn test(value: {type_}, n: int) -> string {{", "  return match value {"]
    first_line = "\n".join(lines).count("\n") + 2
    for i, (pattern, guard, variables) in enumerate(arms):
        condition = f" if n == {guard}" if guard is not None else ""
        shown = "".join(f" {{{v}}}" for v in variables)
        lines.append(f'    {text(pattern)}{condition} => f"{i}{shown}",')
    lines += ["  };", "}"]

    # What has to happen, found by trying one arm after the other.
    everything = list(values(type_))
    uncovered, reached, expected = [], set(), []
    alternatives = [p[1] if p[0] == "or" else [p] for p, _, _ in arms]
    for value in everything:
        for i, (_, guard, _) in enumerate(arms):
            hits = [j for j, p in enumerate(alternatives[i]) if fits(p, value, {})]
            if hits and guard is None:
                reached.add((i, hits[0]))
                break
            reached.update((i, j) for j in hits)
        else:
            uncovered.append(value)
    # Strings have more values than those in the list.
    is_open = type_ == "string?" and not any(
        guard is None and any(fits(p, ("Some", (('"other"', ()),)), {}) for p in alternatives[i])
        for i, (_, guard, _) in enumerate(arms))
    if type_ == "string?":
        for i, (_, guard, _) in enumerate(arms):
            hits = [j for j, p in enumerate(alternatives[i]) if fits(p, ("Some", (('"other"', ()),)), {})]
            reached.update((i, j) for j in (hits[:1] if guard is None else hits))
            if hits and guard is None:
                break
    unreachable = [first_line + i for i, options in enumerate(alternatives)
                   for j in range(len(options)) if (i, j) not in reached]

    for value in everything:
        for n in range(3):
            lines.append(f"print(test({show(value, True)}, {n}));")
            for i, (pattern, guard, variables) in enumerate(arms):
                found = {}
                if fits(pattern, value, found) and guard in (None, n):
                    shown = "".join(" " + show(found[v]).strip('"' if TYPES_ARE_TEXT(found[v]) else "")
                                    for v in variables)
                    expected.append(f"{i}{shown}")
                    break
    path.write_text("\n".join(lines) + "\n")

    for flags in ([], ["--no-opt"], ["--gc-stress"]):
        run = subprocess.run([loonie, *flags, str(path)], capture_output=True, text=True, timeout=20)
        if uncovered or is_open or unreachable:
            if run.returncode != 65:
                return f"accepted, but uncovered: {uncovered[:2]}, unreachable lines: {unreachable}"
            message = re.search(r"E404\]: this match does not cover (.*)", run.stdout + run.stderr)
            if bool(message) != bool(uncovered or is_open):
                return f"E404 is {'reported' if message else 'missing'}, uncovered: {uncovered[:2]}"
            if message and message[1] != "every value":
                candidates = uncovered + ([("Some", (('"other"', ()),))] if is_open else [])
                for example in read_example(message[1]):
                    if not any(fits(example, value, {}) for value in candidates):
                        return f"{text(example)} is covered"
            lines_reported = [int(m) for m in re.findall(
                r"E405\][^\n]*\n +--> [^\n]*?:(\d+):", run.stdout + run.stderr)]
            if lines_reported != unreachable:
                return f"unreachable: {lines_reported} reported, {unreachable} expected"
            return None
        if run.returncode != 0:
            return f"exit code {run.returncode} with {flags}\n{run.stdout}{run.stderr}"
        if run.stdout.split("\n")[:-1] != expected:
            wrong = next(i for i, (a, b) in enumerate(zip(run.stdout.split("\n"), expected)) if a != b)
            return f"output {wrong} with {flags}: {run.stdout.split(chr(10))[wrong]}, not {expected[wrong]}"
    return None


def TYPES_ARE_TEXT(value):
    return value[0].startswith('"')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("loonie")
    parser.add_argument("--programs", type=int, default=60)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        path = pathlib.Path(folder) / "match.loonie"
        for number in range(args.programs):
            problem = check(args.loonie, random.Random(f"{args.seed}/{number}"), path)
            if problem:
                print(f"{path.read_text()}\nseed {args.seed}, program {number}: {problem}")
                return 1
    print(f"{args.programs} random matches agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
