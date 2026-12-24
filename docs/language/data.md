# Arrays and structs

## Arrays

`[T]` is an array of `T`. It can grow. An array is a reference: after `let b = a;` both
names stand for the same array.

| | |
|---|---|
| `[1, 2, 3]` | an array with these items |
| `[0; n]` | `n` copies of one value |
| `a[i]` | the item at `i`, from 0; outside of the array it is a run-time error |
| `a[from..to]` | a new array with these items; both ends can be left out |
| `len(a)`, `push(a, x)`, `pop(a)` | length, add at the end, take from the end |

```loonie
let primes: [int] = [];
let isComposite = [false; 30];
for n in 2..30 {
  if isComposite[n] { continue; }
  push(primes, n);
  let multiple = n * n;
  while multiple < 30 {
    isComposite[multiple] = true;
    multiple += n;
  }
}
print(primes, len(primes));
```

```output
[2, 3, 5, 7, 11, 13, 17, 19, 23, 29] 10
```

A slice is a copy, so the original does not see a change to it:

```loonie
let items = [1, 2, 3, 4];
let middle = items[1..3];
middle[0] = 20;
print(items, middle, items[..1], items[3..]);
```

```output
[1, 2, 3, 4] [20, 3] [1] [4]
```

```loonie
let items = [1, 2, 3];
print(items[3]);
```

```output
runtime error: index 3 is out of range for an array of length 3
 --> example.loonie:2:12
  |
2 | print(items[3]);
  |            ^
stack trace, most recent call first:
  at script (example.loonie:2:12)
```

## Structs

A struct is declared at the top level and made by calling its name with a value for every
field. Structs are references too, and `==` asks whether two of them are the same one.

```loonie
struct Point { x: float, y: float }
fn length(p: Point) -> float { return sqrt(p.x * p.x + p.y * p.y); }

let p = Point(3.0, 4.0);
let same = p;
same.x += 2.0;
print(p, length(Point(3.0, 4.0)), p == same, p == Point(5.0, 4.0));
```

```output
Point(x: 5.0, y: 4.0) 5.0 true false
```

A struct variable can be `nil`. The type of `nil` has to be clear from its surroundings.

```loonie
struct Node { value: int, next: Node }
let list: Node = nil;
for i in 0..3 { list = Node(i, list); }
print(list);
```

```output
Node(value: 2, next: Node(value: 1, next: Node(value: 0, next: nil)))
```
