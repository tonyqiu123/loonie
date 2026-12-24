# Your turn

Two small features are left open on purpose. The best way to be ready for questions about
this code is to have added something to it. Both have ready tests that are switched off.

Before you start, read [WALKTHROUGH.md](WALKTHROUGH.md) once, and build:

```
cmake -S . -B build
cmake --build build -j4
ctest --test-dir build -j4
```

Work on a branch for each feature. If you move lines around, `python3 docs/check_refs.py
--fix` repairs the line numbers in the walkthrough.

## 1. Inclusive ranges: `a..=b`

About 30 lines in seven files. `for i in 1..=3` runs with 1, 2 and 3. It looks like a change
to one comparison. It is not, and finding out why is the point.

Turn on the tests and watch them fail:

```
cmake -S . -B build -DLOONIE_INCLUSIVE_RANGE=ON
cmake --build build -j4
ctest --test-dir build -R "inclusive_range" --output-on-failure
```

They are in `tests/your_turn/`: one program that uses the new range in every way, and one
that must be rejected with a clear error.

### Steps

1. **Lexer** (`src/syntax/lexer.h`). Add one line to the token table.
   *Hint:* read the comment above `symbol()` in `src/syntax/lexer.cpp`. Where in the table
   does the line have to go?
2. **Trees** (`src/syntax/syntax.h` and `src/tree.h`). Both have a `ForStmt`, and both have to
   remember which kind of range it is. Why are there two?
3. **Parser** (`src/syntax/parse_statements.cpp`). `forStatement()` accepts either token.
4. **Checker** (`src/check/statements.cpp`). It only has to copy your new field.
5. **Compiler** (`src/compile/statements.cpp`). Look at the bytecode of a loop first:
   `build/loonie --no-opt --dump-bytecode` on a file with `for i in 0..3 { print(i); }`. There
   are two tests, one before the first round and one after each round. Both must change.
   *Hint 1:* `FOR_LOOP` adds 1 and then asks `i < limit`. Which round gets lost?
   *Hint 2:* `for i in a..b + 1` is the first idea everyone has. The test program has a loop
   that ends at 9223372036854775807. What does `b + 1` give there?
   *Hint 3:* no new instruction is needed, if you ask the question before you count up.
   *Hint 4:* `continue` must still count up. Check where its label is bound.
6. **Native back end** (`src/ir/lower.cpp`). It gets the same tree and builds the same loop
   again, out of basic blocks. Until it knows your field, `--native` quietly runs `1..=3` as
   `1..3`, and the `native` tests fail.
   *Hint:* the block that counts up can no longer be the end of the body. Look at
   `build/loonie --dump-ir` for a loop, before and after.

`loonie fmt` works without a change, but it puts spaces around the new symbol. The two lines
with `Tok::DotDot` in `tools/format.cpp` say why.

### Questions to answer for yourself

- Why can a normal `a..b` loop never overflow? (There is a comment in `src/vm.cpp`.)
- What does your loop cost per round, compared with a normal one? Measure it. Would a new
  instruction be worth it?
- How would you add a step, as in `for i in 0..100 by 5`? What about a step of -1?

## 2. One more peephole rule: `JUMP_LT_INT`

About 30 lines in three files. It adds one instruction and makes a benchmark faster, so
you can measure your own work.

Look at the start of `fib`:

```
$ build/loonie --dump-bytecode bench/fib.loonie
fn fib: 1 parameters, 6 registers
    3    0  LOAD_INT      r2, 2
         1  JUMP_LT_I     r0, r2, 0
         2  JUMP          -> 4
```

Every call loads the constant 2 into a register, only to compare with it once. A compare
instruction with the constant inside saves that step:

```
    3    0  JUMP_LT_INT   r0, 0, 2
         1  JUMP          -> 3
```

Turn on the tests:

```
cmake -S . -B build -DLOONIE_COMPARE_CONSTANT=ON
cmake --build build -j4
ctest --test-dir build -R "compare_constant" --output-on-failure
```

`golden.compare_constants` passes already. It checks the results of comparisons around the
limits, and it must stay green.

### Steps

1. **Instruction** (`src/bytecode.h`). Add one line to the opcode table, next to
   `JUMP_LT_I`. The constant has to be a signed 8-bit number. If you make it operand `c`,
   `Instr::sc()` already reads it. The operand string is then `"rus"`. The disassembler
   works without any change.
2. **VM** (`src/vm.cpp`). One line. Copy `JUMP_LT_I` and change where the right side comes
   from.
3. **Peephole pass** (`src/peephole.cpp`). Tell `controlsNextJump` about the new
   instruction. What would go wrong without that? (Read `dropUnreachable`.)
4. **The rule** (`src/peephole.cpp`). Write a function like `addSmallConstant` that turns
   `LOAD_INT t, k; JUMP_LT_I x, t, when` into the new instruction, and add it to `kRules`.
   *Hint:* check three things: the register is a temporary, it is the right operand and not
   the left one, and the constant fits in 8 bits. After this step, two of the three unit
   tests pass (`build/unit_tests your_turn`).
5. **The other directions.** `x <= 5`, `x > 5` and `x >= 5` still use two instructions. You
   do not need more opcodes. For whole numbers, `x <= 5` is the same as `x < 6`. And `x > 5`
   is compiled as `5 < x`, which is the same as "not `x < 6`".
   *Hint:* which operand flips the meaning of the jump?

### Measure it

Build `main` into its own folder first, then your branch into the usual one:

```
git switch main
cmake -S . -B build-before && cmake --build build-before -j4
git switch your-branch
cmake -S . -B build && cmake --build build -j4
python3 bench/run.py --column before=build-before/loonie --column after=build/loonie
```

In a trial version, fib went from 0.153 s to 0.133 s on an M4 (median of 11 runs).
spectral_norm went from 0.258 s to 0.273 s, although its inner loops do not use the new
instruction. The likely reason is that one more handler moves the machine code of the
others around. Expect effects like that, and report them too.

Then let the fuzzer look for mistakes: `python3 tests/fuzz/fuzz.py build/loonie --seconds 60`.

### Questions to answer for yourself

- Why does the rule see `JUMP_LT_I`, when the compiler emits `LT_I` and `JUMP_IF_FALSE`?
- Why is `x <= 127` left alone?
- Why would this trick with `x < 6` be wrong for floats?
