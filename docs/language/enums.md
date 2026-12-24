# Enums and match

An enum is a type with a fixed list of variants. A variant can have values inside. Its name
starts with a capital letter.

```loonie
enum Shape {
  Circle(float),
  Rect(float, float),
  Empty,
}

fn area(shape: Shape) -> float {
  return match shape {
    Circle(radius) => 3.14159 * radius * radius,
    Rect(width, height) => width * height,
    Empty => 0.0,
  };
}
print(area(Rect(2.0, 3.5)));
print([Circle(1.0), Empty]);
```

```output
7.0
[Circle(1.0), Empty]
```

`match` compares the value with each pattern from the top and runs the first arm that fits.
The names in a pattern are new variables for the values inside.

A variant can be written without its enum. If two enums have a variant with the same name,
the expected type decides, or the name of the enum in front does: `Shape.Empty`.

## Nothing can be forgotten

The patterns have to cover every value, and every arm has to be able to run. So after a new
variant is added, the compiler lists each `match` that does not know it yet.

```loonie
enum Light { Red, Yellow, Green }
fn canGo(light: Light) -> bool {
  return match light { Green => true, Red => false };
}
```

```output
error[E404]: this match does not cover Yellow
 --> example.loonie:3:10
  |
3 |   return match light { Green => true, Red => false };
  |          ^~~~~
  = help: add what is missing, or `_ => ...` for everything else
```

## Patterns

| Pattern | Fits |
|---|---|
| `_` | anything |
| `name` | anything, and gives it a name. It starts with a small letter |
| `7`, `-1`, `'a'`, `"text"`, `true` | that value |
| `Limit` | the value of the constant `Limit` |
| `Circle(p)`, `Shape.Circle(p)` | that variant, if `p` fits the value inside |
| `Point(p, q)` | a struct whose fields fit `p` and `q` |
| `p \| q` | what `p` or `q` fits. They cannot have variables |

Patterns can be nested, and a condition after `if` can say more. An arm with a condition
does not count for covering all values.

```loonie
enum Expr { Num(int), Add(Expr, Expr), Mul(Expr, Expr) }

fn simplify(e: Expr) -> Expr {
  return match e {
    Num(_) => e,
    Add(a, b) => match Add(simplify(a), simplify(b)) {
      Add(Num(0), x) => x,
      Add(x, Num(0)) => x,
      Add(Num(x), Num(y)) => Num(x + y),
      other => other,
    },
    Mul(a, b) => match Mul(simplify(a), simplify(b)) {
      Mul(Num(0), _) | Mul(_, Num(0)) => Num(0),
      Mul(Num(1), x) => x,
      Mul(x, Num(1)) => x,
      other => other,
    },
  };
}
print(simplify(Add(Mul(Num(1), Num(4)), Mul(Num(0), Num(9)))));

fn describe(n: int) -> string {
  return match n {
    0 => "zero",
    1 | 2 | 3 => "small",
    n if n < 0 => "negative",
    _ => "large",
  };
}
print(describe(0), describe(2), describe(-5), describe(50));
```

```output
Num(4)
zero small negative large
```

## match as a value and as a statement

As a value, every arm gives a value of the same type, or it leaves with `return`, `break` or
`continue`. A block gives the value of the expression at its end, if no `;` stands behind it.
As a statement, an arm can also be an assignment. An arm with a block needs no comma.

```loonie
let total = 0;
for word in ["add", "add", "skip", "stop", "add"] {
  let points = match word {
    "skip" => continue,
    "stop" => break,
    _ => len(word),
  };
  match points {
    0 => {}
    _ => total += points,
  }
}
print(total);
```

```output
6
```

```loonie
enum Shape { Circle(float), Box(float, float) }
let sides = match Shape.Box(3.0, 4.0) {
  Circle(_) => 0.0,
  Box(a, b) => {
    let squares = a * a + b * b;
    sqrt(squares)
  }
};
print(sides);
```

```output
5.0
```

## Option: a value that may be missing

Every program starts with `enum Option<T> { Some(T), None }`. The short way to write
`Option<int>` is `int?`. The type says that a value can be missing, and the compiler makes
sure that nobody forgets to look.

```loonie
fn find(items: [int], wanted: int) -> int? {
  for i, x in items {
    if x == wanted { return Some(i); }
  }
  return None;
}
print(find([4, 5, 6], 6), find([4, 5, 6], 7));

fn describe(position: int?) -> string {
  return match position {
    Some(i) => f"found at {i}",
    None => "not there",
  };
}
print(describe(find([4, 5, 6], 6)));
```

```output
Some(2) None
found at 2
```

```loonie
let position: int? = Some(3);
print(position + 1);
```

```output
error[E302]: operator '+' cannot combine Option<int> and int
 --> example.loonie:2:16
  |
2 | print(position + 1);
  |                ^
```

There is no `nil` or `null` in Loonie. Where every reference can be missing, the compiler cannot
say which ones are, so the check is forgotten in one place and the program stops in another. Here
a `Node` is always a node, and only a `Node?` has to be looked into first. A type that contains
itself needs one, or nobody could ever make the first value:

```loonie
struct Node { value: int, next: Node? }

fn sum(list: Node?) -> int {
  let total = 0;
  while let Some(node) = list {
    total += node.value;
    list = node.next;
  }
  return total;
}

let list: Node? = None;
for i in 1..4 { list = Some(Node(i, list)); }
print(sum(list));
print(list);
```

```output
6
Some(Node(value: 3, next: Some(Node(value: 2, next: Some(Node(value: 1, next: None))))))
```

## One pattern: if let, while let, let ... else

`if let` runs its block if the pattern fits. `while let` goes on for as long as it does.

```loonie
enum List { Node(int, List), End }
let list = Node(3, Node(4, Node(5, End)));
if let Node(first, _) = list { print("starts with", first); }

let sum = 0;
while let Node(value, rest) = list {
  sum += value;
  list = rest;
}
print(sum);
```

```output
starts with 3
12
```

`let ... else` is for the case that ends everything. The block after `else` has to leave, so
the names have a value from there on.

```loonie
fn firstWord(text: string) -> string {
  let Some(end) = findSpace(text) else { return text; };
  return text[..end];
}
fn findSpace(text: string) -> int? {
  for i, c in text { if c == ' ' { return Some(i); } }
  return None;
}
print(firstWord("hello there"), firstWord("bye"));
```

```output
hello bye
```

A pattern that fits every value needs no `else`: `let Point(x, y) = p;` takes a struct apart.

## Result and `?`: errors that travel

`enum Result<T, E> { Ok(T), Err(E) }` is for an operation that can fail and says why. A `?`
after such a value takes out what is inside `Ok`. If it is an `Err`, the function returns it
at once. The same works for `Some` and `None` in a function that returns an Option.

```loonie
fn digit(c: char) -> Result<int, string> {
  if c < '0' || c > '9' { return Err(f"'{c}' is not a digit"); }
  return Ok(int(c) - int('0'));
}
fn number(text: string) -> Result<int, string> {
  let value = 0;
  for c in text { value = value * 10 + digit(c)?; }
  return Ok(value);
}
fn add(a: string, b: string) -> Result<int, string> {
  return Ok(number(a)? + number(b)?);
}
print(add("12", "30"));
print(add("12", "3x"));
```

```output
Ok(42)
Err("'x' is not a digit")
```

## How values are stored

An enum without values inside is stored as an int. In an enum with two variants, one of them
empty and the other with one reference inside, such as `string?`, the empty variant is a null
pointer and the other one is the reference itself, so a `string?` takes no more room than a
string. Every other variant with values is an object on the heap that never changes, and an
empty variant exists only once.

`==` works on enums without values inside, and on `Option` and `Result` if it works on what they
contain. Another enum needs a method `equals`, see [methods](methods.md#operators).
