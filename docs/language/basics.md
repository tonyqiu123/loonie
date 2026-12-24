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
| `int` | `42`, `-7` | 64 bits. Overflow wraps around. |
| `float` | `1.5`, `2.0`, `1e-9` | 64 bits, IEEE 754 |
| `bool` | `true`, `false` | |
| `string` | `"text"` | bytes; the escapes are `\n`, `\t`, `\"` and `\\` |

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

## Operators

From the tightest to the loosest:

| Operators | Work on |
|---|---|
| `-x`, `!x` | numbers; bools |
| `*`, `/`, `%` | two ints or two floats; `%` only on ints |
| `+`, `-` | two ints or two floats; `+` also joins two strings |
| `<`, `<=`, `>`, `>=` | two ints or two floats |
| `==`, `!=` | two values of one type, but not arrays or functions |
| `&&` | bools; the right side runs only if the left one is true |
| <code>&#124;&#124;</code> | bools; the right side runs only if the left one is false |

Int division drops the fraction, and dividing an int by zero is a run-time error. There
are no implicit conversions: use `float(n)`, `int(x)` and `str(value)`.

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

`x += e` is short for `x = x + e`, and `-=`, `*=`, `/=` and `%=` work the same way. The
left side can also be an array item or a field. Its parts are evaluated once:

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

## Strings

`len(s)` is the number of bytes, `s[i]` is a string with the byte at `i`, and `+` makes a
new string. A string never changes, but building one piece by piece is still fast: strings
share their bytes where they can, so `s += piece` copies only the piece most of the time.

```loonie
let word = "loon";
word += "ie";
print(word, len(word), word[0]);
```

```output
loonie 6 l
```
