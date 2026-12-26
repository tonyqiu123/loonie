# Known mistakes

Programs that a version of the compiler, or a commit on `main`, has translated into something wrong.
Mistakes of releases are also in the [notes of the release](https://github.com/tonyqiu123/loonie/releases)
that repairs them.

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
