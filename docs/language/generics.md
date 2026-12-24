# Generics

A generic function or struct leaves types open and works for all of them. The open types
are its type parameters, written in `< >` after the name.

```loonie
fn map<T, U>(items: [T], f: fn(T) -> U) -> [U] {
  let out: [U] = [];
  for x in items { push(out, f(x)); }
  return out;
}
print(map([1, 2, 3], fn(x) => x * x));
print(map(["one", "three"], fn(word) => len(word)));
```

```output
[1, 4, 9]
[3, 5]
```

A call does not have to say what `T` and `U` are. They follow from the arguments, or from
the place where the result goes. If neither tells, write them out:

```loonie
struct Stack<T> { items: [T] }
fn newStack<T>() -> Stack<T> { return Stack([]); }

let numbers: Stack<int> = newStack();
push(numbers.items, 5);
let words = newStack<string>();
push(words.items, "five");
print(numbers, words);
```

```output
Stack(items: [5]) Stack(items: ["five"])
```

```loonie
fn newArray<T>() -> [T] { return []; }
let numbers = newArray();
```

```output
error[E306]: cannot tell what 'T' is for this use of 'newArray'
 --> example.loonie:2:15
  |
2 | let numbers = newArray();
  |               ^~~~~~~~
  = help: write it out, as in newArray<...>
```

Only a function or a type can have `<...>` behind its name. A type parameter of a method that
the arguments do not decide comes from the place where the result is used:

```loonie
struct Settings { source: string }
impl Settings {
  fn missing<T>(self) -> T? { return None; }
}

let port: int? = Settings("defaults").missing();
print(port.or(8080));
```

```output
8080
```

## What a type parameter can do

The body is checked for every type that could ever stand for `T`, before anyone calls it. So
it can pass such values around, store them and print them, but nothing that only works for
some types. If it needs more, it takes a function as a parameter, or asks for an
[interface](methods.md#interfaces).

```loonie
fn largest<T>(items: [T]) -> T {
  let best = items[0];
  for x in items { if x > best { best = x; } }
  return best;
}
```

```output
error[E302]: operator '>' does not work on T
 --> example.loonie:3:25
  |
3 |   for x in items { if x > best { best = x; } }
  |                         ^
  = help: T can be any type; write <T: Ordered> for those that have 'compare'
```

```loonie
fn largest<T>(items: [T], isLess: fn(T, T) -> bool) -> T {
  let best = items[0];
  for x in items { if isLess(best, x) { best = x; } }
  return best;
}
print(largest([3, 9, 4], fn(a, b) => a < b));
print(largest(["loonie", "toonie!"], fn(a, b) => len(a) < len(b)));
```

```output
9
toonie!
```

## What it costs

Nothing at run time. The compiler makes a copy of the function for each set of types that
the program uses, so a copy is as fast as a function written by hand for those types. The
price is a longer program. Only the copies in use are made.

```loonie
fn first<T>(items: [T]) -> T { return items[0]; }
print(first([1]), first(["a"]));
let none: [float] = [];
print(first(none));
```

```output
1 a
runtime error: index 0 is out of range for an array of length 0
 --> example.loonie:1:44
  |
1 | fn first<T>(items: [T]) -> T { return items[0]; }
  |                                            ^
stack trace, most recent call first:
  at first<float> (example.loonie:1:44)
  at script (example.loonie:4:7)
```
