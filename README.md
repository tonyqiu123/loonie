# Loonie

A small programming language with static types, a bytecode compiler and a register-based
virtual machine. It is written in C++20 without any libraries, in about 3,500 lines of
code. It is made to be read: every stage is one or two files, and
[docs/WALKTHROUGH.md](docs/WALKTHROUGH.md) follows a program through all of them.

```
struct Order { id: int, price: float, next: Order }

// Functions are values, and closures keep the variables they use.
fn vwap() -> fn(float, int) -> float {
  let value = 0.0;
  let volume = 0;
  return fn(price: float, size: int) -> float {
    value += price * float(size);
    volume += size;
    return value / float(volume);
  };
}

fn countAbove(book: Order, price: float) -> int {
  let count = 0;
  while book != nil {
    if book.price > price { count += 1; }
    book = book.next;
  }
  return count;
}

let prices = [101.5, 99.0, 100.25];  // the type is inferred: [float]
let trade = vwap();
let book: Order = nil;
for i, price in prices {
  book = Order(i, price, book);
  print(f"trade {i} vwap {trade(price, 10 * (i + 1))}");
}
print("above 100:", countAbove(book, 100.0));
print(book);
```

```
$ build/loonie examples/tour.loonie
trade 0 vwap 101.5
trade 1 vwap 99.83333333333333
trade 2 vwap 100.04166666666667
above 100: 2
Order(id: 2, price: 100.25, next: Order(id: 1, price: 99.0, next: Order(id: 0, price: 101.5, next: nil)))
```

One run reports every mistake, each with its place and, where possible, a way out:

```
error[E301]: argument 1 of 'half' must be float, but this is int
 --> half.loonie:3:12
  |
3 | print(half(size));
  |            ^~~~
  = help: use float(...) to convert an int
```

## How it works

```
 source text
     |
     v
 Lexer            syntax/         text to tokens
     |
     v
 Parser           syntax/         tokens to a syntax tree (Pratt parsing)
     |
     v
 Checker          check/          syntax tree to typed tree: names, types, captured variables
     |
     v
 Tree optimizer   optimizer.cpp   constant folding, dead code removal       (can be off)
     |
     v
 Compiler         compile/        tree to register bytecode
     |
     v
 Peephole pass    peephole.cpp    short instruction patterns to cheaper ones (can be off)
     |
     v
 VM               vm.cpp          runs the bytecode, reports run-time errors
     ^
     |
 Heap             heap.cpp        objects and the mark-sweep garbage collector
```

## The language

- Types: `int` (64 bits, wraps around), `float`, `bool`, `char` (one byte), `string`, arrays
  `[T]`, structs, and functions `fn(T) -> R`. A struct variable can be `nil`.
- `let` infers its type, and `const` is known at compile time. Function parameters and return
  types are written out.
- `if`, `while`, `for i in a..b`, `for x in items`, `break`, `continue`, `return`, blocks,
  and `&&` and `||` that stop early. `x += 1` works on variables, array items and fields.
- Text with values in it, `f"{n} items"`, and slices `s[a..b]` of strings and arrays.
- Functions are values. They can be nested, and closures share the variables they capture.
  `fn(x) => x * 2` is short for one that returns a value.
- Generic functions and types, `fn map<T, U>(items: [T], f: fn(T) -> U) -> [U]`. Calls infer
  the types, and every set of types gets compiled code of its own.
- Methods for every type, `impl<T> Stack<T> { fn push(self, item: T) { ... } }`, and interfaces
  that say what a type parameter must have, `fn largest<T: Ordered>(items: [T]) -> T?`. The
  comparison operators work on every type with the right methods.
- Programs in several files with `import`, and a standard library written in Loonie.
- Enums with values inside, `enum Shape { Circle(float), Rect(float, float) }`, and `match` with
  nested patterns. It has to cover every value. `if let`, `while let` and `let ... else` test
  one pattern.
- `T?` for a value that may be missing, `Result<T, E>` for one that may fail, and `?` to hand
  the bad case on to the caller.
- Builtins: `print`, `len`, `push`, `pop`, `str`, `int`, `float`, `char`, `sqrt`, `clock`.
- `[0; n]` makes an array of `n` zeros. `Point(1.0, 2.0)` makes a struct.

The [language guide](docs/language/README.md) has all of it, with examples that are run as
tests.

## Build and run

It needs CMake 3.20, a C++20 compiler with `std::format` (tested with GCC 13, Clang 18 and
Apple Clang 16 and 17) and Python 3 for the tests.

```
cmake -S . -B build
cmake --build build -j4
build/loonie examples/tour.loonie     # run a file
build/loonie                          # start the REPL
ctest --test-dir build -j4            # run the tests
```

| Option | What it does |
|---|---|
| `--dump-ast` | print the checked and optimized syntax tree |
| `--dump-bytecode` | print the bytecode |
| `--no-opt` | turn off all optimization passes |
| `--no-fold`, `--no-dce`, `--no-peephole` | turn off one of them |
| `--gc-stress` | collect garbage before every allocation |
| `--gc-stats` | print garbage collector totals at the end |
| `--max-heap MB` | change the heap limit (default 1024) |

## Benchmarks

| Benchmark | Loonie | Loonie `--no-opt` | CPython 3.15.2 | Speed against CPython |
|---|---|---|---|---|
| fib (recursive calls) | 0.149 s | 0.241 s | 0.520 s | 3.48x as fast |
| nbody (float math, fields) | 0.248 s | 0.266 s | 1.264 s | 5.09x as fast |
| spectral_norm (floats, arrays, calls) | 0.261 s | 0.291 s | 1.516 s | 5.82x as fast |
| sieve (integer loops, one big array) | 0.152 s | 0.232 s | 0.716 s | 4.70x as fast |
| binary_trees (allocation, collection) | 0.643 s | 0.758 s | 1.614 s | 2.51x as fast |
| strings (append one character at a time) | 0.009 s | 0.009 s | 0.021 s | 2.22x as fast |

Method: Apple M4, macOS 15.6.1, Release build with Apple Clang 16, median of 11 runs. The
time is CPU time (user plus system) of the whole process, including start-up and
compilation. The columns took turns, and other programs were running on the machine; the
medians of the wall time were within 3% of these, except for strings (1 ms more).
Both languages run the same algorithm, written the plain way. CPython is the Homebrew
build with its JIT off. Run `python3 bench/run.py` to repeat it.

What the numbers say:

- **Strings used to lose badly.** The first version copied the whole string for every
  character and took 0.634 s. Now strings share buffers that can grow, and most of this short
  run is start-up. With 10 million characters it is 0.35 s against 0.55 s, or 1.6x as fast.
- **Only the peephole pass matters here.** Without it, fib takes 1.61 times as long and
  sieve 1.52 times. Turning off constant folding or dead code removal changed nothing
  beyond the noise (3% at most).
- **Computed goto helps where instructions are short.** The build with a plain `switch`
  takes 21% longer on fib, 18% on spectral_norm and 15% on nbody. On the other three the
  difference is 3% or less.

## Design decisions

| Decision | Turned down | Why |
|---|---|---|
| Register bytecode | Stack bytecode | Fewer instructions for the same work. The cost is register allocation in the compiler. |
| 64-bit values without type tags | Tagged or NaN-boxed values | The checker already knows every type. Ints keep all 64 bits, and the VM checks no types. |
| Registers have a fixed kind, reference or not | Stack maps for each call site | One list per function tells the collector where the pointers are. The cost is a few more registers. |
| Mark-sweep | Reference counting, copying | It handles cycles and never moves an object. The cost is a pause that grows with the heap. |
| Captured variables are copied, or put in a heap cell if they change | Lua's open upvalues | It is decided at compile time and needs no work when a function returns. |
| Types are inferred only inside functions | Hindley-Milner | Errors stay close to their cause, and signatures document the code. |
| Structs can be `nil`, checked at run time | Option types | No narrowing rules are needed in the checker. The cost is a run-time error that a stricter language would catch earlier. |
| `match` becomes a decision tree | Testing one arm after the other | No enum is looked at twice, and the same tree proves that nothing is forgotten. The cost is an algorithm of about 300 lines. |
| `std::variant` for the syntax tree | Classes with visitors | A pass that forgets a node type does not compile. |
| Two trees, one as written and one with types | One tree that the checker fills in | The back ends see no shorthand, and one function can be checked for several sets of types. The cost is that the tree is built twice. |
| Report every error, in stages | Stop at the first one | One run shows everything. A wrong expression gets a type that fits everywhere, so it is reported once. |

## Tests

`ctest` runs unit tests for every stage and golden tests, which compare the full output of
a program, including error messages. Programs that run are tested three times: as they are,
with `--no-opt`, and with `--gc-stress`. CI does this with GCC and Clang on Linux and with
Clang on macOS, each time also under AddressSanitizer and UBSan, and once more with the
`switch` build.

`tests/fuzz/fuzz.py` writes random programs that must pass the checker and damages existing
ones. Every program runs in four modes, which must agree. More than 40,000 programs so far gave
no failure.

## Known limits

- No modules, maps or methods yet.
- A function can use at most 255 registers. An array literal or a long expression is fine;
  about 250 variables alive at once are not.
- Strings are bytes, not Unicode characters, and they can be compared only for equality.
- Every array item takes 8 bytes, also a `bool`.
- The collector stops the program while it runs, and it can keep an object alive a little
  longer than needed, because a register keeps its last value until it is used again.
- Reading a global before its `let` has run is found at run time and not by the checker.

## About

This project was built with Claude Code, which wrote the code, the tests and these docs.
