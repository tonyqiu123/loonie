# Programs in more than one file

A file can use what another one declares. `import geometry;` finds `geometry.loonie` in the same
folder, and then the names of that file stand behind its name.

`geometry.loonie`:

```
struct Point { x: float, y: float }

fn distance(a: Point, b: Point) -> float { return _length(a.x - b.x, a.y - b.y); }

// Only for this file, because the name starts with _.
fn _length(x: float, y: float) -> float { return sqrt(x * x + y * y); }
```

`main.loonie`:

```
import geometry;

let start = geometry.Point(0.0, 0.0);
print(geometry.distance(start, geometry.Point(3.0, 4.0)));  // 5.0
```

- `import shapes.round;` finds `shapes/round.loonie`, and its names stand behind `round`.
- `import shapes.round as r;` gives it another name.
- `import geometry { Point, distance };` brings just these two, and they need nothing in front.
  An enum brings its variants along. With `as g { Point }`, all the others are there too, as
  `g.distance`.

A file is looked for next to the one with the import, and then in the folders above, up to the
folder of the file that was started. So files in a subfolder can share one from further up.

Imports stand at the start of a file. An imported file can declare functions, types, interfaces
and constants, but it has no statements of its own: only the file that is started runs. That
means there are no global variables in imported files, and it never matters in which order they
are read. Two files cannot import each other; what both need goes into a third one.

Methods belong to the type and not to the file. Whoever has a value can call them, with or
without an import. So a large type can be spread over several files that call each other's
methods, as long as the program imports all of them. Only the fields and methods that start with `_` are for the file alone, and a
struct with such a field cannot be made with `Name(...)` elsewhere. Give it a function `new`.

## The standard library

Files that start with `std` come with the compiler.

```loonie
import std.math;
import std.math as m { PI };

print(math.floor(2.7), math.gcd(12, 18), m.cos(PI));
```

```output
2.0 6 -1.0
```

| File | What is in it |
|---|---|
| [`std.heap`](../../std/heap.loonie) | a list that gives the smallest item first |
| [`std.io`](../../std/io.loonie) | files, input, arguments, `exit` |
| [`std.json`](../../std/json.loonie) | reading and writing JSON |
| [`std.math`](../../std/math.loonie) | constants, angles, powers, rounding |
| [`std.random`](../../std/random.loonie) | random numbers, shuffling |
| [`std.time`](../../std/time.loonie) | the time of day |

What nearly every program needs is always there without an import: `Option`, `Result`, `Map`,
`Set`, and the methods of the builtin types. They are in [`std/prelude`](../../std/prelude). A
program can declare the same names again and then uses its own.
[The standard library](library.md) shows what there is.
