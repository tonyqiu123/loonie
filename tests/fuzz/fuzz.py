#!/usr/bin/env python3
"""Two fuzzers in one time-boxed run.

  fuzz.py LOONIE [--seconds 60] [--seed 1] [--native]

generate: writes random programs that must pass the type checker, then runs each
one with and without optimizations and with GC stress. All runs must print the
same thing.

mutate: damages the golden programs and checks that the compiler and the VM
still end in a clean way: success, a compile error or a run-time error.

With --native every program that compiles also runs as machine code: once as it is,
and once in another native mode.

A program that fails is saved in the current directory, next to the file that it may
import. Build with -DLOONIE_SANITIZE=ON so that memory errors count as failures too.
"""
import argparse
import pathlib
import random
import re
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent))
import programs  # noqa: E402

MODES = [[], ["--no-opt"], ["--gc-stress"], ["--no-opt", "--gc-stress"]]
NATIVE_MODES = [["--no-opt"], ["--gc-stress"], ["--few-registers"],
                ["--few-registers", "--gc-stress"], ["--no-opt", "--few-registers"],
                ["-g", "--no-opt"], ["-g", "--no-opt", "--gc-stress"]]
CLEAN_EXITS = (0, 65, 70)  # success, compile error, run-time error

# The enums in every generated program: variants and the types inside.
ENUMS = {
    "Color": [("Red", []), ("Green", []), ("Blue", [])],
    "Shape": [("Circle", ["float"]), ("Rect", ["int", "Color"]), ("Empty", [])],
    "Tree": [("Leaf", []), ("Node", ["Tree", "int", "Tree"])],
    "int?": [("Some", ["int"]), ("None", [])],
    "string?": [("Some", ["string"]), ("None", [])],
    "Shape?": [("Some", ["Shape"]), ("None", [])],
    "Pair?": [("Some", ["Pair"]), ("None", [])],
    "Result<int, string>": [("Ok", ["int"]), ("Err", ["string"])],
}

TUPLES = {"(int, string)": ["int", "string"], "(char, Color)": ["char", "Color"]}

# From the prelude, with the types inside.
CONTAINERS = {"Map<int, string>": ["(int, string)"], "Set<Color>": ["Color"]}

# What every generated program can use.
DECLARATIONS = """\
struct Pair { a: int, b: string, next: Pair? }
struct Two<A, B> { first: A, second: B }
enum Color { Red, Green, Blue }
enum Shape { Circle(float), Rect(int, Color), Empty }
enum Tree { Leaf, Node(Tree, int, Tree) }
enum Thing { Numbers([int]), Label(string), Both([int], string), Nothing }
impl Pair { fn plus(self, n: int) -> Pair { return Pair(self.a + n, self.b, Some(self)); } }
impl Color {
  fn number(self) -> int { return match self { Red => 1, Green => 2, Blue => 3 }; }
  fn compare(self, other: Color) -> int { return self.number() - other.number(); }
  fn size(self) -> int { return self.number().hash() & 3; }
}
impl string { fn size(self) -> int { return len(self); } }
impl<T> [T] {
  fn size(self) -> int { return len(self); }
  fn at(self, i: int, other: T) -> T {
    if i >= 0 && i < self.size() { return self[i]; }
    return other;
  }
}
impl<A, B> Two<A, B> {
  fn swapped(self) -> Two<B, A> { return Two(self.second, self.first); }
  fn of(a: A, b: B) -> Two<A, B> { return Two(a, b); }
}
struct Point { x: float, y: float, z: float, w: float }
struct Cells { items: [int] }
impl Cells {
  fn at(self, i: int) -> int { return self.items[i & 1]; }
  fn set(self, i: int, value: int) { self.items[i & 1] = value; }
  fn iterate(self) -> fn() -> (int, int)? {
    let i = -1;
    return fn() -> (int, int)? { i += 1; if i > 1 { return None; } return Some((i, self[i])); };
  }
}
fn isFirst<T: Ordered>(a: T, b: T) -> bool { return a < b && !(b <= a); }
fn identity<T>(x: T) -> T { return x; }
fn apply<T, U>(x: T, f: fn(T) -> U) -> U { return f(x); }
fn choose<T>(first: bool, a: T, b: T) -> T { if first { return a; } return [b][0]; }
fn added<T>(all: [T], x: T, more: int) -> int {
  if more > 0 { return added(all, x, more - 1); }
  push(all, x);
  return len(all);
}
"""
DECLARED = re.findall(r"^(?:struct|enum|fn) (\w+)", DECLARATIONS, re.M)

LITERALS = {
    "int": ["0", "1", "7", "-1", "100"],
    "char": ["'a'", "'0'"],
    "string": ['""', '"a"', '"loonie"'],
    "bool": ["true", "false"],
}


class Generator:
    """Builds one random, type-correct program that always ends."""

    TYPES = ["int", "float", "bool", "char", "string", "[int]", "[string]", "Pair", "Cells",
             "Point", "fn(int) -> int", *ENUMS, *TUPLES, *CONTAINERS]

    def __init__(self, rng, module):
        self.rng = rng
        self.module = module  # the file that has the DECLARATIONS
        self.names = 0
        self.scopes = [[]]  # lists of (name, type, may be assigned)
        self.loops = 0  # loops and lambdas around the current position
        self.can_break = False  # directly inside a loop, and not in a function inside it
        self.lambdas = 0
        self.functions = []  # (name, parameter types, return type), where "T" can be any type

    def fresh(self, prefix):
        self.names += 1
        return f"{prefix}{self.names}"

    def pick(self, type_, assignable=False):
        found = [n for scope in self.scopes for n, t, a in scope if t == type_ and (a or not assignable)]
        return self.rng.choice(found) if found else None

    def literal(self, type_):
        r = self.rng
        if type_ == "int":
            return str(r.choice([0, 1, 2, 3, 7, 100, 127, 128, 129, 32767, 32768, 9223372036854775807,
                                 "0xff", "0b101", "1_000", r.randrange(1000)]))
        if type_ == "float":
            return r.choice(["0.0", "1.0", "0.5", "2.25", "1e300", "0.1", "3.0"])
        if type_ == "bool":
            return r.choice(["true", "false"])
        if type_ == "char":
            return r.choice(["'a'", "'0'", "'\\''", "'\\xff'"])
        if type_ == "string":
            return r.choice(['""', '"a"', '"loonie"', '"\\n"', '"' + "0123456789" * 7 + '"'])
        if type_ == "[int]":
            return "[" + ", ".join(self.literal("int") for _ in range(r.randint(1, 4))) + "]"
        if type_ == "[string]":
            return "[" + ", ".join(self.literal("string") for _ in range(r.randint(1, 3))) + "]"
        if type_ == "Pair":
            return f'Pair({self.literal("int")}, {self.literal("string")}, None)'
        if type_ == "Cells":
            return f'Cells([{self.literal("int")}, {self.literal("int")}])'
        if type_ == "Point":
            return f"Point({', '.join(self.literal('float') for _ in range(4))})"
        if type_ in TUPLES:
            return f"({', '.join(self.literal(t) for t in TUPLES[type_])})"
        if type_ in CONTAINERS:
            return self.container(type_, self.literal)
        if type_ in ENUMS:
            name, inside = r.choice([v for v in ENUMS[type_] if type_ not in v[1]])
            return self.variant(type_, name, [self.literal(t) for t in inside])
        return self.lambda_()

    def container(self, type_, make):
        """Map.of([(1, "a")]), or an empty one"""
        items = [make(CONTAINERS[type_][0]) for _ in range(self.rng.randint(0, 3))]
        return f"{type_}.of([{', '.join(items)}])" if items else f"{type_}.new()"

    def variant(self, type_, name, values):
        """Circle(1.0), Shape.Circle(1.0), Option<int>.Some(1)"""
        type_ = f"Option<{type_[:-1]}>" if type_.endswith("?") else type_
        # Nothing tells what the type parameter is in a bare None.
        owner = f"{type_}." if "<" in type_ or self.rng.random() < 0.3 else ""
        return f"{owner}{name}" + (f"({', '.join(values)})" if values else "")

    def pattern(self, type_, names, depth=0):
        """A random pattern. Adds its variables to `names`, or has none if that is None."""
        r = self.rng
        kind = r.random()
        if kind < 0.2 + 0.2 * depth or type_ not in (*ENUMS, *LITERALS, *TUPLES):
            if names is None or r.random() < 0.3:
                return "_"
            names.append((self.fresh("m"), type_, True))
            return names[-1][0]
        if type_ in TUPLES:
            return f"({', '.join(self.pattern(t, names, depth + 1) for t in TUPLES[type_])})"
        if type_ in LITERALS:
            # Two of them are never the same, or the second could never match.
            return " | ".join(r.sample(LITERALS[type_], 2 if kind > 0.9 else 1))
        chosen = r.sample(ENUMS[type_], 2 if kind > 0.9 else 1)
        names = names if len(chosen) == 1 else None
        return " | ".join(
            name + (f"({', '.join(self.pattern(t, names, depth + 1) for t in inside)})" if inside else "")
            for name, inside in chosen)

    def arms(self, type_, make_body):
        """Arms that cover everything, because the last one takes the rest."""
        arms = []
        for _ in range(self.rng.randint(0, 3)):
            names = []
            pattern = self.pattern(type_, names)
            self.scopes.append(names)
            # With a condition, the arm never makes a later one unreachable.
            condition = self.expr("bool", 1)
            arms.append(f"{pattern} if {condition} => {make_body()},")
            self.scopes.pop()
        if type_ in ENUMS and self.rng.random() < 0.6:
            for name, inside in ENUMS[type_]:
                names = [(self.fresh("m"), t, True) for t in inside]
                self.scopes.append(names)
                values = f"({', '.join(n for n, _, _ in names)})" if inside else ""
                arms.append(f"{name}{values} => {make_body()},")
                self.scopes.pop()
        else:
            arms.append(f"_ => {make_body()},")
        return " ".join(arms)

    def match(self, type_, depth):
        """A match whose value has the type. An arm can also leave a loop."""
        subject = self.rng.choice([*ENUMS, *ENUMS, *LITERALS, *TUPLES])
        def value():
            if self.can_break and self.rng.random() < 0.1:
                return self.rng.choice(["break", "continue"])
            if self.rng.random() < 0.02:
                return f"panic({self.expr('string', 1)})"
            return self.expr(type_, depth)
        def body():
            return self.value_block(value) if self.rng.random() < 0.2 else value()
        # The last value says what the type is, even if all others leave.
        if self.rng.random() < 0.3:
            return f"identity<{type_}>({self.choice(type_, depth, value)})"
        arms = self.arms(subject, body)
        return f"identity<{type_}>(match {self.expr(subject, depth)} {{ {arms} }})"

    def value_block(self, value):
        """{ statements value }, or a way out in the place of the value"""
        self.scopes.append([])
        loops, self.loops = self.loops, 2  # an expression can stand anywhere, so no loops
        can_break, self.can_break = self.can_break, False
        body = self.statement() if self.rng.random() < 0.3 else ""
        self.loops, self.can_break = loops, can_break
        last = value()
        self.scopes.pop()
        return f"{{ {body} {last}{';' if last in ('break', 'continue') else ''} }}"

    def choice(self, type_, depth, value):
        """if ... else ..., with values"""
        names, test = [], self.expr("bool", 1)
        if self.rng.random() < 0.3:
            matched = self.rng.choice([*ENUMS])
            test = f"let {self.one_variant(matched, names)} = {self.expr(matched, 1)}"
        self.scopes.append(names)
        first = self.value_block(value)
        self.scopes.pop()
        other = lambda: self.expr(type_, depth)  # one branch has to say what the type is
        rest = (self.choice(type_, depth, value) if self.rng.random() < 0.2
                else self.value_block(other))
        return f"if {test} {first} else {rest}"

    def lambda_(self, has_type=False):
        name = self.fresh("p")
        # Without a type, the place where it is used or the first return says it.
        gives = " -> int" if has_type or self.rng.random() < 0.5 else ""
        if self.lambdas == 2:
            return f"fn({name}: int){gives} {{ return {name}; }}"
        self.lambdas += 1
        self.scopes.append([(name, "int", True)])
        loops, self.loops = self.loops, 2  # no loops inside, so calls stay cheap
        can_break, self.can_break = self.can_break, False
        body = self.block(1, 2)
        result = self.expr("int", 1)
        self.loops, self.can_break = loops, can_break
        self.lambdas -= 1
        self.scopes.pop()
        return f"fn({name}: int){gives} {{ {body} return {result}; }}"

    def expr(self, type_, depth):
        r = self.rng
        if depth <= 0 or r.random() < 0.15:
            # Strings that grow inside loops would explode, so no variables there.
            name = None if type_ == "string" and self.loops else self.pick(type_)
            return name if name and r.random() < 0.8 else self.literal(type_)
        e = lambda t: self.expr(t, depth - 1)
        calls = [f for f in self.functions if f[2] in (type_, "T")]
        if calls and r.random() < 0.15:
            name, params, result = r.choice(calls)
            any_type = type_ if result == "T" else r.choice(self.TYPES)
            return f"{name}({', '.join(e(any_type if p == 'T' else p) for p in params)})"
        if r.random() < 0.1:
            return self.generic(type_, depth - 1)
        if r.random() < 0.1:
            return self.match(type_, depth - 1)
        if type_ in self.LIBRARY and r.random() < 0.2:
            return self.library(type_, e)
        if type_ in ENUMS:
            name, inside = r.choice(ENUMS[type_])
            return self.variant(type_, name, [e(t) for t in inside])
        if type_ in TUPLES:
            return f"({', '.join(e(t) for t in TUPLES[type_])})"
        if type_ in CONTAINERS:
            return self.container(type_, e)
        if type_ == "Cells":
            return f"Cells([{e('int')}, {e('int')}])"
        if type_ == "Point":
            return f"Point({', '.join(e('float') for _ in range(4))})"
        if type_ == "int":
            divisor = e("int") if r.random() < 0.05 else r.choice(["1", "3", "-1", "10"])
            return r.choice([
                lambda: f"({e('int')} {r.choice('+-*')} {e('int')})",
                lambda: f"({e('int')} {r.choice('/%')} {divisor})",
                lambda: f"({e('int')} {r.choice(['&', '|', '^', '<<', '>>', '>>>'])} {e('int')})",
                lambda: f"{r.choice('-~')}{e('int')}",
                lambda: f"int({e('char')})",
                lambda: f"len({e(r.choice(['string', '[int]', '[string]']))})",
                lambda: f"{e('[int]')}[{r.choice(['0', '0', '0', '1'])}]",
                lambda: f"{e('Pair')}.a",
                lambda: f"{e('(int, string)')}.0",
                lambda: f"{e('Cells')}[{e('int')}]",
                lambda: f"{e('Pair')}.plus({e('int')}).a",
                lambda: f"{e('Color')}.number()",
                lambda: f"int({e('Color')})",
                lambda: f"{e(r.choice(['string', '[int]', 'Color']))}.size()",
                lambda: f"({e(r.choice(['string', 'int', 'char', 'bool', 'Color']))}).hash()",
                lambda: f"int({r.choice(['1.5', '-2.5', e('float')])})",
                lambda: f"math.gcd({e('int')}, {e('int')})",
                lambda: f"{self.pick('fn(int) -> int') or self.lambda_()}({e('int')})",
            ])()
        if type_ == "float":
            return r.choice([
                lambda: f"({e('float')} {r.choice('+-*/')} {e('float')})",
                lambda: f"-{e('float')}",
                lambda: f"float({e('int')})",
                lambda: f"sqrt({e('float')})",
                lambda: f"{e('Point')}.{r.choice('xyzw')}",
                lambda: f"math.{r.choice(['floor', 'ceil', 'round'])}({e('float')})",
            ])()
        if type_ == "bool":
            t = r.choice(["int", "float", "char"])
            # These go through the methods equals and compare.
            equal = r.choice(["[int]", "[string]", "int?", "string?", "Result<int, string>", *TUPLES])
            ordered = r.choice(["string", "[int]", "[string]", "Color", "(int, string)"])
            return r.choice([
                lambda: f"({e(equal)} {r.choice(['==', '!='])} {e(equal)})",
                lambda: f"({e(ordered)} {r.choice(['<', '<=', '>', '>='])} {e(ordered)})",
                lambda: f"isFirst({e(ordered)}, {e(ordered)})",
                lambda: f"({e(t)} {r.choice(['<', '<=', '>', '>=', '==', '!='])} {e(t)})",
                lambda: f"({e('bool')} {r.choice(['&&', '||', '==', '!='])} {e('bool')})",
                lambda: f"!{e('bool')}",
                lambda: f"({e('string')} {r.choice(['==', '!='])} {e('string')})",
                lambda: f"({e('Pair')} {r.choice(['==', '!='])} {e('Pair')})",
                lambda: f"({e('Color')} {r.choice(['==', '!='])} {e('Color')})",
            ])()
        if type_ == "char":
            return r.choice([
                lambda: f"{e('string')}[{r.choice(['0', '0', '1'])}]",
                lambda: f"char({e('int')} & 127)",
            ])()
        if type_ == "string":
            return r.choice([
                lambda: f"({e('string')} + {e('string')})",
                lambda: f'f"{r.choice(["", "x "])}{{{e(r.choice(self.TYPES))}}} y{{{e("int")}}}"',
                lambda: self.slice("string", depth - 1),
                lambda: f"str({e(r.choice(self.TYPES))})",
                lambda: f"{e('Pair')}.b",
                lambda: f"{e('[string]')}[0]",
            ])()
        if type_ == "[int]":
            return r.choice([
                lambda: f"[{e('int')}, {e('int')}]",
                lambda: f"[{e('int')}; {r.randint(1, 5)}]",
                lambda: self.slice("[int]", depth - 1),
            ])()
        if type_ == "[string]":
            return f"[{e('string')}, {e('string')}]"
        if type_ == "Pair":
            return f"Pair({e('int')}, {e('string')}, {e('Pair?')})"
        return self.lambda_()

    # Calls of the prelude by the type of the result. {int} stands for an expression.
    LIBRARY = {
        "int": ["{[int]}.sum()", "{int?}.or({int})", "len({Map<int, string>})", "len({Set<Color>})",
                "{int}.abs()", "min({int}, {int})", "{Result<int, string>}.or({int})",
                "len({string}.words())"],
        "float": ["{float}.abs()", "max({float}, {float})"],
        "bool": ["{string}.contains({string})", "{string}.startsWith({string})",
                 "{[int]}.contains({int})", "{[int]}.any(fn(x) => x > {int})", "{int?}.isSome()",
                 "{Map<int, string>}.has({int})", "{Set<Color>}.has({Color})",
                 "{Set<Color>}.add({Color})", "{Set<Color>}.remove({Color})", "{char}.isLetter()"],
        "char": ["{char}.upper()", "{char}.lower()"],
        "string": ["{string}.upper()", "{string}.trim()", '{string}.replace("a", {string})',
                   "{[string]}.join({string})", "{int}.toBase(7)", "{string?}.or({string})",
                   "{float}.fixed(3)", "{string}.padLeft(9)", "{Map<int, string>}[{int}]"],
        "[int]": ["{[int]}.sorted()", "{[int]}.reversed()", "{[int]}.map({fn(int) -> int})",
                  "{[int]}.filter(fn(x) => x < {int})", "{Map<int, string>}.keys()"],
        "[string]": ['{string}.split("0")', "{string}.lines()", "{[string]}.sorted()",
                     "{Map<int, string>}.values()", "{[int]}.map(fn(x) => str(x))"],
        "int?": ["{string}.toInt()", "{[int]}.indexOf({int})", "{[int]}.largest()",
                 "{[int]}.find(fn(x) => x > {int})", "{int?}.map({fn(int) -> int})",
                 "{Result<int, string>}.ok()"],
        "string?": ["{Map<int, string>}.get({int})", "{Map<int, string>}.remove({int})",
                    "{[string]}.first()", "{Result<int, string>}.err()"],
        "Result<int, string>": ["{int?}.okOr({string})", "{Result<int, string>}.map(fn(x) => x + 1)"],
        "Set<Color>": ["{Set<Color>}.union({Set<Color>})", "{Set<Color>}.difference({Set<Color>})"],
    }
    CHANGES = ["{Map<int, string>}[{int}] = {string};", "{Set<Color>}.add({Color});",
               "{Map<int, string>}.remove({int});", "{Map<int, string>}.clear();", "{[int]}.sort();",
               "{[int]}.reverse();", "{[string]}.sort();", "{[int]}.insert(0, {int});"]

    def library(self, type_, expr):
        call = self.rng.choice(self.LIBRARY[type_])
        # Inside the function of a call such as any, break has no loop to leave.
        can_break, self.can_break = self.can_break, self.can_break and "=>" not in call
        # Parentheses, because -1.abs() is -(1.abs()).
        call = re.sub(r"\{(.*?)\}", lambda hole: f"({expr(hole[1])})", call)
        self.can_break = can_break
        return call

    def change(self, depth):
        """A call that changes a variable of a container type."""
        call = self.rng.choice(self.CHANGES)
        name = self.pick(re.match(r"\{(.*?)\}", call)[1])
        if not name:
            return None
        rest = call[call.index("}") + 1:]
        return name + re.sub(r"\{(.*?)\}", lambda hole: f"({self.expr(hole[1], depth)})", rest)

    def generic(self, type_, depth):
        """A value of the type that goes through a generic function or struct."""
        r = self.rng
        e = lambda t: self.expr(t, depth)
        other = r.choice(self.TYPES)
        name = self.fresh("p")
        self.scopes.append([(name, other, False)])
        loops, self.loops = self.loops, 2
        can_break, self.can_break = self.can_break, False
        body = e(type_)
        self.loops, self.can_break = loops, can_break
        self.scopes.pop()
        return r.choice([
            lambda: f"identity({e(type_)})",
            lambda: f"identity<{type_}>({e(type_)})",
            lambda: f"Two({e(type_)}, {e(other)}).first",
            lambda: f"Two({e(other)}, {e(type_)}).second",
            lambda: f"apply({e(other)}, fn({name}) => {body})",
            lambda: f"choose({e('bool')}, {e(type_)}, {e(type_)})",
            lambda: f"Two({e(other)}, {e(type_)}).swapped().first",
            lambda: f"[{e(type_)}].at({r.choice(['0', '0', e('int')])}, {e(type_)})",
            lambda: f"Two<{other}, {type_}>.of({e(other)}, {e(type_)}).second",
        ])()

    def slice(self, type_, depth):
        r = self.rng
        from_, to = r.choice([("", ""), ("0", ""), ("1", ""), ("", "1"), ("0", "1"), ("", self.expr("int", depth))])
        return f"{self.expr(type_, depth)}[{from_}..{to}]"

    def declare(self, name, type_, assignable=True):
        self.scopes[-1].append((name, type_, assignable))

    def block(self, low, high, loop=False):
        self.scopes.append([])
        self.loops += loop
        can_break, self.can_break = self.can_break, self.can_break or loop
        body = " ".join(self.statement() for _ in range(self.rng.randint(low, high)))
        self.can_break = can_break
        self.loops -= loop
        self.scopes.pop()
        return body

    def build_text(self):
        """A loop that builds strings. Compiled code writes them into one buffer if nobody can
        tell, so here others look on: older versions, copies, lines that were handed over."""
        r = self.rng
        a, b, lines, i = (self.fresh(kind) for kind in ("t", "t", "l", "i"))
        numbers = [i]
        is_calm = r.random() < 0.6  # nothing that keeps an old version, so more gets built

        def piece():
            return r.choice(['"x"', '"some longer text, "', f"str({r.choice(numbers)})",
                             f'f"{{{r.choice(numbers)}}},"', f"str(char(97 + {r.choice(numbers)} % 26))",
                             self.expr("string", 1), *([] if is_calm else [a, b])])

        def test():
            return r.choice([f"{r.choice(numbers)} % {r.randint(2, 4)} == {r.randint(0, 2)}",
                             f"len({r.choice([a, b])}) > {r.randint(0, 90)}", f"{a} == {b}"])

        def steps(depth):
            return " ".join(step(depth) for _ in range(r.randint(1, 3)))

        def step(depth):
            x, y = r.sample([a, b], 2)
            kind = r.randrange(16)
            if kind < 4:
                return f"{x} = {x} + {piece()};"
            if kind < 7:
                return f"{x} += {piece()};"
            if kind == 13 and depth:
                j = self.fresh("i")
                numbers.append(j)
                body = steps(depth - 1)
                numbers.remove(j)
                return f"for {j} in 0..{r.randint(1, 5)} {{ {body} }}"
            if kind > 13 and depth:
                other = f" else {{ {steps(depth - 1)} }}" if r.random() < 0.5 else ""
                return f"if {test()} {{ {steps(depth - 1)} }}{other}"
            p = self.fresh("p")
            if kind == 7:  # somebody else appends to a string that was handed over
                other = f"let {p} = {lines}[len({lines}) - 1] + \"w\";"
                more = f'{x} += {r.choice([chr(34) + "q" + chr(34), piece()])};'
                between = " ".join(r.sample([other, more], 2))
                return f"push({lines}, {x}); {between} print({p}[len({p}) - 1], {x}[len({x}) / 2..]);"
            if kind == 8:  # two ways to go on from the same text
                return (f'let {p} = {x} + "p"; {x} = {x} + "q"; '
                        f"print({p}[len({p}) - 1], {x}[len({x}) - 1]);")
            if kind == 9:  # a longer string is handed over, and this one goes on
                return f"push({lines}, {x} + {piece()});"
            onlookers = [f"{x} = {y};", f"{x} = {y} + {piece()};", f"push({lines}, {x});",
                         f"{x} = {x}[..len({x}) / 2];", f"print({x});"]
            return r.choice([*([] if is_calm else onlookers), f'{x} = "";',
                             f"push({lines}, {x}); {x} = {piece()};",
                             f"if len({x}) > 0 {{ print({x}[len({x}) - 1], {x}[0]); }}",
                             f"if {test()} {{ {r.choice(['break', 'continue'])}; }}"])

        start = r.choice(['""', self.expr("string", 1), '"0123456789" + "0123456789".repeat(7)'])
        text = (f'let {b} = ""; let {a} = {start}; {r.choice([f"{b} = {a};", ""])} let {lines} = [{a}]; '
                f"for {i} in 0..{r.choice([3, 12, 60])} {{ if len({a}) + len({b}) > 3000 {{ break; }} {steps(2)} }} ")
        # What others append now must not show up in anything from the loop.
        c, d = self.fresh("t"), self.fresh("t")
        return (text + f'let {c} = {a} + "1"; let {d} = {a} + "22"; {b} += "3"; '
                f"print({a}, {b}, {c}, {d}, {lines});")

    def change_points(self):
        """Does nearly the same to all fields of a point, which may be the one that it reads."""
        r = self.rng
        a, b = self.pick("Point"), self.pick("Point")
        if not a or r.random() < 0.2:
            a = self.fresh("p")
            text = f"let {a} = {self.expr('Point', 1)};"
            self.declare(a, "Point")
            return text
        m, d, factor = self.fresh("m"), self.fresh("d"), self.expr("float", 1)
        inner, outer = r.choice("+-*/"), r.choice("+-*/")
        change = r.choice([
            f"{a}.F = {a}.F {outer} {b}.F {inner} {m};",
            f"{a}.F = {b}.F;",
            f"{a}.F = {b}.N {inner} {m};",
            f"{a}.F = {m} {outer} -{a}.F {inner} sqrt({b}.F);",
            f"{a}.F = {m} / {b}.F {outer} {a}.N * {b}.N {inner} {m};",
            f"let {d}F = {a}.F - {b}.F; {a}.F = {d}F {outer} {m}; {b}.F = {d}F {inner} {d}F;"])
        if r.random() < 0.2:
            # A division, two neighbours that are stored at once, and work that did not need it.
            # Nobody can tell in advance whether it is one point or two.
            c, at = self.fresh("p"), r.randint(0, 2)
            stores = " ".join(f"{a}.{f} = {c}.{f} {inner} {d};" for f in "xyzw"[at:at + 2])
            return (f"{{ let {c} = [{a}, {b}][{self.expr('int', 1)} & 1]; let {m} = {factor}; "
                    f"let {d} = {m} / {b}.{r.choice('xyzw')}; {stores} "
                    f"print({d} + {c}.{r.choice('xyzw')} * {m}, {a}.x, {a}.y, {a}.z, {a}.w); }}")
        if r.random() < 0.2:
            # In a loop, the same number as a factor and as something else. Compiled code can keep
            # it once in a register, or twice in one for two floats.
            c, number, first = self.fresh("p"), r.choice(["3.0", "0.1", "-2.5"]), r.choice("+-/")
            change = r.choice([f"({c}.F {first} {number}) * {number}",
                               f"{number} {first} {c}.F {r.choice('+-')} {c}.F * {number}",
                               f"{number} {first} {b}.F {r.choice('+-')} {c}.N * {b}.N * {number}"])
            lines = [f"{c}.{f} = {change.replace('F', f).replace('N', 'yzwx'['xyzw'.index(f)])};"
                     for f in "xyzw"[r.choice([0, 0, 1, 2]):]]
            return (f"{{ let {c} = [{a}, {b}][{self.expr('int', 1)} & 1]; "
                    f"for {self.fresh('i')} in 0..{r.randint(1, 3)} {{ {' '.join(lines)} }} "
                    f"print({c}.x, {c}.y, {c}.z, {c}.w); }}")
        fields = "xyzw"[r.randint(0, 2):]
        lines = [change.replace("F", f).replace("N", "yzwx"["xyzw".index(f)]) for f in fields]
        if r.random() < 0.3:
            r.shuffle(lines)
        if r.random() < 0.3:
            self.scopes.append([])
            lines.insert(r.randint(0, len(lines)), self.statement())
            self.scopes.pop()
        sums = " + ".join(f"{a}.{f} * {b}.{f}" for f in fields)
        shown = ", ".join(f"{p}.{f}" for p in (a, b) for f in "xyzw")
        return f"{{ let {m} = {factor}; {' '.join(lines)} print({sums}, {shown}); }}"

    def load_behind_check(self):
        """A division, and a product that does not need it. But a factor of the product may only be
        read behind a check that comes after the division: sometimes the index is so large that there
        is no memory. The check of one item is good for its neighbours, too."""
        r = self.rng
        items, i, before, m, d = (self.fresh(prefix) for prefix in "viimd")
        size, least = r.randint(2, 5), r.randint(1, 2)
        # Out of an array, so that the compiler does not know them.
        last = r.choice([f"{size - 1}"] * 3 + [f"{size}", f"{r.randint(1, 9)} * 1000000000000"])
        first, second = r.sample([f"{items}[{i}]", f"{items}[{before}]"], 2)
        return (f"{{ let {items} = [{self.expr('float', 1)}; {size}]; {items}[1] = 1.5; "
                f"for {i} in [0, 1, {self.expr('int', 1)} & 1, {last}] {{ if {i} >= {least} {{ "
                f"let {before} = {i} - {r.randint(1, least)}; let {m} = {items}[{i} & 1]; "
                f"let {d} = {m} / ({m} + float({before})); "
                f"print({first} {r.choice('+-*')} {d} + {second} {r.choice('+-*')} {m}); }} }} }}")

    def late_index(self):
        """Indexes that turn out to be constants so late that only the last passes see it, in accesses
        without a check of their own: another access or a condition has done it already."""
        r = self.rng
        name, box, k, n, i, total = (self.fresh(kind) for kind in "fvmait")
        kind = r.choice(["int", "int", "float", "bool", "char"])
        count = r.randint(3, 6)
        items = f"{box}.first"
        value = f'"{"loonie"[:count]}"' if kind == "char" else (
            f"[{', '.join(self.literal(kind) for _ in range(count))}]")
        base = r.choice([0, 1, 1, 2, -1, count, 1000, -1000, 10**6, -10**6])
        # The way that is never taken. It keeps the index from being a constant from the start.
        other = base + r.choice([0, 1, 1, -1])

        def index(place):
            by = place - base
            return f"{k} {'+' if by >= 0 else '-'} {abs(by)}" if by or r.random() < 0.2 else k

        def use(place):
            at = f"{items}[{index(place)}]"
            if kind != "char" and r.random() < 0.4:
                return f"{at} = {self.expr(kind, 1)};"
            return r.choice([f"print({at});", f"{total} += f\"{{{at}}} \";"])

        places = [r.randrange(count) for _ in range(r.randint(1, 4))]
        if r.random() < 0.5:  # the largest one first, so that the others need no check
            places.sort(reverse=True)
        # A loop around all this is none for the function.
        can_break, self.can_break = self.can_break, False
        uses = " ".join(use(place) for place in places)
        self.can_break = can_break
        low, high = base - min(places), base - max(places)
        test = r.choice(["", "", f"{k} >= {low} && {k} < len({items}) + {high}",
                         f"{index(min(places))} >= 0 && {index(max(places))} < len({items})"])
        if test:
            uses = f"if {test} {{ {uses} }}"
        between = r.choice(["", f"for {i} in 0..{n} {{ print({i}); }}"])
        return (f"fn {name}({n}: int) {{ let {box} = Two({value}, 0); let {total} = \"\"; "
                f"for {i} in 0..{n} {{ if {i} == 1 {{ {items} = {items}; }} }} let {k} = {other}; "
                f"if len({items}) == {count} {{ {k} = {base}; print({n}); }} else {{ print({k}); }} "
                f"{between} {uses} print({total}, {items}); }} {name}({r.randint(0, 4)});")

    def walk_items(self):
        """Loops whose index is nearly always inside of the array. Compiled code has no check where
        that can be proved, so a wrong proof reads something else instead of reporting an error."""
        r = self.rng
        xs, i, j, m, total, rounds = (self.fresh(kind) for kind in "vijmts")
        count = f"len({xs})"

        def nearly(text):
            return text + r.choice([*[""] * 8, " - 1", " + 1"])

        def step(name, sign):
            return f"{name} {sign}= {r.choice([1, 1, 1, 1, 2])};"

        read = f"{total} = {total} * 3 + {xs}[INDEX];"
        surprise = r.choice([*[""] * 8, f"push({xs}, 1);", f"pop({xs});"])
        kind = r.randrange(3)
        if kind == 0:
            low = r.choice(["0", "0", "0", "1", "2", "-1", f"{self.expr('int', 1)} % 4"])
            high = nearly(r.choice([count, count, count, f"{count} / 2", f"{self.expr('int', 1)} % 7"]))
            index = nearly(r.choice([
                i, i, f"{i} / 2", f"{count} - 1 - {i}", f"{count} - {i} - 1", f"({i} + {count}) / 2",
                f"{i} + ({count} - {i}) / 2", f"{i} % {count}"]))
            loop = f"for {i} in {low}..{high} {{ {read.replace('INDEX', index)} {surprise} }}"
        else:
            high = r.choice([count, f"{count} - 1", nearly(count), nearly(count), str(2**63 - 1)])
            test = f"{i} {r.choice(['<', '<', '<='])} {j}"
            if kind == 1:  # from both ends
                body = [read.replace("INDEX", nearly(i)), read.replace("INDEX", nearly(j)),
                        step(i, "+"), step(j, "-"), surprise]
                r.shuffle(body)
            else:
                middle = nearly(r.choice([
                    f"{i} + ({j} - {i}) / 2", f"({i} + {j}) / 2", f"({j} - {i}) / 2 + {i}",
                    f"{i} + ({j} - {i} >> 1)", f"({i} + {j}) >>> 1"]))
                body = [f"let {m} = {middle};", read.replace("INDEX", m), surprise,
                        f"if {xs}[{m}] < {r.randint(0, 25)} {{ {i} = {nearly(m)} + 1; }}",
                        f"else {{ {j} = {nearly(m)}; }}"]
            limit = f"{rounds} += 1; if {rounds} > 9 {{ break; }}"
            start = r.choice(["0", "0", "0", "0", "1", "-1"])
            loop = (f"let {i} = {start}; let {j} = {high}; let {rounds} = 0; "
                    f"while {test} {{ {' '.join(body)} {limit} }} print({i}, {j});")
        items = "[2, 3, 5, 7, 11, 13, 17, 19, 23]"
        return (f"{{ let {xs} = {items}[..{r.choice([0, 1, 2, 5, 9])}]; let {total} = 0; "
                f"{loop} print({total}); }}")

    def reuse_neighbours(self):
        """Loops whose rounds need what the round before has read, written or computed. Two names can
        stand for the same array or the same point, and then a write through one changes the other."""
        r = self.rng
        xs, ys, p, q, i, total, m = (self.fresh(kind) for kind in "vvppivm")
        text, way = self.fresh("v"), self.fresh("i")
        steps_back = r.random() < 0.15  # and then `continue` would never end
        times = r.choice(["", "", "", "", "", "2 * "])

        def index():
            offset = r.choice([-2, -1, -1, 0, 0, 0, 1, 1, 2])
            return f"{times}{i}" + (f" {'+' if offset > 0 else '-'} {abs(offset)}" if offset else "")

        def value(depth=0):
            kind = r.random()
            if depth < 2 and kind < 0.45:
                return f"({value(depth + 1)} {r.choice('++-*^&|')} {value(depth + 1)})"
            byte = f"int({text}[{r.choice([way, way, f'{way} + 1', index()])}])"
            return r.choice([f"{r.choice([xs, ys])}[{index()}]"] * 5 + [byte] +
                            [i, total, f"{i} * {i}", f"{i} * 7", f"({i} + 1) * 7", f"{r.randint(0, 9)}",
                             f"int({r.choice([p, q])}.{r.choice('xy')} * 0.5)"])

        def step(depth=0):
            kind = r.random()
            if kind < 0.35:
                return f"{r.choice([xs, ys])}[{index()}] = {value()};"
            if kind < 0.60:
                return f"{total} = {total} * 3 + {value()};"
            if kind < 0.75:
                a, field = r.choice([p, q]), r.choice("xy")
                return (f"{a}.{field} = {r.choice([p, q])}.{r.choice('xy')} {r.choice('+-*')} "
                        f"{r.choice([f'{p}.x', f'{q}.y', f'float({i})', '0.5'])};")
            if kind < 0.80:
                return f"{r.choice([xs, ys])}[{total} & 7] = {value()};"
            if kind < 0.83:
                return r.choice([f"push({xs}, {i});", f"pop({ys});", f"print({total});",
                                 f"{text} += \"{r.choice(['z', 'yz'])}\";"])
            if depth == 0:
                body = " ".join(step(1) for _ in range(r.randint(1, 2)))
                leave = r.choice([*[""] * 6, " continue;" if not steps_back else "", " break;"])
                return f"if {value()} {r.choice(['<', '==', '>='])} {value()} {{ {body}{leave} }}"
            return f"let {self.fresh('m')} = {value()};"

        body = " ".join(step() for _ in range(r.randint(1, 5)))
        low, high = r.choice([(2, 9)] * 6 + [(1, 9), (0, 9), (2, 10), (2, 12), (3, 3)])
        loop = f"for {i} in {low}..{high} {{ {body} }}"
        if steps_back:
            loop = f"let {i} = {high}; while {i} > {low} {{ {body} {i} -= {r.choice([1, 1, 2])}; }}"
        size = 24 if times else 12
        numbers = lambda: ", ".join(str(r.randint(-9, 99)) for _ in range(size))
        point = lambda: f"Point({', '.join(str(r.randint(-3, 9) / 2) for _ in range(4))})"
        # Out of arrays, in four ways, so that the compiler does not know which of them are the same.
        points = self.fresh("v")
        return (f"{{ let {m} = [[{numbers()}], [{numbers()}]]; let {points} = [{point()}, {point()}]; "
                f"for {way} in 0..4 {{ let {xs} = {m}[{way} & 1]; let {ys} = {m}[{way} >> 1]; "
                f"let {p} = {points}[{way} >> 1]; let {q} = {points}[{way} & 1]; let {total} = 1; "
                f"let {text} = [\"abcdefghijkl\", \"pq\"][{way} & {r.choice('0001')}]; {loop} "
                f"print({total}, {xs}, {ys}, {p}.x, {p}.y, {q}.x, {q}.y, {text}); }} }}")

    def change_numbers(self):
        """Loops over arrays of floats or ints, of which compiled code does several rounds at once.
        They calculate, add up, count, and look for the best number, some only under a condition. Some
        of the arrays are the same one, some indexes are shifted, and some arrays end too early."""
        r = self.rng
        type_ = r.choice(["float", "int"])
        numbers, operators, few = {
            "float": (["1.5", "-2.0", "0.0", "-0.0", "3.25", "1e300", "0.1", "7.0", "0.0 / 0.0"],
                      "+-*/", ["0.5", "-3.0"]),
            "int": (["1", "-2", "0", "3", "9223372036854775807", "255", "-70000"], "+-+-&|^*", ["5", "-3"]),
        }[type_]
        names = [self.fresh("v") for _ in range(3)]
        sums = [self.fresh("n") for _ in range(2)]
        best, count = self.fresh("b"), self.fresh("k")
        i, m, t = (self.fresh(kind) for kind in "imt")
        size = r.choice([r.randint(0, 14), r.randint(7, 11), r.randint(15, 35)])
        shifts, locals_ = [0], []

        def item():
            if r.random() < 0.08:
                return f"{r.choice(names)}[{r.randint(0, 1)}]"
            shift = r.choice([0, 0, 0, 0, 0, 0, 1, -1, 2])
            shifts.append(shift)
            sign = "-" if shift < 0 else "+"
            return f"{r.choice(names)}[{f'{i} {sign} {abs(shift)}' if shift else i}]"

        def value(depth):
            kind = r.randrange(9) if depth else r.randrange(4)
            if kind < 3:
                return r.choice([item(), item(), item(), m, few[0],
                                 f"float({i})" if type_ == "float" else i, *locals_])
            if kind == 3:
                return item()
            if kind == 4:
                name = "sqrt" if type_ == "float" else ""
                return r.choice([f"-{value(depth - 1)}", f"{name}({value(depth - 1)})"])
            return f"({value(depth - 1)} {r.choice(operators)} {value(depth - 1)})"

        def test():
            sign = r.choice(["<", "<=", ">", ">=", "==", "!="])
            one = f"{value(1)} {sign} {r.choice([m, few[1], item()])}"
            if r.random() < 0.3:
                one += f" {r.choice(['&&', '||'])} {item()} {r.choice('<>')} {r.choice(numbers)}"
            return f"!({one})" if r.random() < 0.15 else one

        def add():
            if r.random() < 0.4:
                return f"{count} {r.choice(['+=', '+=', '-='])} {r.choice(['1', '1', '1', '3'])};"
            return f"{r.choice(sums)} {r.choice(['+=', '+=', '+=', '-='])} {value(1)};"

        better = r.choice([">", "<", ">=", "<="])  # nearly always the same one in all of the loop

        def compete():
            number, sign = value(r.choice([0, 0, 1])), better if r.random() < 0.95 else r.choice("<>")
            other = {">": "<", "<": ">", ">=": "<=", "<=": ">="}[sign]
            both = r.choice([f"{best}, {number}", f"{number}, {best}"])
            return r.choice([
                f"if {number} {sign} {best} {{ {best} = {number}; }}",
                f"if {best} {other} {number} {{ {best} = {number}; }}",
                f"if !({number} {sign} {best}) {{ {best} = {number}; }}",
                f"{best} = {'max' if '>' in sign else 'min'}({both});"])

        def improve():
            at, number = item(), value(1)
            more = add() if r.random() < 0.2 else ""
            return (f"if {r.choice([at, item()])} {r.choice(['<', '<=', '>', '=='])} {number} "
                    f"{{ {at} = {r.choice([number, number, value(1)])}; {more} }}")

        steps = []
        for _ in range(r.choice([1, 1, 2, 2, 3])):
            kind = r.random()
            if kind < 0.15:
                steps.append(f"let {t}{len(steps)} = {value(2)};")
                locals_.append(f"{t}{len(steps) - 1}")
            elif kind < 0.35:
                steps.append(add())
            elif kind < 0.5:
                rest = f" else {{ {add()} }}" if r.random() < 0.3 else ""
                steps.append(f"if {test()} {{ {add()} }}{rest}")
            elif kind < 0.7:
                steps.append(compete())
            elif kind < 0.8:
                steps.append(f"{item()} = {r.choice(['max', 'min'])}({value(1)}, {value(1)});")
            elif kind < 0.85:
                steps.append(f"if {test()} {{ {item()} = {value(1)}; }}")
            elif kind < 0.92:
                steps.append(improve())
            else:
                steps.append(f"{item()} {r.choice(['=', '=', '+=', '*='])} {value(2)};")
        low, high = -min(shifts), f"{size} - {max(shifts)}" if max(shifts) else str(size)
        if r.random() < 0.15:
            low, high = r.choice([0, 1, -1]), r.choice([f"len({names[0]})", str(size + 1)])
        arrays = []
        for name in names:
            items = ", ".join(r.choice(numbers)
                              for _ in range(max(0, size + r.choice([0, 0, 0, 0, 0, 0, 1, 3, -1]))))
            arrays.append(f"let {name}: [{type_}] = {names[0] if arrays and r.random() < 0.2 else f'[{items}]'};")
        starts = " ".join(f"let {name} = {r.choice(numbers)};" for name in [*sums, best])
        starts += f" let {count} = 0;"
        return (f"{{ let {m} = {r.choice([*few, self.expr(type_, 1)])}; {' '.join(arrays)} {starts} "
                f"for {i} in {low}..{high} {{ {' '.join(steps)} }} "
                f"print({', '.join([*names, *sums, best, count])}); }}")

    def count_bytes(self):
        """Loops that count characters or bools, of which compiled code does sixteen rounds at once.
        A few do something else as well, and a few texts end too early."""
        r = self.rng
        text, other, flags, i, limit = (self.fresh(kind) for kind in "stfim")
        counters = [self.fresh("n") for _ in range(r.randint(1, 3))]
        size, shifts = r.choice([0, 1, 15, 16, 17, 18, 31, 32, 33, 34, r.randint(0, 60)]), [0]

        def item(name):
            shift = r.choice([0, 0, 0, 0, 0, 1, -1, 2])
            shifts.append(shift)
            sign = "-" if shift < 0 else "+"
            return f"{name}[{f'{i} {sign} {abs(shift)}' if shift else i}]"

        def test(depth):
            if depth and r.random() < 0.6:
                if r.random() < 0.2:
                    return f"!({test(depth - 1)})"
                return f"({test(depth - 1)} {r.choice(['&&', '||'])} {test(depth - 1)})"
            kind = r.randrange(6)
            if kind == 0:
                return item(flags)
            if kind == 1:
                return f"{item(text)} {r.choice(['==', '!=', '<', '<='])} {item(other)}"
            if kind == 2:
                number = r.choice([limit, limit, "0", "97", "255", "256", "-1"])
                return f"int({item(text)}) {r.choice(['==', '!=', '<', '<=', '>', '>='])} {number}"
            letter = r.choice(["'a'", "'b'", "'c'", "' '", "'\\0'", "'~'", "char(200)",
                               "char(255)"])
            return f"{item(text)} {r.choice(['==', '!=', '<', '<=', '>', '>='])} {letter}"

        def step(depth):
            name = r.choice(counters)
            more = f"{name} += {r.choice([1] * 12 + [2, -1])};"
            if r.random() < 0.04:
                more = r.choice([f"{name} = {i};", "break;", f"print({i});"])
            if not depth or r.random() < 0.1:
                return more
            rest = f" else {{ {step(depth - 1) if r.random() < 0.6 else ''} }}"
            return f"if {test(2)} {{ {step(depth - 1)} }}{rest if r.random() < 0.5 else ''}"

        body = " ".join(step(2) for _ in range(r.randint(1, 2)))
        low, high = -min(shifts), f"{size} - {max(shifts)}" if max(shifts) else str(size)
        if r.random() < 0.15:
            low, high = r.choice([0, 1, -1]), r.choice([f"len({text})", str(size + 1)])
        step_, start = r.choice([1, 3, 7, 85]), r.choice([0, 30, 90, 97, 120, 250])
        texts = []
        for name in (text, other):
            letters = r.choice([f"char(({start} + {i} * {step_}) % 256)",
                                f'"abc ~"[{i} * {step_} % 5]'])
            length = max(0, size + r.choice([0, 0, 0, 0, 0, 0, 1, 20, -1]))
            texts.append(f'let {name} = ""; for {i} in 0..{length} {{ {name} += str({letters}); }}')
        return (f"{{ {' '.join(texts)} let {flags}: [bool] = []; "
                f"for {i} in 0..{size} {{ push({flags}, {i} * {step_} % 3 == 1); }} "
                f"let {limit} = {self.expr('int', 1)}; "
                f"{' '.join(f'let {name} = {r.choice([0, 0, 0, 5])};' for name in counters)} "
                f"for {i} in {low}..{high} {{ {body} }} print({', '.join(counters)}); }}")

    def tested_number(self):
        """A number that is a constant on one of the ways to a loop, and one that would not work in
        what the loop does with it. The loop tests that first, so nothing may leave it."""
        r = self.rng
        number, goes, total, i = (self.fresh(prefix) for prefix in ("v", "v", "v", "i"))
        bad, test, use = r.choice([
            ("0", f"{number} != 0", f"{self.expr('int', 1)} {r.choice('/%')} {number}"),
            (r.choice(["-1", "256", "9999999"]), f"{number} >= 0 && {number} < 256",
             f"len(str(char({number})) + {self.literal('string')})"),
            (r.choice(["-1", "3", "9999999"]), f"{number} >= 0 && {number} < 3",
             f"[7, 8, 9][{number}]"),
        ])
        other = r.choice(["", f" else {{ {total} += {i}; }}"])
        return (f"{{ let {number} = {bad}; let {goes} = {self.expr('bool', 1)}; let {total} = 0; "
                f"if {self.expr('bool', 2)} {{ {number} = {self.expr('int', 1)}; {goes} = false; }} "
                f"if {goes} {{ for {i} in 0..{r.randint(1, 4)} {{ "
                f"if {test} {{ {total} += {use}; }}{other} }} }} print({total}); }}")

    def growing_array(self):
        """A loop that pushes and pops. Native code keeps the length in a register meanwhile, and
        makes room for all rounds that are left. But the array can have a second name, a function
        can see it or change it, and an error or a break can end the loop at any time."""
        r = self.rng
        a, b, i, total = (self.fresh(prefix) for prefix in ("v", "v", "i", "v"))
        item = r.choice(["int", "int", "float", "bool", "char", "string"])
        rounds = r.choice([0, 1, 2, 4, 5, 9, 20, 33, 60])
        if self.loops == 0 and r.random() < 0.1:
            rounds = r.choice([300, 520, 1100])  # more than it makes room for at once

        def value():
            if item == "int" and r.random() < 0.7:
                return r.choice([i, f"{i} * {i}", f"{total} & 255"])
            return self.literal(item)

        def new():
            return r.choice(["[]"] * 4 + [f"[{self.literal(item)}; {r.choice([1, 3, 4, 17])}]",
                                          f"[{self.literal(item)}, {self.literal(item)}]"])

        def step(depth):
            x = r.choice([a, a, a, b])
            kind = r.choice(["push"] * 5 + ["if", "if", "pop", "pop", "length", "length", "last",
                                           "item", "call", "print", "name", "new", "loop", "break",
                                           "slice", "error"])
            if kind == "if" and depth:
                other = f" else {{ {step(depth - 1)} }}" if r.random() < 0.4 else ""
                return f"if {i} % {r.randint(2, 5)} == {r.randint(0, 2)} {{ {step(depth - 1)} }}{other}"
            if kind == "pop":
                return r.choice([f"if len({x}) > {r.randint(0, 3)} {{ pop({x}); }}"] * 5 +
                                [f"pop({x});"])
            if kind == "length":
                return f"{total} += len({x});"
            if kind == "last":
                return f"if len({x}) > 0 {{ {x}[len({x}) - 1] = {x}[{i} % len({x})]; }}"
            if kind == "item":
                return f"if {i} < len({x}) {{ {x}[{i}] = {value()}; }}"
            if kind == "call":
                return f"{total} += added({x}, {value()}, {r.randint(0, 2)});"
            if kind == "print":
                return f"if {i} % 16 == 3 {{ print(len({x})); }}"
            if kind == "name":  # from here on, there is one array with two names
                return f"if {i} == {r.randint(0, 6)} {{ {b} = {a}; }}"
            if kind == "new":
                return f"if {i} == {r.randint(0, 9)} {{ {x} = {new()}; }}"
            if kind == "loop" and depth:
                j = self.fresh("i")
                return f"for {j} in 0..{r.choice(['3', '5', f'{i} & 7'])} {{ {step(0)} }}"
            if kind == "break":
                return f"if {i} == {r.randint(1, 30)} {{ {r.choice(['break;', 'break;', 'continue;'])} }}"
            if kind == "slice":
                return f"if {i} == {r.randint(1, 9)} {{ {b} = {x}[..len({x}) / 2]; }}"
            if kind == "error" and r.random() < 0.2:
                return f"{x}[{i} + {r.randint(0, 9)}] = {value()};"
            return f"push({x}, {value()});"

        body = " ".join(step(2) for _ in range(r.randint(1, 4)))
        known = [name for name in [self.pick(f"[{item}]")] if name]
        first = r.choice([new()] * 5 + known)
        second = r.choice([new(), new(), a] + known)
        head = f"for {i} in 0..{rounds}"
        if r.random() < 0.2:
            head = f"let {i} = -1; while {i} < {rounds} && len({a}) < 2000"
            body = f"{i} += 1; {body}"
        return (f"{{ let {a}: [{item}] = {first}; let {b}: [{item}] = {second}; let {total} = 0; "
                f"{head} {{ {body} }} print({total}, len({a}), len({b}), {a}[..min(len({a}), 9)], "
                f"{b}[len({b}) - min(len({b}), 9)..]); }}")

    def kept_arrays(self):
        """Arrays of all sizes, of which some are kept and some are dropped. Short ones have their
        items right behind them until they grow, and large ones ask the system for huge pages.
        After those, there can be a time that needs little, so that memory goes back."""
        r = self.rng
        kept, new, i, total = (self.fresh(prefix) for prefix in ("v", "v", "i", "v"))
        item = r.choice(["int", "int", "float", "char", "string"])
        size = r.choice([0, 1, 2, 3, 7, 8, 15, 16, 17, 59, 60, 61, 100, 511, 512, 513, 4096, 4097])
        rounds = r.choice([1, 5, 20, 40])
        if self.loops == 0 and item in ("int", "float", "char") and r.random() < 0.15:
            size, rounds = r.choice([262144, 300000, 700000]), r.choice([2, 4, 6])
        make = r.choice([f"[{self.literal(item)}; {size}]"] * 4 +
                        [f"[{self.literal(item)}; {i} * {size} / {rounds}]",
                         f"[{', '.join(self.literal(item) for _ in range(r.randint(1, 9)))}]"])
        steps = [f"if len({new}) > 0 {{ {new}[{i} * 7919 % len({new})] = {self.literal(item)}; }}",
                 f"push({new}, {self.literal(item)});",
                 f"if len({kept}) > 2 {{ push({kept}[{i} % 3], {self.literal(item)}); }}",
                 f"{new} = {new}[len({new}) / 3..];",
                 f"if len({kept}) > {r.randint(1, 6)} {{ {total} += len(pop({kept})); }}"]
        keep = r.choice([f"push({kept}, {new});", f"if {i} % 3 == 0 {{ push({kept}, {new}); }}"])
        between = " ".join(r.sample(steps, r.randint(0, 3)))
        later = ""
        if size > 100000 and r.random() < 0.7:
            later = (f" {{ let {new} = [{self.literal(item)}]; for {i} in 0..{r.choice([3000, 300000])} "
                     f"{{ {new} = [{self.literal(item)}; {r.choice([400, 500])}]; "
                     f"{new}[{i} % 400] = {self.literal(item)}; }} print({new}[..3], len({new})); }}")
        return (f"{{ let {kept}: [[{item}]] = []; let {total} = 0; for {i} in 0..{rounds} {{ "
                f"let {new} = {make}; {between} {keep} }} "
                f"for {new} in {kept} {{ {total} = {total} * 31 + len({new}); "
                f"if len({new}) > 0 {{ print({new}[0], {new}[len({new}) / 2], "
                f"{new}[len({new}) - 1]); }} }} print({total}); }}{later}")

    def peaks(self):
        """Needs much memory, drops it, needs little for a while, and grows again. The free pages go
        back to the system meanwhile, and an array that is still alive may lose none of its items.
        A page that went back too early would be full of zeros, so no item is one."""
        r = self.rng
        alive, big, new, total = (self.fresh(prefix) for prefix in ("v", "v", "v", "v"))
        wave, i, j = (self.fresh("i") for _ in range(3))
        size, count = r.choice([(3, 9000), (12, 6000), (55, 3000), (62, 3000), (200, 1000),
                                (511, 600), (513, 600), (900, 500), (5000, 60), (5000, 500),
                                (40000, 20), (270000, 1), (270000, 9)])
        waves = r.choice([1, 2, 2, 3, 5]) if self.loops == 0 else 1
        if self.loops > 0:
            count = min(count, 50)
        value = f"{wave} * 1000 + {i} + 1"
        make = r.choice([f"[{value}; {size}]"] * 3 + [f"[{value}; {r.randint(1, 9)}]"])
        steps = [f"if {i} % {r.choice([7, 100, 499])} == 3 {{ push({alive}, {big}[{i}]); }}",
                 f"for {j} in 0..{r.choice([1, 5, 200])} {{ push({big}[{i}], {j} + 1); }}",
                 f"if {i} > 9 {{ {big}[{i} - 9] = [{i}]; }}",
                 f"{total} += len({big}[{i} / 2]);"]
        peak = (f"{{ let {big}: [[int]] = []; for {i} in 0..{count} {{ push({big}, {make}); "
                f"{' '.join(r.sample(steps, r.randint(0, 3)))} }} "
                f"push({alive}, {big}[len({big}) / 2]); {total} += {big}[len({big}) - 1][0]; }}")
        rounds = r.choice([0, 100, 3000, 3000, 20000])
        if self.loops == 0 and r.random() < 0.05:
            rounds = 300000
        small = r.choice([10, 100, 400, 500])
        steps = [f"if {i} % {r.choice([997, 2500])} == 5 {{ push({alive}, {new}); }}",
                 f"if {i} % 1000 == 7 && len({alive}) > 3 {{ pop({alive}); }}",
                 f"if {i} % 500 == 9 {{ push({alive}[{i} % len({alive})], {i} + 1); }}"]
        wait = (f"for {i} in 0..{rounds} {{ let {new} = [{i} + 1; {small}]; "
                f"{total} = ({total} + {new}[{i} % {small}]) & 0xffffff; "
                f"{' '.join(r.sample(steps, r.randint(0, 3)))} }}")
        return (f"{{ let {alive}: [[int]] = []; let {total} = 0; for {wave} in 0..{waves} {{ "
                f"{peak} {wait} }} for {big} in {alive} {{ for {new} in {big} {{ "
                f"if {new} == 0 {{ print(\"lost\"); }} {total} = ({total} * 31 + {new}) & 0xffffff; }} "
                f"}} print({total}, len({alive})); }}")

    def missing_object(self):
        """An object that can be missing, and a loop that reads it if it is there. Its fields become
        variables, with null in them if it is missing. So no read may move in front of the test."""
        r = self.rng
        name, inside, total, i = (self.fresh(prefix) for prefix in ("v", "m", "v", "i"))
        rounds = r.choice([1, 2, 4, 9, 20, 35])
        if r.random() < 0.4:  # a loop that can do several rounds at once
            item = r.choice(["int", "float", "bool", "char"])
            type_ = f"Two<[{item}], [{item}]>"
            array = lambda: f"[{self.expr(item, 1)}; {rounds + r.choice([0] * 12 + [3, -1])}]"
            start = "0.0" if item == "float" else "0"

            def add():
                where = f"{inside}.{r.choice(['first', 'second'])}[{i}]"
                if item in ("bool", "char"):  # counted, which goes for sixteen bytes at once
                    test = where if item == "bool" else f"{where} == {self.literal('char')}"
                    return f"if {test} {{ {total} += 1; }}"
                test = r.choice(["", f"if {inside}.first[{i}] < {inside}.second[{i}] "])
                return f"{test}{{ {total} += {where}; }}"

            first = (f"{total} += all[{i}];" if item in ("int", "float") else
                     f"if all[{i}] == {self.literal(item)} {{ {total} += 1; }}")
            return (f"{{ let {name}: {type_}? = None; let {total} = {start}; let all = {array()}; "
                    f"if {self.expr('bool', 2)} {{ {name} = Some(Two({array()}, {array()})); }} "
                    f"for {i} in 0..{rounds} {{ {first} "
                    f"if let Some({inside}) = {name} {{ {add()} }} }} print({total}, all[0]); }}")
        items = lambda: self.expr("[int]", 1)
        text = lambda: self.expr("string", 1)
        a, b = self.fresh("m"), self.fresh("m")
        # The type, how to make one without the object and with it, and the patterns for what may be
        # there: each with the names of an array and of a string, as far as it has them.
        type_, nothing, makes, patterns = r.choice([
            ("Two<[int], string>?", "None", [lambda: f"Some(Two({items()}, {text()}))"],
             [(f"Some({inside})", f"{inside}.first", f"{inside}.second")]),
            ("Two<Two<[int], string>, int>?", "None",
             [lambda: f"Some(Two(Two({items()}, {text()}), 1))"],
             [(f"Some({inside})", f"{inside}.first.first", f"{inside}.first.second")]),
            ("([int], string)?", "None", [lambda: f"Some(({items()}, {text()}))"],
             [(f"Some(({a}, {b}))", a, b)]),
            ("Result<[int], string>", f"Err({text()})",
             [lambda: f"Ok({items()})", lambda: f"Err({text()})"],
             [(f"Ok({a})", a, None), (f"Err({b})", None, b)]),
            ("Thing", "Nothing",
             [lambda: f"Numbers({items()})", lambda: f"Label({text()})",
              lambda: f"Both({items()}, {text()})"],
             [(f"Numbers({a})", a, None), (f"Label({b})", None, b), (f"Both({a}, {b})", a, b)]),
        ])
        make = lambda: r.choice(makes)()

        def use(array, string):
            part = r.choice([p for p in (array, string) if p])
            number = "{}" if part == array else "int({})"
            uses = [
                f"{total} += len({part});",
                f"if {i} < len({part}) {{ {total} += {number.format(f'{part}[{i}]')}; }}",
                f"{total} += 100 / {r.choice(['len({0})', *['(len({0}) | 1)'] * 5]).format(part)};",
                f"if len({part}) != 0 {{ {total} += {i} % len({part}); }}",
                f"for x in {part} {{ {total} = {total} * 3 + {number.format('x')} & 65535; }}",
                f"if {total} > {r.randint(0, 9)} {{ print(len({part}), {part}); }}",
                f"{name} = {r.choice([nothing, make()])};",
            ]
            if string:
                longer = f"{string} + {self.literal('string')}"
                again = {"Two<[int], string>?": f"Some(Two({array}, {longer}))",
                         "Two<Two<[int], string>, int>?": f"Some(Two(Two({array}, {longer}), {i}))",
                         "([int], string)?": f"Some(({array}, {longer}))",
                         "Result<[int], string>": f"Err({longer})",
                         "Thing": f"Both({array}, {longer})" if array else f"Label({longer})"}
                uses += [f"if {string} == {self.literal('string')} {{ {total} += 1; }}",
                         f"{name} = {again[type_]};"]
            return r.choice(uses)

        arms = [(pattern, " ".join(use(array, string) for _ in range(r.randint(1, 2))))
                for pattern, array, string in patterns]
        missing = r.choice(["", f"{total} += 1;", f"{total} -= {i};"])
        if r.random() < 0.5:
            pattern, there = r.choice(arms)
            read = f"if let {pattern} = {name} {{ {there} }} else {{ {missing} }}"
        else:
            arms += [] if type_.startswith("Result") else [("_", missing)]
            read = f"match {name} {{ {', '.join(f'{p} => {{ {body} }}' for p, body in arms)} }}"
        other = f" else {{ {name} = {make()}; }}" if r.random() < 0.2 else ""
        return (f"{{ let {name}: {type_} = {nothing}; let {total} = 0; "
                f"if {self.expr('bool', 2)} {{ {name} = {make()}; }}{other} "
                f"for {i} in 0..{min(rounds, 9)} {{ {read} }} print({total}); }}")

    def recursion(self):
        """A function that calls itself, behind tests that often end it at once. Compiled code runs
        those before it makes a stack frame, with the values that the rest needs as well."""
        r = self.rng
        name, n = self.fresh("f"), self.fresh("n")
        result = r.choice(self.TYPES)
        params = [(self.fresh("a"), r.choice(["int", "int", "float", *self.TYPES]))
                  for _ in range(r.choice([0, 1, 2, 3, 9]))]
        self.scopes.append([(n, "int", False)] + [(a, t, True) for a, t in params])
        self.loops += 1

        def tests(least):
            out = []
            for _ in range(r.randint(least, 2)):
                if r.random() < 0.5:
                    shared, type_ = self.fresh("v"), r.choice(["int", "float"])
                    out.append(f"let {shared} = {self.expr(type_, 1)};")
                    self.declare(shared, type_)
                test = r.choice([f"{n} == {r.randint(0, 4)}", f"{n} % 3 == 1", self.expr("bool", 1)])
                out.append(f"if {test} {{ return {self.expr(result, r.randint(0, 1))}; }}")
            return out

        def call():
            arguments = [f"{n} - {r.randint(1, 2)}", *(self.expr(t, 1) for _, t in params)]
            return f"{name}({', '.join(arguments)})"

        lines = tests(0)
        lines.append(f"if {n} <= 0 {{ return {self.expr(result, 0)}; }}")
        lines += tests(0)
        for _ in range(r.randint(1, 2)):
            value = self.fresh("v")
            lines.append(f"let {value} = {call()};")
            self.declare(value, result)
            lines += tests(0)
        lines.append(f"return {r.choice([call(), self.expr(result, 2)])};")
        self.loops -= 1
        self.scopes.pop()
        signature = ", ".join([f"{n}: int", *(f"{a}: {t}" for a, t in params)])
        arguments = ", ".join([str(r.randint(0, 7)), *(self.literal(t) for _, t in params)])
        return (f"fn {name}({signature}) -> {result} {{ {' '.join(lines)} }}\n"
                f"print({name}({arguments}));")

    def statement(self):
        r = self.rng
        kind = r.choice(["let", "let", "assign", "assign", "compound", "if", "for", "while", "each", "print",
                         "const", "push", "item", "field", "block", "local", "leave", "match", "match",
                         "if let", "while let", "let else", "early", "assert",
                         "take apart", "at once", "change", "change", "build", "points", "walk",
                         "numbers", "bytes", "missing", "tested", "grow", "grow", "kept", "peaks",
                         "checked", "late", "neighbours"])
        depth = r.randint(1, 3)
        if kind in ("for", "while", "each", "while let") and self.loops >= 2:
            kind = "print"
        if kind == "peaks" and r.random() < 0.9:  # takes long, and most programs need not have it
            kind = "print"
        if kind == "assign":
            type_ = r.choice(self.TYPES)
            name = self.pick(type_, assignable=True)
            if name:
                return f"{name} = {self.expr(type_, depth)};"
        if kind == "compound" and (statement := self.compound_assignment(depth)):
            return statement
        if kind == "change" and (statement := self.change(depth)):
            return statement
        if kind == "leave" and self.can_break:
            return f"if {self.expr('bool', depth)} {{ {r.choice(['break', 'continue'])}; }}"
        if kind == "if":
            other = f" else {{ {self.block(0, 2)} }}" if r.random() < 0.5 else ""
            return f"if {self.expr('bool', depth)} {{ {self.block(1, 3)} }}{other}"
        if kind == "for":
            name = self.fresh("i")
            start = r.randint(0, 3)
            self.scopes.append([(name, "int", False)])
            body = self.block(1, 3, loop=True)
            self.scopes.pop()
            return f"for {name} in {start}..{start + r.randint(0, 4)} {{ {body} }}"
        if kind == "each":
            type_ = r.choice(["string", "[int]", "[string]", "Cells", "Map<int, string>"])
            names = [(self.fresh("i"), "int", False)] if r.random() < 0.5 else []
            if type_ in ("Cells", "Map<int, string>"):
                index = f"{names[0][0]}, " if names else ""
                value = "int" if type_ == "Cells" else "string"
                names += [(self.fresh("x"), "int", False), (self.fresh("x"), value, False)]
                items = self.expr(type_, depth)
                self.scopes.append(names)
                body = self.block(1, 3, loop=True)
                self.scopes.pop()
                return f"for {index}({names[-2][0]}, {names[-1][0]}) in {items} {{ {body} }}"
            names.append((self.fresh("x"), {"string": "char", "[int]": "int", "[string]": "string"}[type_], False))
            items = f"{self.expr(type_, depth)}[..1]"  # short, or the loops would never end
            self.scopes.append(names)
            body = self.block(1, 3, loop=True)
            self.scopes.pop()
            return f"for {', '.join(n for n, _, _ in names)} in {items} {{ {body} }}"
        if kind == "assert":  # fails now and then
            return f"assert({' || '.join(self.expr('bool', 1) for _ in range(4))});"
        if kind == "const":
            type_ = r.choice(["int", "float", "bool", "char", "string"])
            name = self.fresh("C")
            value = self.literal(type_)
            if type_ in ("int", "string"):
                value = f"{value} + {self.literal(type_)}"
            self.declare(name, type_, assignable=False)
            return f"const {name} = {value};"
        if kind == "while":
            name = self.fresh("w")
            test = f"{name} < {r.randint(1, 4)}" + (f" && {self.expr('bool', 1)}" if r.random() < 0.3 else "")
            body = self.block(1, 3, loop=True)
            return f"let {name} = 0; while {test} {{ {name} = {name} + 1; {body} }}"
        if kind == "push" and (name := self.pick("[int]")):
            return f"push({name}, {self.expr('int', depth)});"
        if kind == "item" and (name := self.pick("[int]")):
            return f"{name}[0] = {self.expr('int', depth)};"
        if kind == "field" and (name := self.pick("Pair")):
            return f"{name}.next = {self.expr('Pair?', 1)};"
        if kind == "block":
            return f"{{ {self.block(1, 3)} }}"
        if kind == "match":
            type_ = r.choice([*ENUMS, *ENUMS, *LITERALS, *TUPLES])
            arms = self.arms(type_, lambda: f"{{ {self.block(0, 2)} }}")
            return f"match {self.expr(type_, depth)} {{ {arms} }}"
        if kind == "if let":
            type_ = r.choice([*ENUMS])
            names, value = [], self.expr(type_, depth)
            pattern = self.one_variant(type_, names)
            self.scopes.append(names)
            body = self.block(1, 3)
            self.scopes.pop()
            other = f" else {{ {self.block(0, 2)} }}" if r.random() < 0.5 else ""
            return f"if let {pattern} = {value} {{ {body} }}{other}"
        if kind == "while let":
            name, tail = self.fresh("w"), self.fresh("m")
            value = self.expr("Tree", depth)
            self.scopes.append([(tail, "Tree", False)])
            body = self.block(1, 3, loop=True)
            self.scopes.pop()
            return f"let {name}: Tree = {value}; while let Node({tail}, _, _) = {name} {{ {name} = {tail}; {body} }}"
        if kind == "let else" and self.can_break:
            type_ = r.choice([*ENUMS])
            names, value = [], self.expr(type_, depth)
            pattern = self.one_variant(type_, names)
            text = f"let {pattern} = {value} else {{ {self.block(0, 1)} {r.choice(['break', 'continue'])}; }};"
            self.scopes[-1] += names
            return text
        if kind == "take apart":
            type_ = r.choice([*TUPLES])
            value = self.expr(type_, depth)
            names = [(self.fresh("m"), t, True) for t in TUPLES[type_]]
            self.scopes[-1] += names[:1]
            return f"let ({names[0][0]}, _) = {value};"
        if kind == "at once":
            places = [self.pick("int", assignable=True) for _ in range(2)]
            places += [f"{name}[{self.expr('int', 1)}]" for name in [self.pick("Cells")] if name]
            places = [place for place in places if place]
            if len(places) >= 2:
                left = r.sample(places, 2)
                return f"({', '.join(left)}) = ({self.expr('int', depth)}, {self.expr('int', depth)});"
        if kind == "early":
            type_, inside = r.choice([("int?", "int"), ("string?", "string"), ("Shape?", "Shape"),
                                      ("Result<int, string>", "int")])
            name, param = self.fresh("f"), self.fresh("a")
            self.scopes.append([(param, type_, True)])
            loops, self.loops = self.loops, 2
            can_break, self.can_break = self.can_break, False
            body = self.block(0, 2)
            good = "Ok" if type_.startswith("Result") else "Some"
            text = f"fn {name}({param}: {type_}) -> {type_} {{ {body} return {good}({param}?); }}"
            self.loops, self.can_break = loops, can_break
            self.scopes.pop()
            return f"{text} print({name}({self.expr(type_, depth)}));"
        if kind == "build" and self.loops == 0:
            return self.build_text()
        if kind == "points":
            return self.change_points()
        if kind == "checked":
            return self.load_behind_check()
        if kind == "late":
            return self.late_index()
        if kind == "neighbours":
            return self.reuse_neighbours()
        if kind == "walk":
            return self.walk_items()
        if kind == "numbers":
            return self.change_numbers()
        if kind == "bytes":
            return self.count_bytes()
        if kind == "missing":
            return self.missing_object()
        if kind == "tested":
            return self.tested_number()
        if kind == "grow":
            return self.growing_array()
        if kind == "kept":
            return self.kept_arrays()
        if kind == "peaks":
            return self.peaks()
        if kind == "local":
            name = self.fresh("g")
            function = self.lambda_(has_type=True).replace("fn(", f"fn {name}(", 1)
            self.declare(name, "fn(int) -> int", assignable=False)
            return function
        if kind == "let":
            type_ = r.choice(self.TYPES)
            value = self.expr(type_, depth)
            name = self.fresh("v")
            self.declare(name, type_)
            return f"let {name} = {value};"
        return f"print({', '.join(self.expr(r.choice(self.TYPES), depth) for _ in range(r.randint(1, 3)))});"

    def one_variant(self, type_, names):
        """A pattern that does not always fit, which `if let` would refuse."""
        name, inside = self.rng.choice(ENUMS[type_])
        parts = ", ".join(self.pattern(t, names, 1) for t in inside)
        return f"{name}({parts})" if inside else name

    def compound_assignment(self, depth):
        r = self.rng
        type_ = r.choice(["int", "float", "string"])
        # A string that adds to itself in a loop would explode.
        operators = {"int": [*"+-*/%&|^", "<<", ">>", ">>>"], "float": "+-*/", "string": "+"}[type_]
        targets = [self.pick(type_, assignable=True)] if type_ != "string" or not self.loops else []
        if type_ == "int":
            targets += [f"{name}[0]" for name in [self.pick("[int]")] if name]
            targets += [f"{name}.a" for name in [self.pick("Pair")] if name]
            targets += [f"{name}[{self.expr('int', 1)}]" for name in [self.pick("Cells")] if name]
        targets = [t for t in targets if t]
        if not targets:
            return None
        operator = r.choice(operators)
        value = r.choice(["1", "3", "-1", "10"]) if operator in "/%" and type_ == "int" else self.expr(type_, depth)
        return f"{r.choice(targets)} {operator}= {value};"

    def program(self):
        # The same declarations as text of the program itself or from an import.
        parts = ["import std.math;"]
        parts += ([DECLARATIONS] if self.rng.random() < 0.5
                  else [f"import {self.module} {{ {', '.join(DECLARED)} }};"])
        # Some programs call a function in front of the let statements of the variables that
        # it uses. It mentions them where it does not always get, or it would stop at once.
        calls_early = self.rng.random() < 0.3
        if calls_early:
            for type_ in self.rng.sample(self.TYPES, 4):
                name = self.fresh("v")
                parts.append(f"let {name} = {self.expr(type_, 2)};")
                self.declare(name, type_)
        for _ in range(self.rng.randint(calls_early, 3)):
            if self.rng.random() < 0.5:
                parts.append(self.statement())
            params = [(self.fresh("a"), self.rng.choice(self.TYPES)) for _ in range(self.rng.randint(0, 3))]
            result = self.rng.choice(self.TYPES)
            is_generic = self.rng.random() < 0.3
            if is_generic:
                params.append((self.fresh("a"), "T"))
                result = self.rng.choice([result, "T"])
            self.scopes.append([(n, t, True) for n, t in params])
            self.loops += 1
            if calls_early:
                name = self.fresh("i")
                body = (f"for {name} in 0..3 {{ if {name} > {self.rng.randint(1, 3)} "
                        f"{{ {self.block(1, 3)} }} }}")
            else:
                body = self.block(1, 4)
            value = params[-1][0] if result == "T" else self.expr(result, 2)
            self.loops -= 1
            self.scopes.pop()
            name = self.fresh("f")
            signature = ", ".join(f"{n}: {t}" for n, t in params)
            parts.append(f"fn {name}{'<T>' if is_generic else ''}({signature}) -> {result} "
                         f"{{ {body} return {value}; }}")
            self.functions.append((name, [t for _, t in params], result))
        if calls_early:
            scopes, self.scopes = self.scopes, [[]]
            functions, self.functions = self.functions, []
            name, params, _ = self.rng.choice(functions)
            arguments = ", ".join(self.expr("int" if t == "T" else t, 1) for t in params)
            self.scopes, self.functions = scopes, functions
            parts.insert(2, f"print({name}({arguments}));")  # after the imports
        if self.rng.random() < 0.5:
            parts.append(self.recursion())
        parts += [self.statement() for _ in range(self.rng.randint(3, 12))]
        return "\n".join(parts) + "\n"


def token_class(token):
    if token[0].isdigit():
        return "number"
    if token[0].isalpha() or token[0] == "_":
        return "word"
    return "space" if token.isspace() else "symbol"


def mutate(rng, text, others):
    """Damages a program. Half of the time gently, by replacing a token with
    another of the same class, so that a good share still compiles."""
    tokens = re.findall(r'"[^"\n]*"|\w+|\s+|&&|\|\||>>>|<<|>>|[<>=!]=|->|=>|\.\.|[^\w\s]', text)
    gentle = rng.random() < 0.5
    for _ in range(rng.randint(1, 2 if gentle else 4)):
        i, j = rng.randrange(len(tokens)), rng.randrange(len(tokens))
        action = rng.randrange(6)
        if gentle:
            same = [t for t in tokens if token_class(t) == token_class(tokens[i])]
            tokens[i] = rng.choice(same)
        elif action == 0:
            tokens[i], tokens[j] = tokens[j], tokens[i]
        elif action == 1:
            del tokens[i]
        elif action == 2:
            tokens[i:i] = tokens[j:j + rng.randint(1, 8)]
        elif action == 3:
            tokens[i] = rng.choice(re.findall(r"\w+|[^\w\s]+", rng.choice(others)))
        elif action == 4:
            tokens[i] = rng.choice(["0", "-1", "None", "true", "1.5", '"s"', "'c'", 'f"{', "[]", "9223372036854775807", "fn", "{", "}"])
        else:
            tokens[i] = "".join(chr(rng.randrange(1, 256)) for _ in range(3))
        if not tokens:
            return ""
    return "".join(tokens)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("loonie")
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--native", action="store_true")
    args = parser.parse_args()
    root = pathlib.Path(__file__).parent.parent
    # The golden programs that compile. A damaged one must not write files or wait for input.
    corpus = [p.read_text() for folder in ("programs", "runtime_errors")
              for p in sorted(root.glob(f"golden/{folder}/*.loonie"))]
    corpus = [text for text in corpus if "std.io" not in text and "std.time" not in text]
    path = pathlib.Path(f"fuzz-{args.seed}.loonie")
    module = pathlib.Path(f"fuzz_{args.seed}_types.loonie")
    module.write_text(DECLARATIONS)

    def run(flags, seconds=5):
        command = [args.loonie, "--max-heap", "64", *flags, str(path)]
        try:
            result = programs.run(command, timeout=seconds)
        except subprocess.TimeoutExpired:
            return None
        return result.returncode, result.stdout, result.stderr

    counts = {"generated": 0, "mutated": 0, "mutants that compile": 0, "timeout": 0}
    deadline = time.monotonic() + args.seconds
    case = 0
    while time.monotonic() < deadline:
        case += 1
        rng = random.Random(f"{args.seed}/{case}")
        generated = case % 2 == 0
        text = Generator(rng, module.stem).program() if generated else mutate(rng, rng.choice(corpus), corpus)
        path.write_text(text, encoding="latin-1")
        counts["generated" if generated else "mutated"] += 1

        runs = [(flags, run(flags)) for flags in MODES]
        first = runs[0][1]
        # The VM limits the number of calls, compiled code the size of the stack. So a
        # program that overflows in one may well work in the other.
        if args.native and first and first[0] != 65 and b"stack overflow" not in first[2]:
            for extra in ([], rng.choice(NATIVE_MODES)):
                flags = ["--native", "--verify-ir", *extra]
                runs.append((flags, run(flags)))
        # An endless loop in the program itself stops every mode. If only some are late, the
        # machine may be busy, so they get more time before anybody has to look at it.
        if any(result for _, result in runs):
            runs = [(flags, result or run(flags, 60)) for flags, result in runs]
        late = [" ".join(flags) or "default" for flags, result in runs if result is None]
        if late:
            counts["timeout"] += 1
            slow = pathlib.Path(f"fuzz-slow-{args.seed}-{case}.loonie")
            slow.write_bytes(path.read_bytes())
            print(f"{slow}: timed out with {', '.join(late)}")
        # E504 means that the native back end does not know a feature yet.
        runs = [(flags, result) for flags, result in runs if result and b"error[E504]" not in result[2]]
        problem = None
        for flags, result in runs:
            if result[0] not in CLEAN_EXITS or (generated and result[0] == 65):
                problem = f"exit code {result[0]} with {flags}\n{result[2].decode('utf-8', 'replace')[-3000:]}"
        # The heap limit is reached at different points in different modes.
        if not problem and not any(b"out of memory" in result[2] for _, result in runs):
            for flags, result in runs:
                if result != runs[0][1]:
                    problem = f"it prints something else with {flags} than with {runs[0][0]}"
        counts["mutants that compile"] += not generated and bool(runs) and runs[0][1][0] != 65
        if problem:
            saved = pathlib.Path(f"fuzz-failure-{args.seed}-{case}.loonie")
            path.rename(saved)
            print(f"{saved}: {problem}")
            return 1
    path.unlink(missing_ok=True)
    if not counts["timeout"]:
        module.unlink()  # the programs that are kept import it
    print(f"seed {args.seed}: {counts['generated']} generated and {counts['mutated']} mutated programs "
          f"({counts['mutants that compile']} of those still compiled), {counts['timeout']} timed out, "
          "no failures")
    return 0


if __name__ == "__main__":
    sys.exit(main())
