# Walkthrough

One short program, followed through every stage of both back ends. Every dump below is real
output. After that come questions an interviewer may ask, with short answers and links to the
code. For the shape of the whole, read [how the compiler works](ARCHITECTURE.md) first.

The program is [examples/walkthrough.loonie](../examples/walkthrough.loonie). It
prints 5, 10 and 15.

```
 1  fn makeCounter(step: int) -> fn() -> int {
 2    let count = 0;
 3    return fn() -> int {
 4      count = count + step;
 5      return count;
 6    };
 7  }
 8
 9  let limit = 2 + 1;
10  let next = makeCounter(5);
11  let i = 0;
12  while i < limit {
13    print(next());
14    i = i + 1;
15  }
```

## 1. Lexer: text to tokens

[`tokenize` src/syntax/lexer.h:118](../src/syntax/lexer.h#L118) splits the text
into tokens. Line 9 becomes `let`, `limit`, `=`, `2`, `+`, `1`, `;`. Each token
remembers its kind, its text, and its line, column and length. The position is kept
through all later stages, which is how an error can point at the right place.

## 2. Parser: tokens to a tree

Statements are read by one function per kind. Expressions use Pratt parsing in
[`Parser::expression(int` src/syntax/parse_expressions.cpp:64](../src/syntax/parse_expressions.cpp#L64). The result is the
syntax tree ([`namespace loonie::syntax` src/syntax/syntax.h:17](../src/syntax/syntax.h#L17)): the
program as it was written, where `makeCounter` is only a name and nobody knows a type yet.
Nothing changes it after this stage.

After an error the parser skips to the place where the next statement starts and goes on
([`Parser::skipToNextStatement` src/syntax/parse_statements.cpp:127](../src/syntax/parse_statements.cpp#L127)),
so one run reports every mistake.

## 3. Checker: a second tree, with names and types

The checker reads the syntax tree and builds the typed tree
([`struct Symbol` src/tree.h:62](../src/tree.h#L62)). This is the part for lines 9 to 15
(`loonie --no-opt --dump-ast`):

<!-- loonie --no-opt --dump-ast examples/walkthrough.loonie -->

```
Let limit
  Binary + : int
    Int 2 : int
    Int 1 : int
Let next
  Call makeCounter : fn() -> int
    Int 5 : int
Let i
  Int 0 : int
While
  Binary < : bool
    Name i : int
    Name limit : int
  Do
    Call print : void
      Call next : int
    Assign
      Name i : int
      Binary + : int
        Name i : int
        Int 1 : int
```

Every expression has a type now. Every name is linked to one `Symbol`, which also records
two facts about its variable:

| Variable | Captured by a closure | Assigned again | So it is |
|---|---|---|---|
| `step` | yes | no | copied into the closure |
| `count` | yes | yes | kept in a heap cell that both functions share |
| `limit` | no | no | a register, or a constant |
| `i` | no | yes | a register |

## 4. Tree optimizations

Constant folding turns `2 + 1` into `3`. Since `limit` never changes, every use of it
becomes `3` too, and dead code removal then drops the variable. The tree now has no
`Let limit`, and the loop condition reads:

<!-- loonie --dump-ast examples/walkthrough.loonie -->

```
  Binary < : bool
    Name i : int
    Int 3 : int
```

## 5. Compiler: tree to bytecode

Without any optimization (`loonie --no-opt --dump-bytecode`) the script becomes this.
The columns are the source line, the instruction's index, the instruction and its
operands.

<!-- loonie --no-opt --dump-bytecode examples/walkthrough.loonie -->

```
fn script: 0 parameters, 5 registers
    9    0  LOAD_INT      r1, 2
         1  LOAD_INT      r2, 1
         2  ADD_I         r0, r1, r2
   10    3  LOAD_INT      r1, 5
         4  CALL_FN       r3, f0          ; makeCounter
         5  ARGS          r1
   11    6  LOAD_INT      r4, 0
   12    7  JUMP          -> 13
   13    8  CALL          r2, r3
         9  PRINT         r2, 0, 10       ; int
   14   10  LOAD_INT      r2, 1
        11  ADD_I         r1, r4, r2
        12  MOVE          r4, r1
   12   13  LT_I          r1, r4, r0
        14  JUMP_IF_TRUE  r1, -> 8
    1   15  RETURN_VOID
```

`r0` is `limit`, `r3` is `next`, `r4` is `i`. The other registers are temporaries. The
loop test is at the bottom, at 13, so each round runs one jump and not two.

## 6. Peephole pass: fewer instructions

With all passes on, the same script is:

<!-- loonie --dump-bytecode examples/walkthrough.loonie -->

```
fn script: 0 parameters, 4 registers
   10    0  LOAD_INT      r1, 5
         1  CALL_FN       r0, f0          ; makeCounter
         2  ARGS          r1
   11    3  LOAD_INT      r2, 0
   12    4  JUMP          -> 8
   13    5  CALL          r3, r0
         6  PRINT         r3, 0, 10       ; int
   14    7  ADD_INT       r2, r2, 1
   12    8  LOAD_INT      r3, 3
         9  JUMP_LT_I     r2, r3, 1
        10  JUMP          -> 5
    1   11  RETURN_VOID
```

Three things happened to the loop. `LOAD_INT`, `ADD_I` and `MOVE` for `i = i + 1` became
one `ADD_INT`. `LT_I` and `JUMP_IF_TRUE` became `JUMP_LT_I`, which runs together with the
`JUMP` after it. And `limit` is gone, so its three instructions are too. One round of the
loop is now 5 steps in this function, down from 7.

The two other functions:

<!-- loonie --dump-bytecode examples/walkthrough.loonie -->

```
fn makeCounter: 1 parameters, 4 registers
    2    0  LOAD_INT      r1, 0
         1  NEW_CELL      r2, r1, 0
    3    2  CLOSURE       r3, f2          ; <lambda>
         3  RETURN        r3

...
fn <lambda>: 0 parameters, 4 registers, captures r2, r0
    4    0  GET_CAPTURE   r2, 0
         1  GET_CELL      r1, r2
         2  GET_CAPTURE   r3, 1
         3  ADD_I         r0, r1, r3
         4  GET_CAPTURE   r2, 0
         5  SET_CELL      r2, r0
    5    6  GET_CAPTURE   r2, 0
         7  GET_CELL      r0, r2
         8  RETURN        r0
```

In `makeCounter`, register 0 is `step`. `NEW_CELL` moves `count` to the heap and keeps
the cell in `r2`. The header of the lambda says that it captures `r2` (the cell) and `r0`
(a copy of `step`).

## 7. The VM runs it

The first time `next()` runs, two calls are active. The registers of all calls sit in one
array, and each call starts right after the registers of its caller:

```
stack    0        1    2    3         4    5    6    7
         r0       r1   r2   r3        r0   r1   r2   r3
         next     5    i=0  (result)  the lambda's own registers
         <------ script ----------->  <------ lambda ------>
```

The lambda reads the cell through capture 0, adds capture 1, and writes the sum back into
the cell. `RETURN` copies the result into `r3` of the script, because the frame of the
call remembers that register.

## 8. The garbage collector

This program is far too small to need it, but `--gc-stress` collects before every
allocation. The program allocates two objects, the cell and the closure, so there are two
collections. Ints are not objects.

The second collection runs just before the closure is created. At that moment only `r2`
of `makeCounter` points to the cell. That register is a root, so the cell survives. Later,
while the lambda runs, the way to the cell is longer: from `r0` of the script to the
closure, and from the closure to the cell. `step` is an int, so the collector never looks
at it.

```
$ loonie --gc-stress --gc-stats examples/walkthrough.loonie
5
10
15
gc: 2 collections, 0 objects freed, 56 bytes in use, 56 at peak
```

## 9. The other way down: SSA form

`loonie --native` and `loonie build` take the typed tree from stage 4 and go another way.
Lowering ([`class Lowering` src/ir/lower.cpp:30](../src/ir/lower.cpp#L30)) turns it into a
graph of blocks, and `mem2reg` puts the variables into SSA form: each value is defined once.
This is the script (`loonie --dump-ir`):

<!-- loonie --dump-ir examples/walkthrough.loonie -->

```
; after mem2reg
...
fn script() -> void {
b0:
  %0: i64 = const 5
  %1: ref = call @makeCounter, %0
  %3: i64 = const 0
  %6: i64 = const 3
  %7: bool = lt %3, %6
  branch %7, b1, b3
b1:  ; from b0
  jump b2
b2:  ; from b1 b4
  %25: i64 = phi b1: %3, b4: %17
  %11: i64 = call.closure %1
  runtime PrintInt, %11
  %13: i64 = const 10
  runtime PrintChar, %13
  %16: i64 = const 1
  %17: i64 = add %25, %16
  jump b4
b4:  ; from b2
  %21: i64 = const 3
  %22: bool = lt %17, %21
  branch %22, b2, b3
b3:  ; from b0 b4
  return
}
```

`%25` is the variable `i`. It is 0 on the way in from `b1`, and `%17` on the way back from
`b4`, so a phi merges the two. The test of the loop is there twice: once in front, and once
at the end. That saves a jump per round, and it gives code that leaves the loop a place to
go.

## 10. The optimizer

After all passes, the script is this:

<!-- loonie --dump-ir examples/walkthrough.loonie -->

```
; after bypass-checks
...
fn script() -> void {
b0:
  %0: i64 = const 5
  %27: i64 = const 0
  %6: i64 = const 3
  %13: i64 = const 10
  %16: i64 = const 1
  jump b2
b2:  ; from b2 b0
  %40: i64 = phi b2: %35, b0: %27
  %25: i64 = phi b2: %17, b0: %27
  %35: i64 = add %40, %0
  runtime PrintInt, %35
  runtime PrintChar, %13
  %17: i64 = add %25, %16
  %22: bool = lt %17, %6
  branch %22, b2, b3
b3:  ; from b2
  return
}
```

Both calls are gone. First `makeCounter` was copied in, and with it the instruction that
makes the closure. So the function behind `next()` was known, and it was copied in as well.
Its captures became the values they were made from: the cell of `count`, and `%0`, the 5 of
`step`. Then nobody used the closure any more, and it was never made. The test in front of
the loop, `0 < 3`, is always true, so it is gone too.

The cell is gone as well. Without the closure, only reads and writes in this very function
used it, so nobody else could ever see it. The pass `scalar-replacement` turns such an
object into variables, one for each field, and `%40` is what was left of `count`. If the
closure had been stored in an array, both would have had to stay.

## 11. Machine code

Instruction selection, register allocation and the emitter make this of the loop (`loonie
--dump-asm`, on an Apple M4):

```
Lblock_1_1:
  add x19, x19, #5
  mov x0, x19
  bl _loonie_print_int
Lsite_1_0:
  movz x0, #10, lsl #0
  bl _loonie_print_char
Lsite_1_1:
  add x20, x20, #1
  cmp x20, #3
  b.lt Lblock_1_1
```

`x19` is `count` and `x20` is `i`. Both have to survive the calls, so they got registers
that a callee must give back unchanged. In SSA form, the old and the new count are two
values (`%40` and `%35`). They are never needed at the same time, so `coalesce.cpp` gave
them one register, and the phi became nothing at all. The count is copied to `x0`, because
that is where `print_int` wants its argument. The labels `Lsite` mark where each call
returns to. The tables for stack traces and for the garbage collector refer to them.

## 12. The compiler once more, in Loonie

[selfhost/](../selfhost) has the compiler a second time, written in Loonie: lexer, parser,
checker, constant folding, dead code removal, bytecode compiler and peephole pass. The VM, the
garbage collector, the machine code back end and the tools only exist in C++.

```
loonie selfhost/main.loonie save-bytecode examples/walkthrough.loonie > saved
loonie --run-bytecode saved
```

The first line runs the compiler in Loonie, which writes the compiled program as text. The
second one loads that text into the VM; [src/bytecode_file.h](../src/bytecode_file.h) describes
the format. `loonie --save-bytecode` writes exactly the same with the C++ compiler.

So Loonie can compile itself. [tests/bootstrap.py](../tests/bootstrap.py) does it three times in
a row: the C++ compiler makes the first generation of the compiler, the first makes the second,
and the second makes the third. All three are the same, byte for byte.

A compiler that repeats the mistakes of its own first generation would pass that, too, so
[tests/selfhost.py](../tests/selfhost.py) compares both compilers on every Loonie file of the
repository and on damaged copies of them. The trees, the bytecode, the errors with their places
and help lines, and the exit codes have to be equal. The port also runs in every mode, which
makes it the largest test program for the VM and for machine code.

The files follow the C++ ones, so both versions of a stage can be read side by side. What looks
different is mostly memory: the C++ tree has one owner for every node, and here nodes are plain
structs that the garbage collector keeps.

# Questions

## The big choices

**1. Why a register machine and not a stack machine?**
`c = a + b` on local variables is one instruction here and four on a stack machine: push,
push, add, store. Fewer instructions means fewer dispatches, and dispatch is a large part
of an interpreter's time. The price is wider instructions and a compiler that has to
assign registers, which [`Compiler::take` src/compile/functions.cpp:140](../src/compile/functions.cpp#L140)
does with simple free lists.

**2. Why bytecode and not a tree walker or machine code?**
Walking the tree follows a pointer and makes a C++ call for every node, while bytecode is
a flat array that the CPU reads in order. Machine code is much faster again, and Loonie makes
that too, but it needs one code generator per processor and an assembler on the machine.
Bytecode is portable, starts at once, runs in a browser, and is still 1.3 to 8 times as fast
as CPython on the benchmarks. It is also what the native code is compared with in the tests.

**3. How is an instruction encoded?**
One 32-bit word: 8 bits of opcode and then three 8-bit operands, or one 8-bit and one
16-bit operand, or a 24-bit jump distance ([`class Instr` src/bytecode.h:131](../src/bytecode.h#L131)). Every
word can be decoded without looking at the ones before it, which keeps the disassembler
and the peephole pass simple. The cost is a limit of 255 registers per function, and the
compiler reports an error when a function needs more.

**4. Why two trees, and not one that the checker fills in?**
They answer different questions. The syntax tree says what was written, and the formatter
and the error messages want exactly that. The typed tree says what it means, so shorthand is
gone (`x += 1` is `x = x + 1`, and an `if` with a value fills a variable), every type is set, and the back ends have less to handle.
The checker only reads the syntax tree, so it can check one function several times, with a
different set of types each time.

**5. Why is each tree a `std::variant` and not classes with virtual functions?**
The set of node types is fixed, and there are many passes over it, which is the case a
variant fits. A pass that forgets a node type does not compile. A pass can also replace a
node in place, and that is all constant folding has to do
([`using ExprNode` src/tree.h:114](../src/tree.h#L114)).

## Front end and library

**6. How does a Pratt parser get precedence right?**
`expression(p)` reads one operand and then keeps absorbing operators as long as they bind
tighter than `p` ([`Parser::expression(int` src/syntax/parse_expressions.cpp:64](../src/syntax/parse_expressions.cpp#L64)). For
the right side of an operator it calls itself with that operator's own precedence. So `*`
grabs its operand before `+` can, and equal operators stop the inner call, which makes
them left associative.

**7. How does type inference work, and where does it stop?**
Types flow up: a literal has a type, an operator computes its type from its operands, and
a `let` takes the type of its initializer
([`Checker::check(const syntax::LetStmt` src/check/statements.cpp:103](../src/check/statements.cpp#L103)). It stops at
functions, because parameters and return types must be written out. That keeps errors
close to their cause and lets each body be checked alone, with no unification as in
Hindley-Milner.

**8. Then how do `[]` and `None` get a type?**
They have none of their own, so the checker passes the expected type down to them: from a
type annotation, a parameter, a field, a return type, or the other side of `==`
([`Checker::infer(const syntax::ArrayLit` src/check/expressions.cpp:169](../src/check/expressions.cpp#L169)). If nothing is
expected, as in `let x = [];`, that is an error with a hint to add a type.

**9. Why are there no implicit conversions?**
`1 + 2.5` is an error that suggests `float(...)`. A silent conversion can lose precision,
since a 64-bit int does not always fit in a double, and it would make the type of an
expression harder to see. It also keeps the compiler simple: both sides of an operator
always have the same type, so the type picks the instruction
([`Compiler::arithmeticOp` src/compile/expressions.cpp:11](../src/compile/expressions.cpp#L11)).

**10. How can the checker go on after an error without inventing new ones?**
A wrong expression gets a special type that fits everywhere
([`enum class Kind` src/types.h:53](../src/types.h#L53)). `let a = missing + 1;` reports `missing`,
and then `a` has that type too, so nothing that uses `a` is reported. A function type with an
unknown parameter counts as wrong as a whole. The stages also run one after the other: if the
syntax has errors, the checker does not start.

**11. How are generics compiled, and why not like in Java?**
As copies: every set of type arguments in use gets a function of its own
([`Checker::functionCopy` src/check/generics.cpp:81](../src/check/generics.cpp#L81)). Values have
no tags and the collector finds pointers by static type, so code for "any type" could not
know what it holds. Copies have real types and run as fast as code written by hand. The
price is a larger program and more work for the compiler. The body is also checked once with
`T` as a type of its own, so an error shows up at the declaration and not at some call.

**12. The first version had `nil`. Why is it gone?**
Every struct variable could be `nil`, so every access to a field needed a check at run time, and
the type said nothing about where it could fail. When enums came, `Option` could do the job
better: a `Node` is always there, a `Node?` has to be matched first, and the VM and the native
code lost their checks. It costs no memory, because an `Option` of a reference is stored as a
pointer that can be null ([`TypeTable::decideForm` src/types.cpp:100](../src/types.cpp#L100)). The
price is that a list needs `Some(...)` around its parts. It also made a new mistake possible to
find: a struct that contains itself without an `Option` can never be made, and that is an error
now ([`Checker::canExist` src/check/types.cpp:148](../src/check/types.cpp#L148)).

**13. How is `match` compiled?**
Into a decision tree ([`DecisionBuilder::decide` src/check/decision.cpp:68](../src/check/decision.cpp#L68)).
The arms are the rows of a table, and the values to look at are its columns. The builder takes
the first column that the first row asks about, switches on it, and goes on with the rows
that are still possible in each case. On the way to an arm, no enum is looked at twice,
however many arms there are. The same tree answers the two questions of the checker: a case
without rows is a value that no arm covers, and a row that is never chosen can never run. The
price is that a tree can choose one arm in several places. Its body is not copied there,
because that would make programs grow quickly: it stands behind the tree, and those places
jump to it ([`MatchLowering::run` src/check/lower_match.cpp:22](../src/check/lower_match.cpp#L22)).

**14. How do you know that the tree is right?**
`tests/match_oracle.py` makes random matches over small types, tries every value against every
arm in the plainest way, and compares that with what the compiler does and reports. Its first
run found a mistake that the handwritten tests had missed: a match on a struct read its subject
once for each field, but the subject was only there for the first one. The fuzzer found the
second one, a crash on alternatives such as `_ | 1`.

**15. An interface has methods. Why is there no table of functions?**
Because an interface is only a condition on a type parameter
([`Checker::missingFor` src/check/interfaces.cpp:102](../src/check/interfaces.cpp#L102)). Every copy
of a generic function knows its real types, so `shape.area()` in it is a direct call that the
native back end can also inline. Rust does the same for `T: Shape`. The price is that there is
no array of different shapes; an enum does that job, and its `match` says when a case is missing.
The generic body itself is checked against the interface, so a mistake in it never waits for
the first call.

**16. How do several files become one program?**
Every file is parsed by itself, and the checker gets them in the order in which they need each
other ([`Modules::load(const syntax::ImportStmt` src/modules.cpp:59](../src/modules.cpp#L59)). An
imported file has declarations only, so nothing has to run before the main file does. Its
functions are treated like generic ones that have no type parameters: the body is checked once,
after all files have declared their names, and it is compiled only if somebody calls it. That is why a program that imports `std.math` for
one function has only that one inside. Nothing after the checker knows about files, except that
a position says in which one it is.

**17. Where does the standard library come from, and what does it cost?**
It is Loonie code in `std/` that the build puts into the binary. The seven files in
`std/prelude/` belong to every program: `Option`, `Map`, `sort` and the methods of strings are
declared there, not in the compiler. What the language cannot say, such as reading a file, is
an `extern fn` in Loonie and a C++ function with the same name in a table
([`libraryFunctions` src/library.cpp:104](../src/library.cpp#L104)). Parsing and declaring all of it
takes 0.7 ms at each start. Checking the bodies took another 0.4 ms, so a normal run skips it and
a unit test checks them all; a body that a program uses is still checked when it is copied.

**18. How does `Map` work?**
It has an array of keys, an array of values and an open hash table of positions in them, all in
`std/prelude/maps.loonie`. The arrays keep the order in which the keys came, which makes the
output of a program the same on every machine. Keys need `hash` and `equals`, and the interface
`Key` says so. A table that gets too full is built again in new arrays, so a loop over the old
ones goes on safely while its body changes the map. It is ordinary code to the compiler: a
program with 1.1 million calls of a map takes 110 ms, and 90 ms in CPython, whose `dict` is
written in C.

## Values, memory and the garbage collector

**19. Values carry no type at run time. How can that be safe?**
A `Value` is 64 raw bits ([`class Value` src/value.h:14](../src/value.h#L14)). The checker has proved the
type of every expression, so the compiler picks `ADD_I` or `ADD_F` and the VM never has
to ask. The alternatives were a tag next to each value, which doubles its size, or NaN
boxing, which leaves only about 50 bits for an int.

**20. Without tags, how does the collector find the pointers?**
From the static types. Each register holds one kind for the whole function, reference or
not, and the compiler lists the reference registers
([`refRegisters` src/bytecode.h:188](../src/bytecode.h#L188)). Struct types list their
reference fields, and arrays, cells and captures have a flag. So the collector is precise:
an int that happens to look like an address is never followed.

**21. When does the collector run, and what are its roots?**
Only right before memory is taken, when the heap would pass a threshold: what survived the
last collection, and three times as much again for new objects. That second part is at
least 1 MB and at most 32 MB, or as much as survived if that is more
([`Heap::prepare` src/heap.cpp:223](../src/heap.cpp#L223)). The roots are the reference
registers of all active calls, the closures they run, and the globals that hold
references ([`VM::markRoots` src/vm.cpp:51](../src/vm.cpp#L51)).

**22. Why mark-sweep and not reference counting or a copying collector?**
Reference counting makes every copy of a reference more expensive, and it needs extra
work for cycles, such as a list whose tail points at its head. A copying collector makes
allocation very cheap, but it moves objects, so every pointer in the C++ code would have
to be updated. Mark-sweep handles cycles and never moves anything; the price is a pause
that grows with the heap ([`Heap::collect` src/heap.cpp:525](../src/heap.cpp#L525)).

Allocation is still cheap. Small objects are cells in blocks of 64 KB, each block with cells
of one size, and the heap keeps one run of free cells per size
([`struct Run` src/blocks.h:20](../src/blocks.h#L20)). To allocate is to move the start of the
run forward, which compiled programs do without a call. The marks are in the block and not
in the objects, so nobody ever visits a dead object: a block without marks is empty, and in
the others the gaps are looked for when they are needed.

New blocks come from the system one at a time until the heap has 2 MB, and then 32 at once
([`void BlockPool::grow` src/blocks.cpp:47](../src/blocks.cpp#L47)). They fill one huge page. By
itself, Linux hands out memory in pages of 4 KB, each at its first use, and the processor
remembers the places of only a few thousand pages. With pages of 2 MB, `binary_trees` has 700 page
faults instead of 9,700. It takes 13 to 18% less time, and the compiler written in Loonie 19 to 25%
less. Small programs do not get them, because the system has to clear all 2 MB first. A huge page
that goes back in pieces is split again, so blocks that came together also go together.

Arrays of 2 MB or more ask for huge pages too, which takes 6 to 23% off `sieve`. That is not a
better compiler: C gains 6 to 21% there if it asks for them, which glibc does with a setting.

Everything larger than 512 bytes comes from `malloc`. A program with little alive needs the same few
MB again after every collection, but glibc gave them back to the system each time and then got them
back page by page. Now it starts with the highest limits that it would choose for itself later
([`int main` src/runtime/runtime.cpp:70](../src/runtime/runtime.cpp#L70)). 150,000 rows of 200 ints,
each made with `push`, take 61 to 76% less time with that, and 350 page faults instead of 41,000.
`json` takes 4 to 10% less.

But a program can also need much memory once and little for hours. So if it needs less than a quarter
of what it once used, and has made 64 times as much since then, the free pages go back
([`void Heap::returnMemory` src/heap.cpp:554](../src/heap.cpp#L554)).

An array can grow, so its items are an object of their own. But most short arrays never do. So one
that is made with items has them right behind it, up to 4 KB, and compiled programs make it without
a call. If it grows after all, the items move out
([`bool holdsItems` src/heap.h:98](../src/heap.h#L98)). That takes 4 to 6% off `lisp`, 3 to 5% off
`chess` and 3 to 5% off the compiler written in Loonie.

**23. What stops the collector from freeing an object that is still being built?**
The order of steps. A collection can only start before the new object exists, and every
operand of the instruction is still in a register at that moment. After that nothing can
collect until the object is in a register itself, so no list of temporary roots is
needed. `--gc-stress` collects at every chance and would expose a mistake here.

**24. Why does marking use a work list?**
Recursion would use one C++ stack frame per object in a chain, so a linked list with a
million nodes could crash the VM. The work list ([`pending_` src/heap.h:284](../src/heap.h#L284))
is on the heap and can grow. A unit test marks a chain of 300,000 cells.

## Closures and calls

**25. How do closures capture variables?**
A variable that is never assigned after its declaration is copied into the closure, since
nobody could notice the difference. A variable that is both captured and assigned lives in
a heap cell, and the closure copies the pointer to the cell
([`needsCell` src/tree.h:86](../src/tree.h#L86)). Lua instead leaves the variable on the stack and
moves it to the heap when its function ends; that needs a list of open variables at run
time, while here the checker decides everything before the program starts.

**26. How can a local function call itself, when the closure does not exist yet?**
The function gets its register before its body is compiled, and `CLOSURE` stores the new
closure in that register before it copies the captures
([`OP(CLOSURE)` src/vm.cpp:300](../src/vm.cpp#L300)). So the closure finds itself in the register it
captures from.

**27. What happens in a call?**
The new frame's registers start right after the caller's. The `ARGS` words name up to
three argument registers each, and the VM copies those values to registers 0, 1, 2 and so
on ([`enter : {` src/vm.cpp:263](../src/vm.cpp#L263)). It sets the other reference registers to null, so the
collector never sees leftovers, and pushes a frame with the function, the return address
and the register for the result. A call to a top-level function names it directly and
creates no closure.

**28. How are `&&` and `||` compiled?**
As jumps. [`Compiler::jumpIf` src/compile/expressions.cpp:49](../src/compile/expressions.cpp#L49)
means "go to this label if the expression equals this bool". For `a && b` that should jump
when false, it emits two such jumps, one per side. `!` only flips the bool, so it costs
nothing at run time.

## Speed

**29. What does computed goto buy?**
Every instruction ends with its own jump through a table of label addresses
([`#define NEXT` src/vm.cpp:94](../src/vm.cpp#L94)), so the branch predictor can learn what
usually follows each opcode. With the `switch` build, clang produced one shared indirect
jump with a range check; with computed goto it produced 29. Measured on an M4, the
`switch` build took 21% longer on fib, 18% on spectral_norm, 15% on nbody, and 3% or less
on the other three.

**30. What does the peephole pass do, and why is it safe?**
It looks at two neighbouring instructions and has three rules: add a small constant in one
step, compare and jump in one step, and write a result straight to its final register
([`kRules` src/peephole.cpp:58](../src/peephole.cpp#L58)). Each rule removes a write to a temporary
register. The compiler guarantees that the instruction that uses a temporary is its last
reader, and the pass skips pairs where a jump lands on the second instruction. It also
drops code that nothing can reach.

**31. How can it delete instructions without breaking the jumps?**
Jumps store distances, so deleting anything between a jump and its target would break it.
[`compact` src/peephole.cpp:97](../src/peephole.cpp#L97) first
computes the new index of every instruction, then copies the kept ones and recomputes each
distance. It copies the source positions in the same step, so errors still point at the
right line.

**32. Which optimizations mattered?**
Only the peephole pass. Turning it off made fib take 1.61 times as long and sieve 1.52
times. Turning off constant folding or dead code removal changed no benchmark by more than
3%, which is within the noise, because these programs have few constants to fold. In an
interpreter, removing dispatches is what pays.

**33. Why does the folder leave `1 / 0` alone?**
The program must fail when that line runs, not when it is compiled, and it may never run.
Folding also has to give exactly the VM's answer, so both use the same functions for
integer arithmetic ([`wrapAdd` src/value.h:42](../src/value.h#L42)). They
wrap around on overflow through unsigned numbers, because signed overflow is undefined in
C++.

**34. Strings never change. How can adding to one be fast?**
The first version copied the whole string for every character that was added, which is
quadratic: 30 times slower than CPython at building a string of 200,000 characters. Now a
string is a pointer, a length and an owner, and the bytes can sit in a buffer with room at
the end. If a string ends exactly where the used part of its buffer ends, the new bytes go
right behind it, and the result is a new, longer view of the same buffer
([`Heap::newConcat` src/heap.cpp:341](../src/heap.cpp#L341)). The old string still sees
only its own part, so nobody can notice. If two strings grow from the same start, the
second one no longer ends at the used part, and it is copied. The price is memory: a short
string can keep a long buffer alive.

## Native code

**35. Why SSA form?**
Because "where does this value come from" has one answer. In the tree, `x` can mean
different values at different places, and every optimization would have to find out which.
In SSA form an operand is a pointer to the instruction that made it. Phis go to the
dominance frontiers of the assignments, but only where the variable is still going to be
read ([`void placePhis` src/opt/mem2reg.cpp:79](../src/opt/mem2reg.cpp#L79)).

**36. How can a bounds check be removed safely?**
By a proof that the index is at least 0 and below the length ([`bool cannotFail`
src/opt/checks.cpp:13](../src/opt/checks.cpp#L13)). The facts come from the tests and checks
that must have passed on the way there. A loop needs induction: the claim holds for the
first index, and if it holds for one round, it holds for the next ([`class Facts`
src/opt/facts.h:24](../src/opt/facts.h#L24)). Additions are only trusted if they cannot wrap
around. If there is no proof, the check stays.

A binary search needs one more fact: the middle of two positions lies between them, however it
is computed ([`Facts::middle` src/opt/facts.cpp:189](../src/opt/facts.cpp#L189)). The upper one starts
at the length and only gets smaller, so every middle is below the length.

**37. What stops an optimization from moving a read in front of its check?**
The read does not use the index. It uses the result of the check, and a value cannot be used
before it exists. Only at the very end, when nothing moves any more, `bypass-checks` lets
the read use the index directly, so that the two do not need two registers ([`bypassChecks` src/opt/checks.cpp:47](../src/opt/checks.cpp#L47)).

**38. When may code leave a loop?**
If its operands do not change in the loop and nothing in the loop writes the kind of memory
it reads. A `[int]` and a `[float]` can never be the same array, so the type often settles
that. Code that can fail may only leave if every round starts with it, because otherwise a
loop that never gets there would now stop with an error ([`bool canRunEarly`
src/opt/licm.cpp:22](../src/opt/licm.cpp#L22)). A read of an object that may be missing has to stay
behind the test for it as well, and `Nulls` knows which ones those are ([`bool canBeNull`
src/opt/nulls.h:21](../src/opt/nulls.h#L21)). From v0.4.0 to v0.7.0, three passes forgot that for
arrays and strings: this one, string building and vector loops. A loop that asked for the length of
an array inside of an `Option` could crash if there was none. The fuzzer had not found it, because
it never wrote such a loop. Now it does.

**39. When does an object need no memory?**
If it never leaves the function. A function that returns `int?` makes an object for every
`Some`. Once it is inlined, the caller usually only looks whether there is a value and takes it
out, and then the two parts can be ordinary variables in registers. Storing the object in an
array, returning it or giving it to a call lets it out ([`bool canBeVariables`
src/opt/scalars.cpp:37](../src/opt/scalars.cpp#L37)). `--no-pass scalar-replacement` shows the
machine code without this.

**40. How does register allocation work?**
Every value has a lifetime, from its definition to its last use. The allocator goes through
them by their start and hands out free registers ([`void scan`
src/native/regalloc.cpp:158](../src/native/regalloc.cpp#L158)). If none is free, the value
that is needed last goes to the stack. Lifetimes can be cut, so a value can be on the stack
around a call and in a register inside a loop. Coloring a graph can give better code, but it
takes longer and is harder to combine with cutting. `--few-registers` leaves only a few
registers, so that the tests go through the rare paths.

A number or the address of a text never goes to the stack: computing it again takes about as long
as loading it. So its register begins right in front of the next use, or of the loop with that
use ([`void findConstants` src/native/regalloc.cpp:92](../src/native/regalloc.cpp#L92)). Compiler
books call this rematerialization.

Code that seldom runs, like the growing of an array, stands at the end of the function, where it
is in nobody's way. If a value leaves its register only there, it is also stored there and not in
every round of the loop ([`void chooseLateStores` src/native/regalloc.cpp:471](../src/native/regalloc.cpp#L471)).

Most calls of a naive `fib` only test `n < 2` and return. They should not have to save registers
for the rest of the function, so such first blocks run before the stack frame is made. A value
that both parts use would need a register that survives calls, and that one has to be saved
first. So it gets a second register behind the test ([`void separateEarlyExit`
src/native/early_exit.cpp:113](../src/native/early_exit.cpp#L113)).

**41. How does the collector find references in the registers of compiled code?**
It never looks there. A reference that is needed after a call that can collect is also in
its stack slot during that call, and a table says which slots those are
([`void findValuesInStackMaps` src/native/regalloc.cpp:116](../src/native/regalloc.cpp#L116)). It
can stay in a register at the same time, because objects never move. The price is one store per
reference that lives across a call.

**42. How is a stack overflow found without a check in every function?**
The pages at the end of the stack are protected. A call that goes too deep faults, and a
signal handler on a stack of its own prints the error with a trace ([`void onFault`
src/runtime/stack.cpp:88](../src/runtime/stack.cpp#L88)). Functions of the runtime need more
care, because one could be in the middle of a change. For them the first of the two zones is
opened, and the error waits until compiled code goes on.

**43. How can a stack trace name a function that was inlined?**
Every instruction remembers the call that it was copied in for, and calls inside of calls
form a chain ([`struct InlineSite` src/ir/ir.h:211](../src/ir/ir.h#L211)). The table in the
program has these chains, and the trace prints one line for each link. So the trace is the
same with and without optimizations, and the tests compare that.

Debuggers want the same knowledge in their own format. For `loonie build -g`,
[`class DebugWriter` src/native/debug.cpp:28](../src/native/debug.cpp#L28) notes where the code of
each inlined call starts and ends, and writes a tree of functions with these ranges.
This is gdb on Linux, in the program of [tests/debug_info.py](../tests/debug_info.py):

```
(gdb) break calls.loonie:8
Breakpoint 1 at 0x56a3: calls.loonie:8. (5 locations)
(gdb) run
Thread 2 "calls" hit Breakpoint 1.4, sum () at calls.loonie:8
8	    total += square(i + n);
(gdb) backtrace
#0  sum () at calls.loonie:8
#1  walk () at calls.loonie:16
#2  walk () at calls.loonie:18
#3  walk () at calls.loonie:18
#4  walk () at calls.loonie:18
#5  0x000055555555980e in script () at calls.loonie:21
```

These six calls have only two real stack frames: #0 to #4 are one, and `script` is the other. `sum`
was copied into `walk`, and `walk` into itself, three levels deep. So line 8 is in the program five
times: in `sum` itself and in four copies of `walk`.

A call that returns early has no stack frame at all. So `-g` also describes how to find the
caller from every place in the code. Without that, gdb on arm64 stops at such a call with
"corrupt stack?" and shows nobody who called it.

**44. How does a debugger find the value of a variable?**
With optimizations it does not. After `mem2reg` there are no variables anymore, only values, and
one of them can be in three registers during its life, or have been calculated away. C compilers
keep lists of all these places, which are long and still end in "optimized out" now and then.

`loonie build -g --no-opt` takes the simple way instead. Every variable has a place in the stack
frame, and each assignment is stored there as well ([`void promoteAndKeepLocals`
src/opt/mem2reg.cpp:148](../src/opt/mem2reg.cpp#L148)). So the debug information is one number for
each variable, and it is right at every line. This is the program of
[tests/debug_info.py](../tests/debug_info.py) again:

```
Thread 2 "stats" hit Breakpoint 1, visit (times=4, name=0x7fffec011050, ratio=0.5) at stats.loonie:29
(gdb) print *shape
$1 = {variant = Circle, Circle = {_0 = 7, _1 = 2.5}, Label = {_0 = 0x7}}
(gdb) print *name
$2 = {length = 3, text = 0x7fffec011070 "me1"}
(gdb) print items->items[0]@items->length
$3 = {10, 20, 30}
```

The contents of all variants are at the same place, and `variant` says which ones mean something.
Two things needed care. The collector has to know these places, because a variable can still be
on the screen when the program does not need its object anymore. And two loops can both have an
`i`, so each variable is only visible in the code behind its declaration
([`void blocks` src/native/debug.cpp:225](../src/native/debug.cpp#L225)).

**45. How do you divide by 7 without dividing?**
By multiplying with 2^65 / 7, rounded up, and taking the 128-bit product without its lower
65 bits ([`Inverse inverseOf` src/opt/strength.cpp:131](../src/opt/strength.cpp#L131)). The
rounding is so small that the result is right for every 64-bit number. Adding 1 for negative
numbers makes it round towards zero.

If the compiler knows that the number is not negative and fits into 31 bits, like the counter of
`for i in 0..1000000`, a shorter multiplier is exact as well, and the whole product fits into one
register ([`shortInverseOf` src/opt/strength.cpp:38](../src/opt/strength.cpp#L38)).

**46. Does recursion cost stack space if the call comes last?**
Not if the function cannot fail ([`class Loop` src/opt/recursion.cpp:40](../src/opt/recursion.cpp#L40)).
`return n + f(n - 1)` adds up the n in a variable and jumps to the start. A plain jump would
lose two things. One is the frames of a stack trace, so a function with a check in it keeps
its calls. The other is the error at the end of an endless recursion, which would become an
endless loop. So one round in a hundred still makes a real call, and the stack fills up as
before, only more slowly.

Where calls have to stay, there can still be fewer of them. A small recursive function gets copies
of itself in place of its calls, then in place of the calls in the copies, and so on
([`void unrollRecursion` src/opt/inline.cpp:144](../src/opt/inline.cpp#L144)). So one call and one stack
frame do the work of several. This came from a look at `fib`, where gcc took little more than half the
time of Loonie and clang on a Xeon. The first suspect was the code that makes a stack frame, but five
other ways to do that changed 4% at most. Then the counters of the processor showed 86 million
branches for gcc and 157 million for the other two: gcc copies much more.

There is a limit, because more copies need more values at once than there are registers. That hits
functions with a loop first. With 256 instructions, a nested recursion took 33% longer on a Neoverse
N2 than before, and with 128 it takes 4% less. So functions with a loop stop at 128, others at 256.
In v0.7.0, `fib` takes 0.53 to 0.83 times as long as with clang -O2, and 0.70 to 1.33 times as long as
with gcc -O2, on seven processors. Both of the higher values are from an Intel Xeon 8573C.

**47. When is it better to compute both sides of an `if`?**
When both are cheap, cannot fail, and the processor cannot guess which one it will be. A
wrong guess costs more than ten instructions. A binary search takes about half the time this
way ([`isRarelyTaken` src/opt/selects.cpp:116](../src/opt/selects.cpp#L116) has the exception).
"The largest so far" is guessed right nearly always, and with a select every round has to wait
for the one before it. That made it twice as slow, so it keeps its branch.

**48. How can one instruction do two multiplications?**
A float register has room for two floats, and the processor has instructions that treat both
alike. So `a.x = a.x - dx * m` and the same line for y become one load, one multiplication,
one subtraction and one store ([`class Pairing` src/opt/pairs.cpp:48](../src/opt/pairs.cpp#L48)).
The pass starts at two such stores and follows the operands of both for as long as they do the
same. The hard part is to prove that nobody can see the difference: nothing may read or write
one of the fields in between, and `a` and `b` could be the same object. Each half is still
rounded on its own, so the result is the same to the last bit.

**49. How can a loop do four rounds at once?**
`for i in 0..n { y[i] = y[i] + a * x[i]; }` treats all items alike, so two neighbours fit into
one register, and the loop can work on two such pairs at a time. The hard parts are the checks
and the end. Before the loop starts, the length of each array already tells how far every index
is fine. So a fast loop without any checks goes that far, four rounds at a time, and the old
loop does the rest, if there is one ([`class Candidate`
src/opt/candidate.h:42](../src/opt/candidate.h#L42)). If an index is out of range, the old loop
gets there and reports it, with the same text and the same place as before.

In C, `x` and `y` could overlap by one item, and clang has to compare addresses. Loonie's arrays
are the same one or have nothing in common. If all of them are read and written at the same
index, even the same array twice is fine. Only for something like `y[i] = x[i - 1]` one
comparison in front is needed ([`findOverlaps`
src/opt/candidate.cpp:330](../src/opt/candidate.cpp#L330)).
A sum of floats stays as it is: adding them in another order gives another result. Ints wrap
around, so for them every order gives the same sum. Such a loop does eight rounds at a time, with
four totals that come together at the end, because each addition to a total has to wait for the
one before. With two totals, the sum of 2,000 ints took 64 to 66% longer on a Neoverse N2. With
four it takes 0.63 times as long as in C (clang -O2) there, and 1.42 times on a Xeon 8573C.

An `if` may choose between two values. The comparison of two registers gives a mask, all ones where
the answer is yes, and the mask picks from the results of both ways. So both ways are calculated in
every round, and neither may do anything else. `if v > best { best = v; }` needs one instruction for
two floats, and the best numbers of all groups come together at the end. The hard part is that
floats have a NaN, which is neither larger nor smaller than anything, and two zeros, which are equal
but print differently. So `if !(v <= best)` stays as it is, as it lets a NaN in, and when the best
number is a zero, the old loop looks for it once more ([`Instr* isUnclearZero`
src/opt/vectors.cpp:361](../src/opt/vectors.cpp#L361)).

Only some rounds of `if x < best[i] { best[i] = x; }` store something. The others may not write
anything else, but they can write what they have just read, and nobody can tell the difference. So the
mask picks x or the old item, and every round stores ([`bool Candidate::storeAlways`
src/opt/candidate.cpp:229](../src/opt/candidate.cpp#L229)). That needs a loop without another store,
because the old item could be out of date otherwise.

Basic x86-64 can neither compare nor multiply two ints of 64 bits at once. There such a loop does
one number per instruction, but still eight rounds at a time with four totals that do not wait for
each other ([`bool needsSingles` src/opt/candidate.h:72](../src/opt/candidate.h#L72)). The benchmark
`maximum` went from 127 to 39 ms on a Neoverse V3, where C needs 57, and from 167 to 61 ms on an EPYC
9V74. That is 0.53 times clang -O2 there, but 0.99 times the same C without vector instructions: for
this loop, clang's are slower than none.

With single ints, a store under an `if` keeps its condition, and the loop only saves the checks and most
of the jumps back. A store in every round was tried there, too. It is much faster if nobody can guess the
condition. But if that is never true, it took 27 to 33% more CPU time on an EPYC 9V45 with 2,000 and with
60,000 items, and 10% more on a Xeon 6975P-C with 2,000. The compiler cannot know which one it is.

This is not in a release yet, so it is compared with v0.9.0. On six EPYC 9V74, `shortest_paths` took 1.69
to 1.75 times as long as with clang -O2, and takes 1.23 to 1.24 times as long now. Next to C without
vector instructions, it is 1.22 to 1.24 after 1.69 to 1.75. On four Neoverse N2, which have such pairs, it
is 0.58 times clang -O2 after 1.43. These are wall times: the mean over four places in memory of the
median at each.

All four pairs do a step before the next step begins, with loads next to loads. That needs many
registers, and basic x86-64 has sixteen for floats. A loop that counts the floats above a limit and adds
something up for each had to store two of its eight totals in every round and load them again. So the
pass counts how many values there are at once ([`int Candidate::pairsAtOnce`
src/opt/candidate.cpp:106](../src/opt/candidate.cpp#L106)). If there are too many, each pair does all of its
steps before the next pair begins. That loop takes 16 to 62% less time since then on five x86-64
processors. To do it always would be wrong as well: `matrix` would take 13% longer on a Xeon 8370C.

Short loops pay for all of this. The first question in front of the old loop is whether there are
enough rounds. To find the largest of four floats, a call takes 3.8 nanoseconds on a Neoverse N2, and
took 3.0 in v0.6.0. Counting letters in ten characters takes 4% longer there, and 8% longer on a V3.
Twenty characters take less than half the time of v0.6.0, but 2 to 6% more than before loops could
make choices, on four of five processors: after sixteen of them, four are left for the old loop. The
[benchmark page](https://tonyqiu123.github.io/loonie/benchmarks.html) has the list of what got slower.

**50. How can a loop that pushes be fast?**
`for i in 0..n { push(row, i); }` has two hidden costs. Each push reads the length of the array and
writes the next one, and through memory that makes every round wait for the one before. And the array
runs out of room again and again: each time it moves to a place of twice the size.

So the length stays in a register while the loop runs
([`void keepLengths` src/opt/lengths.cpp:281](../src/opt/lengths.cpp#L281)). It goes back into the array
wherever somebody could look at it: behind the loop, in front of a call, and before the array grows.
That is only right if the loop has no second name for the same array. An array that was made in this
function, and that nobody else has seen yet, has none.
And if every round pushes, the loop knows how many items are still to come when there is no room, so
the array grows once ([`void expectPushes` src/opt/room.cpp:34](../src/opt/room.cpp#L34)). An error or a
`return` can end the loop early, so it takes no more than 4 KB ahead. And a small array does not get
exactly as much as it needs, but one of the sizes that doubling makes. Each size of cell in use takes
a block of 64 KB, so many sizes fill the memory with few objects: with exact sizes, the example
`chess` had 20 collections where it now has 15
([`void Heap::grow` src/heap.cpp:467](../src/heap.cpp#L467)).

Together with what question 22 says about memory, a program that makes 150,000 rows of 200 ints takes
85 to 89% less time than in v0.7.1, and a product of matrices whose rows are made with `push` 24 to
38% less, on an AMD EPYC 7763, 9V45 and 9V74 and a Neoverse N2. Both parts were needed: at first, the
rows became 2.5 times slower on one of them, although their code was better, because the system had to
hand out the memory again and again.

The same goes for items. In an edit distance, `row[j + 1] = best` writes what the next round reads as
`row[j]`, so every round waits for a trip through memory. For each read in a loop, the compiler asks
what the round before has written to this place, and keeps that in a register
([`Instr* findContent` src/opt/last_round.cpp:266](../src/opt/last_round.cpp#L266)). No other write may
reach the place in between, not even through a second name of the same array. And the first round has
no round before it, so its value is read in front of the loop. An edit distance takes 40 to 56% less
time with that on four Intel Xeons, a Neoverse N2 and a V3. On AMD it depends on the processor: 1 to
10% less on an EPYC 9V45 and a 9V74, but 5 to 8% more on five machines with a 7763, and between 5%
less and 1% more on five others. The loop has fewer instructions than before there as well, so that is not
explained yet.

What a round has only read is read again. To keep that too would save a load, but it costs a register
and a move in every round, and the game of life took 8% longer with it on two kinds of Xeon.

**51. How can one instruction look at sixteen characters?**
A register for floats has room for sixteen bytes, too. A comparison of two such registers gives a
third one, with 255 where the answer is yes and 0 where it is no. The hard part is the `if`: it
cannot send some of the sixteen characters one way and the rest another way. So every block of the
loop gets such a mask instead, of the rounds that would get there. For `c >= 'a' && c <= 'z'` it is
the mask of the first test AND that of the second, and where two ways meet, it is an OR
([`Mask roundsAt` src/opt/counts.cpp:228](../src/opt/counts.cpp#L228)). A counter grows by the number
of yes answers in the mask of its `n += 1`.

This only works because nobody can tell that all blocks ran in every round. So the loop must do
nothing but count: no store, no call, no `break`. The end and the errors are left to the old loop,
as for the numbers above. A program that counts the spaces and vowels of long texts takes a fifth of
the time of the same loops in C on both of those processors.

**52. Why is native code slower than C in some benchmarks?**
The largest reason on arm64 is a promise. If a product and a sum stand in one expression, clang computes
them in one step there, which rounds once. Loonie always rounds after both, so that a program prints the
same digits on every processor and in the VM. On a Neoverse V3, v0.9.0 takes 1.33 times as long as
`clang -O2` for `matrix`, but 1.01 times as long as the same C with `-ffp-contract=off`. For `nbody` these
numbers are 1.12 and 0.99, and on an N2 1.22 to 1.23 and 1.02. This loss stays. The rest of this answer is
about the others, so on arm64 it compares with C that rounds after both, too.

One of them is gone: clang computes the x and the y of a body in `nbody` with one instruction,
and Loonie does the same now ([`class Pairing` src/opt/pairs.cpp:48](../src/opt/pairs.cpp#L48)).
On a Neoverse N2, that took it from 1.54 to 1.12 times the time of C.

What was left of `nbody` was only the order of the instructions. A processor starts one as soon as its operands are
there, so the order should not matter much. But with the same instructions in nine orders, the inner
loop took 1.02 to 1.12 times as long as in C on five N2 machines. The best one does the products that
do not need the square root before it, and now the compiler moves them there
([`void workBeforeDivisions` src/opt/early_work.cpp:86](../src/opt/early_work.cpp#L86)). `nbody` takes
1.02 to 1.03 times as long as in C on an N2 now, and 0.99 on a Neoverse V3. Why the processor does not
find that order itself is not known. Before that, two other ideas were wrong: that the objects cost the
time, and that pairs of floats lie in two cache lines.

On x86-64 the new order made `nbody` take 2.7 times as long on a Xeon 6975P-C, and that showed an older
mistake. `sqrtsd` writes only half of its register, so it waits for the instruction that wrote the
other half. That was the end of the last round, and no round could start before the one in front of it
was done. Which register a root gets was luck until then. Now the register is cleared first
([`void forgetOldValue` src/native/x64.cpp:256](../src/native/x64.cpp#L256)), and the order does not
matter there, so it stays as it was.

The largest gap on x86-64 is in `matrix`. In v0.9.0 it takes 1.00 to 1.12 times as long as in C on
seven processors: AMD EPYC 7763, 9V45 and 9V74, Intel Xeon 6973P-C and 6975P-C, Neoverse N2 and V3. An
eighth one differs from machine to machine: three Intel Xeon 8573C give 1.17, 1.19 and 1.24 now, three
gave 1.08, 1.22 and 1.28 with v0.8.0, and with v0.7.0 one gave 1.09 and another one 1.29.

Both compilers do four rounds of the inner loop at once, on x86-64 even with the same 13 instructions.
To see what the loop itself costs, let the program compute more products and count only the time outside
of the operating system. On the Xeons 6973P-C and 6975P-C, each one more takes 1.01 to 1.03 times as
long as in C, and 1.01 on a Neoverse V3, but 1.05 on an N2. On an EPYC 7763 it depended on where the
loop is in memory: 1.03 at two places, and 1.21 to 1.24 at two others. The compiler chooses the place
now (question 53). In v0.8.0, `matrix` took 15.5 to 15.7 ms at five of eight places there and 18.3 ms at
the other three. Now it takes 15.5 to 15.6 ms at all of them.

On an EPYC 9V74 the loss is the way to the items. A row in C is a pointer to numbers, and in Loonie a
pointer to an object that has the pointer to the numbers. The C program with such objects takes 1.08
to 1.11 times as long as the one without, so there Loonie has no other loss. On the 7763, the 9V45
and two Xeons the objects cost at most 3%. Looking up the next row one round early hides the step on
the 9V74, but makes the 7763 10 to 14% slower, so the compiler does not do that either. Why one kind
of Xeon 8573C is slower than the other processors is not found yet. The objects are not the reason:
there they cost 2%.

The rest was a fixed cost for everything around the products, 1.5 to 4.1 ms more than in C on x86-64.
Two things made up much of it, and both are gone in v0.8.0. To find and load the shared C++ library
took longer than all the rest of a small program, so its parts are in the program now
([`bool hasStaticLibrary` src/native/toolchain.cpp:76](../src/native/toolchain.cpp#L76)). And the
program runs on a second thread, whose memory glibc extended in tiny steps, with 897 system calls in
`matrix`. Now all threads share one pool ([`int main`
src/runtime/runtime.cpp:70](../src/runtime/runtime.cpp#L70)), and there are 7. `matrix` takes 4 to 6%
less time, and a program that prints one number 36 to 46% less. The price is a file of 450 KB instead
of 230. On the EPYC 7763, `matrix` took 7 to 8% longer than in v0.7.1 all the same, because `loonie build` put
the loop at one of the bad places. On average over eight places, v0.8.0 was faster there, too. v0.9.0
puts it at a good one and takes 14% less time than v0.8.0 did.

On arm64, Loonie stored the four floats with two instructions. One that stores both halves made
`matrix` 18% faster on a Neoverse V3, but only 2% on an N2 ([`bool emitJoined`
src/native/arm64.cpp:316](../src/native/arm64.cpp#L316)). The same for loads made short loops slower
and nothing faster, so they stay apart.

Another reason is what the language promises about strings. One never changes, so adding a character makes
a new object where C stores a byte. If a loop only appends to a string and reads its bytes or
its length, and never uses an older version again, nobody can see the difference, and the
compiler writes into one buffer ([`canBeBuilt`
src/opt/strings.cpp:65](../src/opt/strings.cpp#L65)). The
[benchmark page](https://tonyqiu123.github.io/loonie/benchmarks.html) says which reasons were
checked by changing the C program, and which gaps are not explained yet.

**53. Why does it matter where a loop is in memory?**
The processor reads code by cache lines of 64 bytes, and in every round it has to start over at the
head of the loop. So the same loop can be fast or slow, and a change anywhere in front of it decides
which. In v0.8.0, the sum of the products of two arrays took 31 to 33% longer than in v0.7.1 on an EPYC
9V45, only because it had moved.

To find out what a good place is, 62 loops were measured at 16 places each on eight x86-64 machines.
Three rules came out ([`std::optional<Window> goodStarts`
src/native/x64_places.cpp:107](../src/native/x64_places.cpp#L107)). A loop of up to 64 bytes must not
cross into the next line: one of 26 bytes took 85% longer on a Xeon 6975P-C when it did. A straight one
of up to 112 bytes starts at byte 16 of a line: the sum of the products, with 75 bytes, took 43% longer
on the 9V45 from the first 12 bytes than from all others. A longer straight one should not need one line
more than it has to. For loops with several ways or with calls, no place was good on every processor, so
they stay where they are. To align all loops alike is no way out: at a multiple of 64 bytes, a loop that
takes some of the items of an array took 88% longer on the 9V45.

To move a loop, something has to stand in front of it, and it should not be run. A program that adds up
ten ints per call took 14 to 18% longer on an EPYC 9V74 with 12 bytes of instructions that do nothing in
front of its loop, and a jump over them was no better. So the compiler looks for an unconditional jump
shortly before the loop, and what moves the loop goes behind it. How much that has to be depends on how
long the code is up to the end of the loop, so the compiler has to know the length of each x86-64
instruction ([`int lengthOf` src/native/x64_length.cpp:104](../src/native/x64_length.cpp#L104)). A test
looks at finished programs and checks that no short loop crosses a line.

Behind a jump, a place costs nothing, so there the compiler takes one that was measured and not just any
that follows the rules. The first version did not, and a comparison on more machines found it: the loop
of `collatz` has 57 bytes and was put at byte 5 of its line, where it needs no second line. Measured at
all 64 places, it takes 35 to 42% longer on five Xeons at bytes 5, 21, 37 and 53, and not at the ones next
to them. On an EPYC 7763 and a 9V74, the best and the worst of all 64 places are 9% apart. Why every
sixteenth byte is so bad on the Xeons is not found yet.

Something like that happens with pages of 4096 bytes, too. `tak`, which is nothing but calls, was slower
in v0.8.0 on an EPYC 9V74, with the same machine code. To see why, both versions were built with their
code at 32 places of a page. The new one is 5% slower at some of them, where the page ends inside of the
hottest function, and the old one is, too, once it is moved there. The runtime library lies in front of
the program, and it had grown by 6 KB. So the program starts on a new page of its own now.

On arm64, a place can matter as much, but no rule was right for all loops on a Neoverse N2, so nothing
is done there.

## The compiler in Loonie

**54. What does it prove that all three generations are the same?**
That the compiler in Loonie does the same as the one in C++ on 9,000 lines. Usually the first
generation comes from another compiler and looks different, so only the second and the third can
be compared. Here both compilers write the same format, and the proof is already that the first
two are equal. The third only adds that the compiler does the same every time. None of this
proves that the bytecode is right: a mistake that both compilers make would be in all three. For
that there are the programs whose output is known.

**55. May you run bytecode that somebody else has saved?**
Only if you would run an executable of theirs. The reader checks that the file is complete and
that registers, constants, types, functions and jumps exist
([`LoadedProgram readBytecode` src/bytecode_file.cpp:427](../src/bytecode_file.cpp#L427)).
It believes the types, and the numbers of fields and captured values, because only the types
could say how many there are. As values have no tags, the VM could not notice that an
instruction takes an int for a reference, or a field that the object does not have: it would
read whatever is in memory there. The JVM has a verifier for this, which works out the types of
all local variables and of the operand stack. Here the format is there to compare the two
compilers, so that would be a lot of code for little.

## Tools

**56. How does the formatter keep comments, if they are not in the tree?**
It prints tokens and not the tree. The tree only says what a token means, for example
whether a `<` starts type arguments. Comments hang on the token next to them. How to break
long lines is decided by groups: a group goes on one line if it fits, and otherwise all of
its breaks become new lines ([`bool fits` tools/doc.cpp:108](../tools/doc.cpp#L108)).

**57. How do you know that the formatter never changes a program?**
It checks itself on every run. It reads its own output again, and if the tokens or the
comments are not the same as before, it stops and writes nothing ([`std::string essence`
tools/format.cpp:666](../tools/format.cpp#L666)). The tests also format programs whose line
breaks and comments were scattered at random, and format the result again, which must not
change it.

**58. Why does the language server compile the whole program after every change?**
Because it is fast enough. From a change to the new errors it takes 3 ms for a file of 1,100
lines, 28 ms for one of 11,000, and 16 ms for a file of `selfhost/`, a program of 14 files
(Apple M4). It has to be the whole program: the methods of a type can be in other files than
the type, so a file on its own would seem to call methods that do not exist. The server looks
for the file that the program starts with ([`Workspace::findStarts`
tools/lsp/workspace.cpp:118](../tools/lsp/workspace.cpp#L118)). Reusing parts of an old tree would be faster,
and it is where such servers get their bugs. One detail matters more: editors count columns
in UTF-16 units, and the compiler counts bytes ([`class Positions`
tools/lsp/positions.h:13](../tools/lsp/positions.h#L13)).

**59. How does it know where a name is declared?**
It asks the checker, which finds out anyway. If a tool wants to know, the checker writes down
every name together with its declaration ([`struct Uses` src/check/uses.h:32](../src/check/uses.h#L32)).
A second search in the server would be a second set of rules for scopes, methods and
variants, and some day the two would disagree. Completion uses the same trick from the other
side: it puts a name that does not exist at the cursor, and the names that the checker would
suggest are the ones that can stand there ([`Json completions`
tools/lsp/completion.cpp:128](../tools/lsp/completion.cpp#L128)).

**60. Can a rename break a program?**
Two declarations can end up with the same name, and then the program may still compile and do
something else. So the server tries the change first and compares what every name stands for
before and after. If one of them moved to another declaration, it refuses
([`Renaming::problemWith` tools/lsp/rename.cpp:64](../tools/lsp/rename.cpp#L64)). It does this
for every program that has the file, such as a program and its tests.

**61. How does the playground run without a server?**
The compiler and the VM are compiled to WebAssembly and run in a worker, so an endless loop
does not freeze the page, and Stop simply ends the worker. The stage explorer reads the
output of `loonie explain`, which prints every stage as JSON with the place in the source
for each row. Machine code is only shown there: a page cannot run it.

## Trust

**62. How do you know it is correct?**
Every golden program runs eight ways and must print the same text, errors included: in the
VM and as machine code, each time also with `--no-opt` and with `--gc-stress`, as machine code
with few registers, and from a file with its bytecode. Almost all tests also run under
AddressSanitizer and UBSan, on Linux and macOS. A fuzzer writes random programs that must pass
the checker, damages existing ones, and compares the modes with each other. Before v0.4.0 it ran
for half an hour in four jobs, with 13,000 new programs and as many damaged ones, without a
failure. To test the tests, four bugs were put in on purpose: three were caught, and the
fourth showed that one root of the collector is redundant today, which a comment at
[`VM::markRoots` src/vm.cpp:51](../src/vm.cpp#L51) now says.

None of this is a proof. v0.7.0 to v0.8.0 went through all of it, and in a rare case their compiled
programs on x86-64 still read or write the wrong item of an array, or memory outside of it. v0.8.1
repairs that. [Known mistakes](KNOWN_MISTAKES.md) has the program that shows it, and the others that
got through.
