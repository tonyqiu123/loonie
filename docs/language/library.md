# The standard library

It is written in Loonie, and its source is the place to look for the details: short files in
[`std/`](../../std). This page shows what is there. The virtual machine runs all of it, but
`loonie build` refuses `panic`, `assert` and what uses them or calls C++, such as `split`.

## Without an import

Strings are rows of bytes and never change, so every method gives a new one.

```loonie
let line = "  name = Ada Lovelace ";
let parts = line.trim().split(" = ");
print(parts, parts[1].words(), parts[0].upper());
print("a-b-c".replace("-", "+"), "ab".repeat(3), "loonie".startsWith("loo"));
print("loonie".indexOf("on"), "loonie".contains("x"), ["a", "b"].join(", "));
print("42".toInt(), "4x2".toInt(), "2.5".toFloat(), 3.14159.fixed(2), 255.toBase(16));
```

```output
["name", "Ada Lovelace"] ["Ada", "Lovelace"] NAME
a+b+c ababab true
Some(2) false a, b
Some(42) None Some(2.5) 3.14 ff
```

There are also `endsWith`, `lines`, `chars`, `lower`, `padLeft`, `padRight` and `isEmpty`. A char
has `isDigit`, `isLetter`, `isSpace`, `isUpper`, `isLower`, `toDigit`, `upper` and `lower`.

The methods of arrays that take a function leave the array alone. `sort`, `reverse`, `extend`,
`insert`, `remove` and `swap` change it.

```loonie
let numbers = [5, 3, 8, 1];
print(numbers.map(fn(n) => n * n), numbers.filter(fn(n) => n > 2), numbers.sum());
print(numbers.reduce(1, fn(product, n) => product * n), numbers.any(fn(n) => n > 7));
print(numbers.find(fn(n) => n < 5), numbers.indexOf(8), numbers.contains(9), numbers.largest());
print(numbers.sorted(), numbers.reversed(), numbers.zip(["a", "b"]), numbers.get(9));

struct City { name: string, people: int }
let cities = [City("Oslo", 717), City("Rome", 2754), City("Bern", 137)];
cities.sortBy(fn(a, b) => a.people - b.people);
print(cities.map(fn(city) => city.name), cities.first());
```

```output
[25, 9, 64, 1] [5, 3, 8] 17
120 true
Some(3) Some(2) false Some(8)
[1, 3, 5, 8] [1, 8, 3, 5] [(5, "a"), (3, "b")] None
["Bern", "Oslo", "Rome"] Some(City(name: "Bern", people: 137))
```

`sort` works on everything with a method `compare`, and `sortBy` takes a function that says which
of two items comes first. Items that compare equal stay in their order.

`Option` and `Result` have methods for the cases where a `match` would be long.

```loonie
fn port(text: string) -> Result<int, string> {
  let number = text.toInt().okOr(f"{text} is not a number")?;
  if number > 65535 { return Err(f"{number} is too large"); }
  return Ok(number);
}
print(port("80"), port("http"), port("99999").isErr());
print(port("80").map(fn(n) => n + 8000), port("x").or(8080), "7".toInt().unwrap());
```

```output
Ok(80) Err("http is not a number") true
Ok(8080) 8080 7
```

`unwrap()` and `expect("why")` stop the program if there is no value. The error points at the
line that called them.

## Map and Set

A `Map` finds a value by its key. The key can be anything with the methods `equals` and `hash`,
which is everything but floats, functions and types of your own that do not have them.

```loonie
let ages: Map<string, int> = Map.new();
ages["Ada"] = 36;
ages["Alan"] = 41;
ages["Ada"] += 1;
print(ages, len(ages), ages["Ada"], ages.has("Kurt"), ages.get("Kurt"));
for (name, age) in ages { print(name, age); }

let counts: Map<char, int> = Map.new();
for c in "hello" { counts[c] = counts.get(c).or(0) + 1; }
print(counts);
print(counts.remove('l'), counts.keys());

let grid = Map.of([((0, 0), "start"), ((3, 4), "end")]);
print(grid[(3, 4)]);
```

```output
{"Ada": 37, "Alan": 41} 2 37 false None
Ada 37
Alan 41
{'h': 1, 'e': 1, 'l': 2, 'o': 1}
Some(2) ['h', 'e', 'o']
end
```

`map[key]` is for a key that has to be there, and stops the program if it is not. `get` gives an
`Option`. Entries stay in the order in which their keys were added. A loop may change the map
that it runs over: whether it still sees the change is not defined, but nothing breaks.

A `Set` has every item once.

```loonie
let odd = Set.of([1, 3, 5, 3]);
let small = Set.of([1, 2, 3]);
print(odd, odd.has(5), len(odd));
print(odd.add(7), odd.add(7));
print(odd.union(small), odd.intersection(small), odd.difference(small));
```

```output
{1, 3, 5} true 3
true false
{1, 3, 5, 7, 2} {1, 3} {5, 7}
```

A key of your own needs both methods. Equal keys must have the same hash. The hash does not have
to be a good one, because the map mixes it again.

```loonie
struct Point { x: int, y: int }
impl Point {
  fn equals(self, other: Point) -> bool { return self.x == other.x && self.y == other.y; }
  fn hash(self) -> int { return (self.x, self.y).hash(); }
}
let seen = Set.of([Point(1, 2), Point(1, 2)]);
print(len(seen), seen.has(Point(1, 2)));
```

```output
1 true
```

## std.io

Files, the terminal, and the words behind the name of the program.

```loonie
import std.io { readFile, writeFile, appendFile };

fn copy(from: string, to: string) -> Result<int, string> {
  return writeFile(to, readFile(from)?);
}
print(writeFile("list.txt", "bread\n"), appendFile("list.txt", "milk\n"));
print(copy("list.txt", "copy.txt"), readFile("copy.txt").map(fn(text) => text.lines()));
print(copy("nothing.txt", "copy.txt"));
```

```output
Ok(6) Ok(5)
Ok(11) Ok(["bread", "milk"])
Err("No such file or directory")
```

| Function | |
|---|---|
| `readLine() -> string?` | the next line of the input, or `None` at its end |
| `write(text)` | prints without a new line |
| `arguments() -> [string]` | `loonie count.loonie a b` gives `["a", "b"]` |
| `exit(code)` | ends the program at once |

## std.json

`parse` gives an enum that a program can take apart with `match`, and `get` follows a path of
names and places.

```loonie
import std.json { Json, parse };

let order = parse(`{ "id": 17, "items": [{ "name": "pen", "price": 1.5 }] }`).unwrap();
print(order.get("items.0.price").andThen(fn(price) => price.number()), order.get("items.1"));
print(match order.get("items") { Some(List(items)) => len(items), _ => 0 }, order.write());
print(parse("[1, 2").err(), Json.List([Null, Number(2.0), Text("two")]).write());
```

```output
Some(1.5) None
1 {"id":17,"items":[{"name":"pen","price":1.5}]}
Some("1:6: expected ',' or ']'") [null,2,"two"]
```

The other variants are `Bool` and `Object(Map<string, Json>)`. `pretty()` writes a line for each
item. Numbers are floats, so an int above 2^53 is not always exact.

## std.heap

A queue that always gives the smallest item first. A tuple with the priority in front makes it a
queue with priorities.

```loonie
import std.heap { Heap };

let jobs = Heap.of([(3, "sweep"), (1, "bake")]);
jobs.push((2, "open"));
while let Some((_, job)) = jobs.pop() { print(job, jobs.peek()); }
```

```output
bake Some((2, "open"))
open Some((3, "sweep"))
sweep None
```

## std.math, std.random and std.time

```loonie
import std.math;
import std.random { Random };

print(math.sin(math.PI / 2.0), math.pow(2.0, 10.0), math.floor(2.7), math.gcd(12, 18));

let random = Random.new(7);
let cards = [1, 2, 3, 4, 5];
random.shuffle(cards);
print(random.below(6) + 1, cards, random.pick(["heads", "tails"]));
```

```output
1.0 1024.0 2.0 6
6 [3, 5, 1, 2, 4] Some("heads")
```

The same seed always gives the same numbers. `std.time` has `now()`, the seconds since the start
of 1970, which is a seed for numbers that differ every time.
