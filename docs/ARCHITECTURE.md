# How the compiler works

Loonie is a front end with two back ends. One writes bytecode for a virtual machine, which
starts at once and also runs in the browser. The other writes machine code for arm64 and
x86-64. Every line below is C++20 without libraries: no parser generator, no LLVM, no
assembler except the one of the system.

![The stages of the compiler](pictures/stages.svg)

The [walkthrough](WALKTHROUGH.md) follows one program through all of this, with every dump.
This page is about how the parts fit together, and why they are cut the way they are.

## The front end: two trees

The parser builds the syntax tree (`src/syntax/`), the program exactly as it was written.
`loonie fmt` works on it, and so does the outline in an editor. The checker (`src/check/`)
reads it and builds the typed tree (`src/tree.h`), the program as it is meant: every
expression has a type, every name is linked to one symbol, and shorthand is gone.

A generic function reaches the back ends as one copy per set of types, a `match` as a
decision tree of simple switches, and a method call as a call. So a new feature of the
language often needs no work in either back end. What they can rely on is written down in
[the contract](internals/ir-contract.md).

Errors are collected, not thrown one by one. A wrong expression gets a type that fits
everywhere, so one mistake is one message.

## The bytecode machine

One pass over the typed tree writes instructions of 32 bits for a machine with up to 255
registers per function (`src/compile/`, `src/vm.cpp`). A peephole pass then replaces short
patterns by cheaper instructions.

Values carry no type at run time. The checker has proved every type, so the compiler picks
`ADD_I` or `ADD_F`, and an int keeps all of its 64 bits. A register holds either plain
values or references for the whole function. One list per function tells the garbage
collector where to look.

## The optimizer

For machine code the typed tree becomes a graph of blocks in SSA form (`src/ir/`): every value is
defined once, and where control flow meets, a phi picks one. Then the passes run, some of them
more than once (`src/opt/pipeline.cpp` has the list). They copy small functions into their
callers, compute equal things only once, move work out of loops, do several rounds of a loop at
once, prove checks useless, and take objects apart that never leave their function. Take this loop:

```loonie
fn total(prices: [int]) -> int {
  let sum = 0;
  for i in 0..len(prices) {
    sum += prices[i] * 100;
  }
  return sum;
}
print(total([3, 1, 4]));
```

In SSA form its body looks like this:

```
b2:  ; from b1 b4
  %32: i64 = phi b1: %2, b4: %20
  %34: i64 = phi b1: %4, b4: %25
  %14: i64 = array.len %0
  %15: i64 = check.index %34, %14
  %16: i64 = array.data %0
  %17: i64 = item.get %0, %16, %15
  %18: i64 = const 100
  %19: i64 = mul %17, %18
  %20: i64 = add %32, %19
  jump b4
```

A bounds check is an instruction like any other. It returns the index it has checked, and the
read uses that result. So no pass can move the read in front of the check by mistake, and a
pass that proves the check useless only has to replace one value. After all passes:

```
b3:  ; from b3 b0
  %17: i64 = phi b3: %24, b0: %38
  %18: i64 = phi b3: %26, b0: %38
  %21: i64 = item.get %3, %20, %18
  %23: i64 = mul %21, %22
  %24: i64 = add %17, %23
  %26: i64 = add %18, %1
  %27: bool = lt %26, %0
  branch %27, b3, b4
```

`total` was copied into its caller. The address of the items and the constant moved out of
the loop. The length is known, and the index is always below it, so the check is gone. The
stage explorer shows [this program after every pass](https://tonyqiu123.github.io/loonie/).

Floats are never reordered or joined, because both back ends have to print the same digits.

## Machine code

Instruction selection (`src/native/select.cpp`) turns the graph into operations that both
processors have, with any number of registers. A linear scan over the lifetimes of the
values (`src/native/regalloc.cpp`) gives each one a real register. A lifetime can be split,
so a value can be in a register inside a loop and on the stack around a call. On arm64
the loop above ends as:

```
Lblock_1_1:
  ldr x4, [x1, x3, lsl #3]
  movz x5, #100, lsl #0
  madd x2, x4, x5, x2
  add x3, x3, #1
  cmp x3, #3
  b.lt Lblock_1_1
```

The assembler and the linker of the system make a program of it, together with a small
runtime library (`src/runtime/`) that prints, collects garbage and reports errors.

## Finding references in compiled code

The collector has to know every reference on the stack, and a stack slot is only 64 bits. So
the compiler writes a table with one entry for every place where a call returns to.

![How the collector finds references on the stack](pictures/stack-maps.svg)

Everything that has to survive a call is in a stack slot at that moment. The table says
which slots are references, and an int that looks like an address is never followed. The same
table has the source position of each call, and stack traces come from it. Calls that were
inlined are in there too, so a trace looks the same with and without optimizations.

With `loonie build -g`, the program also says in the DWARF format which line each instruction
comes from and which calls were inlined where (`src/native/debug.cpp`). So gdb and lldb can
stop at a line of Loonie and show the calls that led there, and a profiler can add up the
time for each line. The option adds no instruction and changes none, which a test compares.
With `--no-opt` there are instructions for it: every variable then has a place in the stack
frame, and debuggers can print it.

Both back ends use one heap (`src/heap.cpp`), a mark-sweep collector. Small objects are cells
in blocks of 64 KB. To allocate one, compiled code moves the start of a run of free cells,
which takes a few instructions and no call. Only when the run is used up does it call the
runtime, and only then can a collection start.

Stack overflow costs nothing until it happens: the pages at the end of the stack are
protected, and the signal handler turns the fault into an error with a stack trace.

## Why it can be trusted

Two back ends for one language check each other. Every program of the test suite runs in the
virtual machine and as machine code, with and without optimizations, with a collection
before every allocation, and with only a few registers so that everything is spilled. All of
them have to print the same, down to the position of a run-time error.

- `tests/fuzz/fuzz.py` writes random programs that must pass the checker and compares all of
  these modes. It also damages real programs, and the compiler has to end cleanly.
- `--verify-ir` checks the graph after every single pass: every use comes after its
  definition, and every phi has one value per way into its block.
- `tests/match_oracle.py` tries every value against every arm of a random `match`, in the
  plainest way there is, and compares that with the decision tree.
- Every example in the [language guide](language/README.md) is a test, errors included.

- `selfhost/` has the front end and the bytecode compiler once more, in Loonie. It compiles
  itself, and its own output has to be the same as that of the compiler in C++, byte for byte
  (`tests/bootstrap.py`). It is also the largest program that all the other checks run on.

## Decisions, and what they cost

| Decision | Turned down | Why |
|---|---|---|
| Register bytecode | Stack bytecode | Fewer instructions for the same work. The cost is register allocation in the compiler. |
| 64-bit values without type tags | Tagged or NaN-boxed values | The checker already knows every type. Ints keep all 64 bits, and the VM checks no types. |
| Registers have a fixed kind, reference or not | Stack maps for each call site | One list per function tells the collector where the pointers are. The cost is a few more registers. |
| Mark-sweep | Reference counting, copying | It handles cycles and never moves an object. The cost is a pause that grows with the heap. |
| Captured variables are copied, or put in a heap cell if they change | Lua's open upvalues | It is decided at compile time and needs no work when a function returns. |
| Types are inferred only inside functions | Hindley-Milner | Errors stay close to their cause, and signatures document the code. |
| What may be missing is an `Option` | A `nil` that every struct can be, as in the first version | The type says where to look, and forgetting it does not compile. An `Option` of a reference is one pointer, so it takes no room. The cost is a `Some(...)` around the parts of a list. |
| `match` becomes a decision tree | Testing one arm after the other | No enum is looked at twice, and the same tree proves that nothing is forgotten. The cost is an algorithm of about 300 lines. |
| `std::variant` for the syntax tree | Classes with visitors | A pass that forgets a node type does not compile. |
| Two trees, one as written and one with types | One tree that the checker fills in | The back ends see no shorthand, and one function can be checked for several sets of types. The cost is that the tree is built twice. |
| Report every error, in stages | Stop at the first one | One run shows everything. A wrong expression gets a type that fits everywhere, so it is reported once. |
| Checks are instructions that return a value | Flags or marks on the read itself | No pass can move a read in front of its check by mistake. The cost is a pass at the end that undoes the detour. The branches of a `match` are no such checks, and up to v0.7.0 some passes read an object in front of them. |
| Assembly text for the system's assembler | Writing object files | One format per system less to get wrong, and the output can be read. The cost is that `loonie build` needs a C++ compiler for linking. |
