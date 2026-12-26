# The contract between the front end and the back ends

There are two trees. The parser builds the syntax tree (`src/syntax/syntax.h`), the program
as written. The checker (`src/check/`) reads it and builds the typed tree (`src/tree.h`). Two
back ends read the typed tree: the bytecode compiler (`src/compile/`) and the native back
end (`src/ir/lower.cpp`). This file says what they may rely on. Whoever changes the typed tree
changes this file in the same commit.

## What a back end receives

The `Block` that `Session::analyze` returns, after the checker and the tree optimizer:

1. Every `Expr::type` is set and concrete, and never one of the kinds `Error`, `Parameter` and
   `Unknown`: a program with a compile error never gets here. No type parameters are left: a generic function
   or struct arrives as one separate copy per set of type arguments, each with its own
   `Function`, `Symbol`s and `Type`s, as top-level statements.
2. Every `Name::symbol` is set. `Symbol::captured`, `Symbol::assigned`, `Symbol::depth` and
   `Symbol::topLevel` are final. Two different variables never share a `Symbol`.
3. `Call::target` says what is called, and `Field::slot` is the index of the field.
   `Call::callee` is null for a builtin, for a library function and for a new struct, whose
   type is `Expr::type`.
4. Types are unique, so comparing pointers compares types.
5. A `Loc` is enough to find the source line. `Loc::file` is a number in `Program::sources`. One
   program has positions from several files: its own, the imported ones and the prelude. An
   imported function arrives as a top-level `FnStmt` in front of the program's own statements,
   and only if somebody uses it.
6. `Symbol::global` and `Symbol::slot` belong to the bytecode compiler. The native back end
   keeps its own tables and never writes to the tree.

Behaviour that both must share, bit for bit: the order of evaluation is left to right, ints
wrap around, float operations are never fused or reordered, and a run-time error has the
same text, position and stack trace. One difference is allowed: how deep recursion can go
before "stack overflow".

A `char` (`Type::Kind::Char`) is an int from 0 to 255, and its literal is an `IntLit`. A
shift uses the low 6 bits of its count. `>>` keeps the sign and `>>>` fills with zeros.
`Builtin::Slice` has two or three arguments; without the third it goes to the end. The slice
of an array is a copy.

## Prefer rewriting to new nodes

A feature that can be written with existing nodes should be turned into them by the checker
or by a pass right after it. Then both back ends support it at once.

| Feature | Suggested form |
|---|---|
| `x += e` on a variable | `AssignStmt` with a `Binary` |
| `a[i] += e`, `p.x += e` | `AssignStmt` with `compound` set, since `a`, `i` and `p` may be evaluated only once. The order is: the parts of the target, the old value, `e`, the operator, the store |
| Method call `a.f(b)` | `Call` of a top-level function with `a` as the first argument. The function has a name such as `Stack<int>.push` |
| `a < b` and `a == b` on types with methods for them | `a.compare(b) < 0` and `a.equals(b)` |
| `for x in items` | `BlockStmt { let items; ForStmt over the positions { let x = items[position]; body } }` |
| `f"a {x}"` | `"a " + str(x)`, strings joined from left to right |
| `const` | nothing: the checker puts the literal in place of every use |
| `~x` | `x ^ -1` |
| `int(c)` of a char | the same expression with the type int |
| `match` on literals and structs, guards, `if let`, `while let`, `let ... else`, `e?` | `IfStmt`, `MatchStmt`, `BlockExpr` and variables, see below |
| Map, set, heap, sort | ordinary generic Loonie code in `std/` on arrays and structs |

Features that need nodes of their own, with the shape the native back end expects:

| Feature | Nodes |
|---|---|
| `break`, `continue` | `BreakStmt`, `ContinueStmt`, always inside a loop of the same function |
| Enums | `Type::Kind::Enum` and `EnumLit { variant, args }` |
| `match` | `MatchStmt { subject, arms, otherwise }`, only on the variants of one enum |
| Library functions | `Call` with the target `Library` |
| An `if` or a match as a value | `BlockExpr { stmts, value }`: the statements run first, then `value` is the result. `value` is null if the type is void |

### Library functions

What Loonie code cannot do is written in C++ in `src/library.cpp`, and `std/` declares it with
its types, as in `extern fn assert(condition: bool);`. Both back ends call the same functions:
`Call::library` is the place in `libraryFunctions()`, and the arguments travel as an array of
`Value`. A function throws `std::runtime_error` to stop the program at the call. One with
`neverReturns` always does, and then nothing behind the call runs.

In the IR such a call is a `runtime` instruction with the number of the function and the
arguments as words of 64 bits, and `unreachable` follows one that never returns. The entry on
the other side is `src/runtime/library.cpp`. It turns exceptions into errors with a trace, as
none may pass through compiled code, and keeps the arguments alive while the function runs.
Optimization passes may assume that a library function does not touch the arrays, structs and
variables of the program.

### Enums

`Type::form` says how the values of an enum are stored:

| Form | When | Value |
|---|---|---|
| `Index` | no variant has a payload | an int, the number of the variant |
| `Nullable` | two variants, one empty, the other with one reference that is never null | null for the empty variant, otherwise the payload itself |
| `Object` | all others | a struct object of the type `Variant::layout`: field 0 is the number, the payload starts at field 1. An empty variant is one constant object outside the heap |

An enum object never changes after it was made: nothing writes to its number or its payload,
and the payload symbols of a match are copies. `==` only works on the form `Index`.

In the IR, `enum.number` reads which variant an object is, `enum.get` one value of its
payload, and `payload` turns a `Nullable` enum into what it contains. The last two are right
only in the arm that the match has chosen, so no pass moves them in front of a branch.
Reading through a null pointer or a value of another type would be the result.

### match

An arm of a `MatchStmt` has the numbers of the variants it is for, a symbol for each payload
value (or null if nobody uses it), and a body. An arm for several variants has no payload.
`otherwise` runs for the variants without an arm. The checker has proved that they are all
covered, so if every variant has an arm, `otherwise` is empty and nothing can reach it.

The checker turns nested patterns, literals, guards and structs into `MatchStmt`, `IfStmt` and
variables (`src/check/lower_match.cpp`). Four consequences:

- A `LetStmt` can have no `init`. The variable gets its value from assignments, and always has
  one before it is read. A reference starts as null, for the collector.
- An arm that several places of the match lead to stands behind the tests. Those places reach it
  with a `LeaveStmt`, which jumps behind a `BlockStmt` that has an exit. `levels` counts only
  blocks with an exit, and never crosses a function.
- `return`, `break` and `continue` can stand inside a `BlockExpr`, in the middle of an
  expression. The rest of that expression is then never evaluated.
- Control never reaches the end of a function that returns a value, but the statements alone
  do not always show it. The end can be treated as unreachable.

## Adding a node or a type

`src/ir/lower.cpp` visits the same variants, so a new node does not compile until it is
handled there. If the native side is not ready, add one line that calls `unsupported(loc,
"what it is")` (error E504). The user then sees "... is not supported by the native backend yet", with the
position. Nothing may be skipped silently.

Every golden program and every example of the language guide also runs as a native program.
A golden program that uses an unsupported feature is listed in `tests/native/unsupported.txt`; it must then fail with exactly that message. A
listed program that starts to work fails the test too, so the list can only shrink.

## The native back end

| Step | Files | What it does |
| --- | --- | --- |
| Lower | `ir/lower.cpp` | Turns the tree into a graph of blocks. Loops get their test at the end and a copy of it in front. Variables are still loads and stores. |
| Optimize | `opt/` | SSA form, then the passes below. `--dump-ir` shows the IR after each one, `--no-pass NAME` leaves one out, `--verify-ir` checks the graph after each. |
| Select | `native/select.cpp` | Chooses machine operations with any number of registers. |
| Separate early exits | `native/early_exit.cpp` | Finds the blocks in front of the first call from which the function can return. They run before it makes its stack frame. A short return that they share with the rest is copied for them. |
| Coalesce | `native/coalesce.cpp` | Gives the values that a phi merges one register if they are never needed at the same time, so that nothing has to be copied. |
| Allocate registers | `native/regalloc.cpp` | Linear scan that splits lifetimes. Also makes the stack maps. Constants are computed again instead of being stored. |
| Remove dead moves | `native/dead_moves.cpp` | Drops moves into registers that nothing reads anymore. The allocator makes some where it connects the pieces of a split value. |
| Emit | `native/arm64.cpp`, `native/x64.cpp` | Writes assembly. The assembler and linker of the system do the rest. |

| Pass | What it does |
| --- | --- |
| `mem2reg` | Puts variables into SSA form. Always runs. With `-g --no-opt`, the assignments stay as well, for debuggers. |
| `simplify-cfg` | Removes blocks that nothing reaches, joins those that always follow each other, and skips empty ones. |
| `gvn` | Simplifies, and computes everything only once. Also forwards what was just stored. |
| `sccp` | Finds constants and branches that always go the same way, even through loops. |
| `loop-recursion` | Turns a call of the function itself at its end into a jump, except for one round in a hundred, so that endless recursion still ends in a stack overflow. |
| `inline` | Copies small functions into their callers, and a small recursive one into itself, several levels deep. |
| `loop-rotation` | Moves the test of a loop to its end, with a copy in front. If there are several ways back to the test, they meet there first. |
| `scalar-replacement` | Replaces an object by its fields if it never leaves the function. |
| `string-equality` | Compares a string with a literal in place: first the length, then the bytes. Only for a longer literal of the same length it still calls the runtime. |
| `jump-threading` | Skips a test for control that comes from where its outcome is known. |
| `string-building` | Lets a loop that appends to a string write into one buffer, and makes the string at the end. |
| `licm` | Moves work out of loops. |
| `check-elimination` | Removes bounds checks and other checks that cannot fail. |
| `array-lengths` | Keeps the lengths of arrays in registers while a loop pushes or pops. They go back into the array where somebody could look at it. |
| `array-room` | Tells an array that has to grow in a counting loop how many rounds are left, so that it does so once and not again and again. |
| `strength-reduction` | Replaces division by a constant with a multiplication or shifts. |
| `dce` | Removes what nobody uses. |
| `if-conversion` | Replaces a branch around a little work by a select. |
| `vector-loops` | Does four or eight rounds of a loop over arrays of floats or ints at once and leaves the rest to the old loop. It calculates, adds up ints, counts, finds the largest or smallest number, and computes both ways of an `if`. A store that only some rounds do is fine if the round has read the item. |
| `count-bytes` | Looks at sixteen characters at once in a loop that only counts, and leaves the rest to the old loop. |
| `last-round` | Keeps what one round of a loop has computed or written in a register if the next round needs it again. |
| `float-pairs` | Calculates with two floats at once where neighbouring fields are treated alike. |
| `early-work` | Moves products that do not need the result of a division or a root in front of it. Only for arm64. |
| `bypass-checks` | Frees the remaining checks from the order that kept them safe. Always runs, last. |

Things that a pass has to respect:

- A check returns the value that it has checked, and whatever relies on the check uses that
  result. So no pass can move the use in front of the check by mistake.
- The test whether an object is there is a branch, and nothing ties the reads behind it to it.
  Where scalar replacement has merged objects that may be missing, their fields are null. A pass
  that reads an object earlier than the program does has to ask `opt/nulls.h` first.
- Everything that prints, fails or stores stays in order. A new object that nobody uses may
  be dropped, so a program near its memory limit can behave differently in the VM.
- References that live across a call that can collect are in stack slots, and the stack map
  of the call lists those slots. Objects never move.
- Compiled code allocates small objects itself, from the runs in `loonie_runs` (see
  `blocks.h`). Only when a run is used up does it call the runtime, which can collect then.
  `native/layout.h` has the layout of every object, and `layout.cpp` checks it against
  `heap.h` when the project is built.

## State

Both back ends run the whole language. The native one writes code for arm64 and x86-64, on
macOS and Linux.
