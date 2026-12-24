# Basics

A program is a list of statements, run from top to bottom. Comments start with `//`.

```loonie
print("hello");
print(1 + 2, "and", 3.0 * 0.5);  // print puts spaces between its arguments
```

```output
hello
3 and 1.5
```

## Values

| Type | Values | Notes |
|---|---|---|
| `int` | `42`, `-7`, `1_000`, `0xff`, `0b101` | 64 bits. Overflow wraps around. |
| `float` | `1.5`, `2.0`, `1e-9` | 64 bits, IEEE 754 |
| `bool` | `true`, `false` | |
| `char` | `'a'`, `'\n'` | one byte, 0 to 255 |
| `string` | `"text"`, `f"{count} items"` | bytes that never change |

The escapes in chars and strings are `\n`, `\t`, `\r`, `\0`, `\"`, `\'`, `\\` and `\x41` for the
byte with the number 0x41.

There are also [arrays, structs](data.md) and [functions](functions.md).

## Variables

`let` declares a variable. Its type comes from the value, or you can write it. A block
`{ }` is a scope, and an inner variable may hide an outer one.

```loonie
let count = 3;
let ratio: float = 0.5;
count = count + 1;
{
  let count = "inner";
  print(count);
}
print(count, ratio);
```

```output
inner
4 0.5
```

A variable keeps its type:

```loonie
let count = 3;
count = "three";
```

```output
error[E301]: the value of 'count' must be int, but this is string
 --> example.loonie:2:9
  |
2 | count = "three";
  |         ^~~~~~~
```

## Constants

A `const` has its value at compile time. It can use literals, operators and the constants
above it. Constants of the top level can be used everywhere in the program.

```loonie
const DAY = 24 * 60 * 60;
const WEEK = 7 * DAY;
print(weeks(3_000_000));
fn weeks(seconds: int) -> float { return float(seconds) / float(WEEK); }
```

```output
4.9603174603174605
```

## Operators

From the tightest to the loosest:

| Operators | Work on |
|---|---|
| `-x`, `!x`, `~x` | numbers; bools; ints |
| `*`, `/`, `%` | two ints or two floats; `%` only on ints |
| `+`, `-` | two ints or two floats; `+` also joins two strings |
| `<<`, `>>`, `>>>` | ints: shift left, shift right, shift right and fill with zeros |
| `&` | ints: bits set in both |
| `^` | ints: bits set in one of the two |
| <code>&#124;</code> | ints: bits set in one or both |
| `<`, `<=`, `>`, `>=` | two ints, two floats or two chars |
| `==`, `!=` | two values of one type, but not arrays or functions |
| `&&` | bools; the right side runs only if the left one is true |
| <code>&#124;&#124;</code> | bools; the right side runs only if the left one is false |

Int division drops the fraction, and dividing an int by zero is a run-time error. There
are no implicit conversions: use `float(n)`, `int(x)`, `char(n)` and `str(value)`.

```loonie
let total = 7;
let people = 2;
print(total / people, total % people, float(total) / float(people));
print("total: " + str(total));
```

```output
3 1 3.5
total: 7
```

## Assignment

`x += e` is short for `x = x + e`. All arithmetic, bit and shift operators have such a form.
The left side can also be an array item or a field. Its parts are evaluated once:

```loonie
fn position() -> int {
  print("asked once");
  return 1;
}
let scores = [10, 20, 30];
scores[position()] += 5;
print(scores);
```

```output
asked once
[10, 25, 30]
```

## Bits

Unlike in C, `&`, `^` and `|` bind tighter than comparisons, so `x & 1 == 0` needs no
parentheses. Only the low 6 bits of a shift count matter.

```loonie
let flags = 0b0101;
flags |= 1 << 3;
print(flags, flags & 1 == 1, ~flags, -8 >> 1, -8 >>> 60);
```

```output
13 true -14 -4 15
```

## Strings

`len(s)` is the number of bytes, `s[i]` is the char at `i`, and `+` makes a new string.
`s[a..b]` is the part from `a` up to but not including `b`. Both ends can be left out.

```loonie
let line = "name=loonie";
print(line[0], line[0..4], line[5..], line[..], line[4] == '=');
```

```output
n name loonie name=loonie true
```

A string in backquotes can go over several lines, and a backslash or a quote in it is just that.

```loonie
let page = `<a href="index.html">
  C:\new\home
</a>`;
print(page.lines());
```

```output
["<a href=\"index.html\">", "  C:\\new\\home", "</a>"]
```

In a string that starts with `f"`, the values of the expressions in braces become part of
the text, written as `str` writes them. `{{` and `}}` are braces.

```loonie
let items = ["pen", "ink"];
print(f"{len(items)} items: {items}, {{{1.5 * 2.0}}}");
```

```output
2 items: ["pen", "ink"], {3.0}
```

A string never changes, but building one piece by piece is still fast: strings
share their bytes where they can, so `s += piece` copies only the piece most of the time.

```loonie
let word = "loon";
word += "ie";
print(word, len(word));
```

```output
loonie 6
```

## Chars

A char can be compared with other chars. `int(c)` is its number, `char(n)` goes back, and
`str(c)` makes a string.

```loonie
fn parse(digits: string) -> int {
  let value = 0;
  for c in digits {
    if c >= '0' && c <= '9' { value = value * 10 + int(c) - int('0'); }
  }
  return value;
}
print(parse("12,345") + 1, char(int('a') + 1), "abc" + str('d'));
```

```output
12346 b abcd
```
