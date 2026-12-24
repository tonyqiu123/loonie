# Functions

The types of the parameters and of the result are written out. A function without `->`
returns nothing. Functions at the top level can call each other in any order.

```loonie
fn isEven(n: int) -> bool {
  if n == 0 { return true; }
  return isOdd(n - 1);
}
fn isOdd(n: int) -> bool {
  if n == 0 { return false; }
  return isEven(n - 1);
}
print(isEven(10), isOdd(10));
```

```output
true false
```

## Functions are values

A function type is written `fn(int, int) -> bool`. A function without a name is an
expression.

```loonie
fn apply(f: fn(int) -> int, times: int, x: int) -> int {
  for i in 0..times { x = f(x); }
  return x;
}
print(apply(fn(x: int) -> int { return x * 2; }, 10, 1));
```

```output
1024
```

## Closures

A function can use the variables around it, and it shares them: a change on one side is
seen on the other. They live on after the outer function has returned.

```loonie
fn makeCounter(step: int) -> fn() -> int {
  let count = 0;
  return fn() -> int {
    count += step;
    return count;
  };
}
let byOne = makeCounter(1);
let byTen = makeCounter(10);
print(byOne(), byOne(), byTen(), byOne());
```

```output
1 2 10 3
```
