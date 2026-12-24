# Methods and interfaces

An `impl` gives a type functions of its own. One whose first parameter is `self` is a method.

```loonie
struct Stack<T> { items: [T] }

impl<T> Stack<T> {
  fn new() -> Stack<T> { return Stack([]); }
  fn push(self, item: T) { push(self.items, item); }
  fn pop(self) -> T? {
    if len(self.items) == 0 { return None; }
    return Some(pop(self.items));
  }
}

let words: Stack<string> = Stack.new();
words.push("one");
words.push("two");
print(words.pop(), words.pop(), words.pop());
```

```output
Some("two") Some("one") None
```

`self` has no type of its own in the list, because it is always the type after `impl`. A
function without `self` belongs to the type, and is called with the name of the type.

Every type can have methods: structs, enums, arrays and the builtin types.

```loonie
impl int {
  fn isEven(self) -> bool { return self % 2 == 0; }
}
impl<T> [T] {
  fn filter(self, keep: fn(T) -> bool) -> [T] {
    let out: [T] = [];
    for item in self { if keep(item) { push(out, item); } }
    return out;
  }
}
print([1, 2, 3, 4].filter(fn(n) => n.isEven()));
```

```output
[2, 4]
```

Which function a call means is known at compile time, so a method costs as much as any other
function, and one that nobody calls costs nothing. A type cannot have two functions with the
same name, and none with the name of a field.

## Interfaces

A type parameter stands for any type, so there is not much that a generic function can do with
such a value. An interface lists methods, and `<T: Shape>` allows only types that have them.

```loonie
interface Shape {
  fn area(self) -> float;
}

fn total<T: Shape>(shapes: [T]) -> float {
  let sum = 0.0;
  for shape in shapes { sum += shape.area(); }
  return sum;
}

struct Square { side: float }
impl Square {
  fn area(self) -> float { return self.side * self.side; }
}
print(total([Square(1.0), Square(2.0)]));
```

```output
5.0
```

`Square` does not say that it is a `Shape`. It fits because it has the methods. In an
interface, `Self` is the type that fits. A type parameter can ask for several interfaces, as
in `<T: Shape + Ordered>`. An impl can too: `impl<T: Shape> T { ... }` gives a method to every
type that fits.

An interface is not a type, so there are no lists of different shapes. An enum can do that:
`enum Shape { Circle(float), Square(float) }` with one method `area` that uses `match`.

## Operators

Two interfaces of the prelude stand behind the comparisons:

```
interface Equal { fn equals(self, other: Self) -> bool; }    // == and !=
interface Ordered { fn compare(self, other: Self) -> int; }  // <, <=, > and >=
```

`compare` gives a number below zero if `self` comes first, zero if neither does, and one above
zero if `other` does. A type with these methods can use the operators, and generic functions
can ask for them.

```loonie
struct Version { major: int, minor: int }
impl Version {
  fn compare(self, other: Version) -> int {
    if self.major != other.major { return self.major - other.major; }
    return self.minor - other.minor;
  }
}
print(Version(1, 9) < Version(1, 10));

fn largest<T: Ordered>(items: [T]) -> T? {
  if len(items) == 0 { return None; }
  let best = items[0];
  for item in items { if item > best { best = item; } }
  return Some(best);
}
print(largest([3, 9, 4]), largest(["b", "ba"]), largest([Version(2, 0), Version(1, 5)]));
```

```output
true
Some(9) Some("ba") Some(Version(major: 2, minor: 0))
```

The other types of the language have these methods too, so `largest([3, 9])` works. An enum
without values inside is ordered as it is declared, and `int(...)` gives the number of the
variant.

```loonie
enum Level { Low, Middle, High }
print(Low < High, Low == High, int(High));
```

```output
true false 2
```

Arrays, options and results are equal if what is inside is equal, and strings and arrays are
ordered like words in a dictionary. Without a method `equals`, `==` on structs asks whether both
sides are the same object.

```loonie
struct Point { x: int, y: int }
let p = Point(1, 2);
print(p == p, p == Point(1, 2), [1, 2] == [1, 2], Some("a") == None, [1, 5] < [2]);
```

```output
true false true false true
```
