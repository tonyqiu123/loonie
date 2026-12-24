# Control flow

## if

The condition is a bool. The braces are required, the parentheses are not.

```loonie
fn size(n: int) -> string {
  if n < 10 {
    return "small";
  } else if n < 100 {
    return "medium";
  }
  return "large";
}
print(size(5), size(50), size(500));
```

```output
small medium large
```

An `if` is also a value. Then every block ends with an expression that has no `;` behind it,
and there has to be an `else`. Other statements can stand in front of the value.

```loonie
let price = 80;
let label = if price > 100 { "expensive" } else { "fine" };
let total = if price > 50 {
  let discount = price / 10;
  price - discount
} else {
  price
};
print(label, total);
```

```output
fine 72
```

## while

```loonie
let n = 27;
let steps = 0;
while n != 1 {
  if n % 2 == 0 { n /= 2; } else { n = 3 * n + 1; }
  steps += 1;
}
print(steps);
```

```output
111
```

## for

`for i in a..b` runs with `a`, then `a + 1`, and so on, and stops before `b`. Both ends are
evaluated once. The loop variable cannot be assigned to, and every round has its own, so a
closure can keep it.

```loonie
let sum = 0;
for i in 1..5 { sum += i; }
print(sum);
```

```output
10
```

`for x in items` goes through an array, or through the chars of a string. With a second
name, the first one is the position. The length is read once, before the first round.

```loonie
let words = ["one", "two", "three"];
for i, word in words {
  for c in word {
    if c == 'o' { print(f"{i}: {word} has an o"); }
  }
}
```

```output
0: one has an o
1: two has an o
```

A loop can also run over [containers of your own](data.md#containers-of-your-own).

## break and continue

`break` leaves the innermost loop. `continue` starts its next round.

```loonie
for i in 0..10 {
  if i % 2 == 0 { continue; }
  if i > 7 { break; }
  print(i);
}
```

```output
1
3
5
7
```

Outside of a loop they are an error. A function inside a loop is not in that loop:

```loonie
for i in 0..3 {
  let stop = fn() { break; };
  stop();
}
```

```output
error[E403]: 'break' outside of a loop
 --> example.loonie:2:21
  |
2 |   let stop = fn() { break; };
  |                     ^~~~~
```

## Every path has to return

A function with a return type must return on every path. The checker knows that nothing
comes after `while true` if no `break` leaves it:

```loonie
fn firstPower(above: int) -> int {
  let power = 1;
  while true {
    if power > above { return power; }
    power *= 2;
  }
}
print(firstPower(1000));
```

```output
1024
```

```loonie
fn sign(n: int) -> int {
  if n > 0 { return 1; }
  if n < 0 { return -1; }
}
```

```output
error[E401]: 'sign' can reach its end without returning int
 --> example.loonie:1:4
  |
1 | fn sign(n: int) -> int {
  |    ^~~~
```

## Stopping the program

`panic(message)` ends the program with a run-time error. It is for what can only be a mistake
in the program itself. A function that can fail for other reasons gives back a
[Result](enums.md#result-and--errors-that-travel) instead.

```loonie
fn average(numbers: [float]) -> float {
  if len(numbers) == 0 { panic("no numbers to take the average of"); }
  let sum = 0.0;
  for n in numbers { sum += n; }
  return sum / float(len(numbers));
}
print(average([1.0, 2.0]));
print(average([]));
```

```output
1.5
runtime error: no numbers to take the average of
 --> example.loonie:2:26
  |
2 |   if len(numbers) == 0 { panic("no numbers to take the average of"); }
  |                          ^~~~~
stack trace, most recent call first:
  at average (example.loonie:2:26)
  at script (example.loonie:8:7)
```

Nothing comes after a panic, so a function may end with one instead of a `return`, and so may an
arm of a `match` that needs a value.

`assert(condition)` does nothing if the condition is true, and otherwise stops the program with
the message `assertion failed`. If the condition is a comparison, the report shows both values.
A second argument is a message, which is put together only when the assertion fails.

```loonie
fn withTax(cents: int) -> int { return cents + cents * 13 / 100; }
assert(withTax(200) == 226);
assert(withTax(50) == 57, "half cents go up");
```

```output
runtime error: assertion failed: half cents go up
  left:  56
  right: 57
 --> example.loonie:3:1
  |
3 | assert(withTax(50) == 57, "half cents go up");
  | ^~~~~~
stack trace, most recent call first:
  at script (example.loonie:3:1)
```
