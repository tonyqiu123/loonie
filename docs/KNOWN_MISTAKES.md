# Known mistakes

Programs that a version of the compiler, or a commit on `main`, has translated into something wrong, or
has refused although nothing is wrong with them.
Mistakes of releases are also in the [notes of these releases](https://github.com/tonyqiu123/loonie/releases).

## A correct program is refused

| | |
|---|---|
| Releases | v0.5.0 to v0.8.1. Repaired in v0.9.0. v0.4.0 and older ones do not have it |
| Machines | Compiled programs on arm64, with Linux and macOS. Not seen on x86-64. The VM runs them |
| Way around it | v0.9.0. In the older ones, `--no-opt`, for `loonie --native` and `loonie build`, or the VM (`loonie FILE`) |

Nothing is wrong with this program:

```
struct Point { x: float, y: float }
let points = [Point(0.5, 0.25), Point(1.0, 2.0)];
for p in points {
  for i in 0..3 {
    p.x = (p.x + 3.0) * 3.0;
    p.y = (p.y + 3.0) * 3.0;
  }
  print(p.x, p.y);
}
```

But on arm64, these versions stop with exit code 71 and this message:

```
error: loonie_fn_0_script: a value is used before it is defined
```

It makes no program then, so there is no wrong result. With `--no-opt`, all of these versions compile it,
and it prints the right numbers.

It takes a loop, two neighbouring fields that are treated alike, and a number that is a factor and
something else as well. Compiled programs calculate `x` and `y` at once. The sum needs 3.0 twice, in a
register for two floats. The product can take a single 3.0 for both halves, but only on arm64. The
compiler loads such constants in front of the loop, and here it saw only the sum. So nothing loaded the
single 3.0 that the product relies on. Before the compiler hands out the registers, it checks that every
value is written before it is read, and there it stops.

The fuzzer found it in the tests of a new pass, before that was on `main`: twice in about 17,000 programs.
Now it writes such loops on purpose. They are also in
[shared_factor.loonie](../tests/golden/programs/shared_factor.loonie).

## The wrong item of an array

| | |
|---|---|
| Releases | v0.7.0, v0.7.1 and v0.8.0. Repaired in v0.8.1. v0.6.0 and older ones do not have it |
| Commits | `a7c0093` to `347943b`, 2026-12-24 to 2026-12-26. Repaired by `89a15da` |
| Machines | Compiled programs on x86-64. Never on arm64, and never the VM |
| Way around it | v0.8.1. In the older ones, `--no-opt`, for `loonie --native` and `loonie build`, or the VM (`loonie FILE`) |

This program prints "four" and 70. Compiled for x86-64 by one of these versions, it prints 60 instead:

```
struct Box { xs: [int] }

fn pick(n: int) -> int {
  let b = Box([10, 20, 30, 40]);
  for i in 0..n {
    if i == 1 { b.xs = b.xs; }
  }
  let k = 0;
  if len(b.xs) == 4 { k = 1; print("four"); } else { print("other"); }
  return b.xs[k + 2] + b.xs[k + 1];
}
print(pick(3));
```

It reads `b.xs[1]` where the program says `b.xs[2]`. There is no error message, the result is just wrong.
Writes are hit in the same way: `b.xs[k + 1] = 8` changes `b.xs[1]`.

**The wrong address can also lie outside of the array**, up to 8 MB away. This reads the word behind the
last item if `k` turns out to be 4 as late as above, and a write in its place would change memory that
belongs to something else. With a constant of 1,000,000, such a program crashed (exit code 139):

```
if k >= 1 && k <= len(b.xs) { return b.xs[k - 1]; }
```

An address on x86-64 has room for a constant. So for an index like `k + 1`, the back end puts `k` into a
register and the 1 into the address. If `k` is a constant itself, it needs no register, and then the
back end forgot the 1. That should never happen, because the optimizer adds up constants long before.
But here it finds out very late that the array has four items and that `k` is 1, and no pass after that
adds up anything. It also takes an index without a check of its own. The check of `k + 1` is gone,
because `k + 2` is checked before it, and that of `k - 1` because of the condition.

On arm64, only two items at once have an address like this. Only one pass makes such accesses, and
always with the counter of a loop as the first part, which is never a constant.

The fuzzer had never made such a program. The mistake came to light in the tests of a new pass, which is
not on `main` and makes such sums often. Now the fuzzer writes them, and finds the mistake in v0.8.0
within about a hundred programs. These cases are also in
[late_index.loonie](../tests/golden/programs/late_index.loonie) and
[late_index_far.loonie](../tests/golden/programs/late_index_far.loonie).

## A product is made with the old value of a field

| | |
|---|---|
| Commits | `319c3a0` to `efa2e84`, on `main` from `01d1e21` on, 2026-12-25. Repaired by `81d91d7` |
| Releases | None. v0.8.0 and all versions before it do not have the pass |
| Machines | Compiled programs on arm64. Between `319c3a0` and `2867303`, also on x86-64. Never the VM |

[This program](../tests/golden/programs/two_names.loonie) shows it. Here `a` and `b` can be the same
object:

```
fn change(a: Point, b: Point, m: float) -> float {
  let part = m / a.z;
  a.x = b.x * part;
  a.y = b.y * part;
  return b.y * m + part;
}
```

For one point with the fields 1, 2 and 4, and `m` = 3, the result is 5.25. Compiled programs gave 6.75.

A division takes long, so the pass `early-work` does products first that do not need its result. A
product may not move across a store that changes one of its factors. But an earlier pass had made one
instruction of the two stores, which writes `x` and `y` at once, and `early-work` only knew about `x`.
So it read `b.y` too early.

The tests and the fuzzer had missed it. It takes two stores like these, a division in front of them,
and two names for one object that the compiler cannot see through, and the fuzzer hardly ever made all
three at once. It does now, and finds the mistake in the old compiler within minutes. The case is also
in [early_work.loonie](../tests/golden/programs/early_work.loonie).

## A load runs before the check that allows it

| | |
|---|---|
| Commits | `319c3a0` to `2bd7c50`, on `main` from `01d1e21` on, 2026-12-25. Repaired by `b5750e7` |
| Releases | None, as above |
| Machines | Compiled programs on arm64. Between `319c3a0` and `2867303`, also on x86-64. Never the VM |

Such a program stops with a memory fault (exit code 139) and not with its error message. That can only
happen to programs that stop with a runtime error anyway. In
[this one](../tests/golden/runtime_errors/check_before_load.loonie), `before` is `i - 1`, and `i` is far
too large:

```
let part = m / (m + float(before));
return xs[i] * part + xs[before] * m;
```

If `i` is in range, `before` is, too, so the compiler had removed the check of `xs[before]`. But then
`early-work` did the second product before the division, and so before the check of `xs[i]`. Another
pass that moves loads, `licm`, had known about this case from the start, and `early-work` had not. The
same could happen with a [global](../tests/golden/runtime_errors/check_before_global.loonie) that has no
value yet.

This one was found by reading all passes that move loads, after the first mistake.
