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
   `Call::callee` is null for a builtin and for a new struct, whose type is `Expr::type`.
4. Types are unique, so comparing pointers compares types.
5. A `Loc` is enough to find the source line. `Loc::file` is a number in `Program::sources`.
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
| Method call `a.f(b)` | `Call` of a top-level function with `a` as the first argument |
| `for x in items` | `BlockStmt { let items; ForStmt over the positions { let x = items[position]; body } }` |
| `f"a {x}"` | `"a " + str(x)`, strings joined from left to right |
| `const` | nothing: the checker puts the literal in place of every use |
| `~x` | `x ^ -1` |
| `int(c)` of a char | the same expression with the type int |
| Map, set, heap, sort | ordinary generic Loonie code in `std/` on arrays and structs, plus a `hash` builtin |

Features that need nodes of their own, with the shape the native back end expects:

| Feature | Nodes |
|---|---|
| `break`, `continue` | `BreakStmt`, `ContinueStmt`, always inside a loop of the same function |
| Enums | `Type::Kind::Enum` with a list of variants, each with payload types; `EnumLit { variant, args }` |
| `match` | `MatchStmt { subject, arms }`; an arm has a variant index (or none, for the default), one `Symbol` per payload value, and a body. The checker has proved that the arms cover everything |

An enum with no payload anywhere is an int, the index of the variant. Any other enum is a
reference to an object whose first word is the index of the variant.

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
| Allocate registers | `native/regalloc.cpp` | Linear scan that splits lifetimes. Also makes the stack maps. |
| Emit | `native/arm64.cpp`, `native/x64.cpp` | Writes assembly. The assembler and linker of the system do the rest. |

| Pass | What it does |
| --- | --- |
| `mem2reg` | Puts variables into SSA form. Always runs. |
| `simplify-cfg` | Removes blocks that nothing reaches, joins those that always follow each other, and skips empty ones. |
| `gvn` | Simplifies, and computes everything only once. Also forwards what was just stored. |
| `sccp` | Finds constants and branches that always go the same way, even through loops. |
| `inline` | Copies small functions into their callers, and a small recursive one once into itself. |
| `licm` | Moves work out of loops. |
| `check-elimination` | Removes bounds checks and other checks that cannot fail. |
| `strength-reduction` | Replaces division by a constant with a multiplication or shifts. |
| `dce` | Removes what nobody uses. |
| `bypass-checks` | Frees the remaining checks from the order that kept them safe. Always runs, last. |

Things that a pass has to respect:

- A check returns the value that it has checked, and whatever relies on the check uses that
  result. So no pass can move the use in front of the check by mistake.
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
