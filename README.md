# Loonie

A statically typed language with its own optimizing compiler, written in C++20 without
libraries. It compiles to machine code for arm64 and x86-64, and to bytecode for a virtual
machine that runs everywhere, also in your browser.

**[Try it in the playground](https://tonyqiu123.github.io/loonie/)**, or read about
[the language](https://tonyqiu123.github.io/loonie/guide/),
[how the compiler works](https://tonyqiu123.github.io/loonie/how-it-works.html) and
[the benchmarks](https://tonyqiu123.github.io/loonie/benchmarks.html).

[![One line of a program on its way through tokens, typed tree, bytecode, SSA form and assembly](docs/pictures/explorer.gif)](https://tonyqiu123.github.io/loonie/)

The playground shows what every stage makes of your program: point at a line, and see its
tokens, its bytecode, its SSA form after each optimization and its machine code.

## How fast it is

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="bench/results/x86-64-dark.svg">
  <img alt="Run times of Loonie, Go, LuaJIT, Node.js and CPython as multiples of C" src="bench/results/x86-64-light.svg">
</picture>

<!-- numbers, written by bench/report.mjs -->
The measure for native code is C, compiled with clang -O2. On an x86-64 machine (AMD EPYC 9V74), Loonie takes 0.42 to 1.12 times as long, stays below 1.5 times on all 8 programs, and loses most on matrix and spectral_norm. On an arm64 machine (Neoverse V3), Loonie takes 0.47 to 1.34 times as long, stays below 1.5 times on all 8 programs, and loses most on matrix and nbody.

On 24 machines with 7 models of processors (2026-12-26), the worst value is 1.35 times clang -O2, for matrix on Neoverse V3, and the smallest gain over CPython 3.12 is 21.6 times, for sieve on Intel Xeon 6975P-C. Two machines of the same model can differ. On arm64, clang computes a product and a sum in one step and rounds once, if they stand in one expression. Loonie always rounds after both. Next to C that does so, too (-ffp-contract=off), the worst value on arm64 is 1.10, for nbody on Neoverse N2.

For 18 programs of other kinds, the times next to C are up to 2.68 for edit_distance (Intel Xeon 6975P-C), up to 1.76 for shortest_paths (AMD EPYC 9V74), and below 1.5 for the other 16 (16 machines with 6 models, 2026-12-26, commit 080547e).
<!-- end -->

On `binary_trees` it is faster than C, but uses about five times the memory. On `maximum`, clang's
vector instructions make C slower on this x86-64 machine: next to C without them, Loonie takes 0.98
times as long. In an [earlier measurement](https://github.com/tonyqiu123/loonie/actions/runs/51828013015)
of v0.8.0, the smallest gain over CPython was 19.7 times, for `sieve` on another Xeon 6975P-C.

v0.8.1 makes [the same machine code](https://github.com/tonyqiu123/loonie/actions/runs/51926749189)
for the 8 programs, so their numbers stay. On 2026-12-26, both versions ran on
[six machines](bench/results/v0.8.1), and their times differ by up to 4.2%. So a number from one run on
a shared machine can be off by about 4%, even for the same program.

The [benchmark page](https://tonyqiu123.github.io/loonie/benchmarks.html) explains the differences. It
has the method, the numbers for arm64, a table of the 18 other programs, what each optimization is
worth, and what the newest ones made slower. `python3 bench/run.py` repeats the measurement, and with
`--kinds` it runs the 18.

## It compiles itself

[selfhost](selfhost/main.loonie) has everything between the source text and the bytecode a
second time, in 9,000 lines of Loonie. The compiler in C++ makes the first generation of it, the
first generation makes the second out of the same source, and the second makes the third. All
three are the same, byte for byte:

```
python3 tests/bootstrap.py build/loonie
```

For every program in this repository, and for copies of them with random damage, both compilers
also have to give the same trees, the same bytecode and the same errors. The virtual machine, the
garbage collector, the machine code and the tools exist only in C++.

## What it looks like

```loonie
enum Shape { Circle(float), Rect(float, float) }

impl Shape {
  fn area(self) -> float {
    return match self {
      Circle(r) => 3.14159 * r * r,
      Rect(w, h) => w * h,
    };
  }
}

fn largest<T: Ordered>(items: [T]) -> T? {
  if len(items) == 0 { return None; }
  let best = items[0];
  for item in items {
    if item > best { best = item; }
  }
  return Some(best);
}

let areas: [float] = [];
for shape in [Circle(1.0), Rect(2.0, 3.0)] { push(areas, shape.area()); }
if let Some(area) = largest(areas) { print(f"the largest is {area}"); }
```

```output
the largest is 6.0
```

- Types: `int` (64 bits, wraps around), `float`, `bool`, `char` (one byte), `string`, arrays
  `[T]`, structs, and functions `fn(T) -> R`.
- `let` infers its type, and `const` is known at compile time. Function parameters and return
  types are written out.
- `if` and `match` have a value, `let sign = if n < 0 { -1 } else { 1 };`.
- `while`, `for i in a..b`, `for x in items`, `break`, `continue`, `return`, blocks,
  and `&&` and `||` that stop early. `x += 1` works on variables, array items and fields.
- Text with values in it, `f"{n} items"`, and slices `s[a..b]` of strings and arrays.
- Functions are values. They can be nested, and closures share the variables they capture.
  `fn(x) => x * 2` is short for one that returns a value.
- Generic functions and types, `fn map<T, U>(items: [T], f: fn(T) -> U) -> [U]`. Calls infer
  the types, and every set of types gets compiled code of its own.
- Methods for every type, `impl<T> Stack<T> { fn push(self, item: T) { ... } }`, and interfaces
  that say what a type parameter must have, `fn largest<T: Ordered>(items: [T]) -> T?`. The
  comparison operators work on every type with the right methods.
- Programs in several files with `import`, and a [standard library](docs/language/library.md)
  written in Loonie: maps, sets, sorting, strings, files, JSON, random numbers and time.
- Enums with values inside, `enum Shape { Circle(float), Rect(float, float) }`, and `match` with
  nested patterns. It has to cover every value. `if let`, `while let` and `let ... else` test
  one pattern.
- Tuples, `let (quotient, rest) = divide(17, 5);`, and `(a, b) = (b, a)` to swap.
- A type of your own can have items, `grid[(x, y)] = '#'`, and loops can run over it.
- `T?` for a value that may be missing, `Result<T, E>` for one that may fail, and `?` to hand
  the bad case on to the caller.
- Builtins: `print`, `len`, `push`, `pop`, `str`, `int`, `float`, `char`, `sqrt`, `clock`.
- `[0; n]` makes an array of `n` zeros. `Point(1.0, 2.0)` makes a struct.

The [language guide](docs/language/README.md) has all of it, with examples that are run as
tests. Three programs of 100 to 350 lines show how it is to write in it:

- [chess.loonie](examples/chess.loonie) finds all legal moves, compares its counts of games
  with the known ones, and finds a mate in two.
- [lisp.loonie](examples/lisp.loonie) runs a small Lisp with closures and tail calls.
- [raytracer.loonie](examples/raytracer.loonie) draws mirrors and shadows with characters.

One run reports every mistake, each with its place and, where possible, a way out:

```
error[E301]: argument 1 of 'half' must be float, but this is int
 --> half.loonie:3:12
  |
3 | print(half(size));
  |            ^~~~
  = help: use float(...) to convert an int
```

## Install it

The [releases](https://github.com/tonyqiu123/loonie/releases) have binaries for Linux (x86-64,
arm64) and macOS (arm64). To build it yourself you need CMake 3.20 and a C++20 compiler with
`std::format`: GCC 13, Clang 18, or Apple Clang 16.

```
cmake -S . -B build && cmake --build build -j4
build/loonie examples/tour.loonie                 # run in the virtual machine
build/loonie build examples/tour.loonie -o tour   # compile to a program
```

| Command | What it does |
|---|---|
| `loonie FILE` | runs a program in the virtual machine, or with `--native` as machine code |
| `loonie` | starts a REPL |
| `loonie build FILE -o PROGRAM` | compiles to machine code, with a C++ compiler for linking. `-g` lets debuggers and profilers find the lines, and with `-g --no-opt` gdb and lldb show the variables, too |
| `loonie fmt PATH...` | formats programs, `--check` only looks |
| `loonie test PATH...` | runs every function whose name starts with `test` |
| `loonie lsp` | the language server for editors |
| `loonie explain FILE` | prints what every stage makes of a program, as JSON |

`loonie --help` lists the options, such as `--dump-ir`, `--dump-asm`, `--no-opt` and `--gc-stress`.
The heap may grow to 1024 MB. `--max-heap MB` changes that, and for a compiled program the
environment variable `LOONIE_MAX_HEAP` does. With a small limit the collector runs more often.
A value that is no number is an error.

The [extension for VS Code](editors/vscode/README.md) shows errors while you type, says what a
name is, completes it, and renames it in every file of the program. It asks the compiler for all
of that, so the two never disagree.

A test is a function whose name starts with `test`, in a file that ends in `_test.loonie`:

```loonie
fn testHalf() {
  assert(7 / 2 == 4, "rounds up");
}
```

It fails if it stops with a run-time error. A failed `assert` shows both values:

```
half_test.loonie
  FAILED  testHalf (1.3 ms)
    runtime error: assertion failed: rounds up
      left:  3
      right: 4
     --> half_test.loonie:2:3
      |
    2 |   assert(7 / 2 == 4, "rounds up");
      |   ^~~~~~
    stack trace, most recent call first:
      at testHalf (half_test.loonie:2:3)
0 passed, 1 failed
```

## How it works

![The stages of the compiler](docs/pictures/stages.svg)

[How the compiler works](docs/ARCHITECTURE.md) explains the parts and what the decisions cost.
The [walkthrough](docs/WALKTHROUGH.md) follows one program through every stage, and answers the
questions an interviewer would ask.

## How it is tested

Two back ends for one language check each other. Every test program runs in the virtual
machine and as machine code, with and without optimizations, with a garbage collection
before every allocation, and with few registers. All runs have to print the same. CI does this
for every push on Linux with GCC and Clang, on x86-64 and arm64, and before every release on
macOS, each time also under AddressSanitizer and UBSan. Before a release, random programs also do
the same for half an hour on x86-64 and arm64, and the test programs run once more with the
compiler from the archives that people download.

```
ctest --test-dir build -j4
python3 tests/fuzz/fuzz.py build/loonie --native --seconds 60
```

The tests reach 96.6% of the lines and 92.0% of the branches of the compiler (measured by the
nightly workflow on 2026-12-25).

Some mistakes get past all of this. v0.7.0, v0.7.1 and v0.8.0 have one that v0.8.1 repairs: in a rare
case, a compiled program on x86-64 reads or writes the wrong item of an array, or memory outside of it.
[Known mistakes](docs/KNOWN_MISTAKES.md) shows this one and others, with the versions that have them
and why no test saw them.

## Known limits

- A function can use at most 255 registers. An array literal or a long expression is fine;
  about 250 variables alive at once are not.
- Strings are bytes, not Unicode characters.
- The collector stops the program while it runs, and it can keep an object alive a little
  longer than needed, because a register keeps its last value until it is used again.
- Reading a global before its `let` has run is found at run time and not by the checker.

## About

This project was built with [Claude Code](https://claude.com/claude-code), which wrote the
code, the tests and these docs.
