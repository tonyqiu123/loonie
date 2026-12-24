# Compile errors

The compiler reports as many errors as it can find in one run. It works in stages: the
syntax, then names and types. A stage only starts when the one before it found nothing, and
a wrong value is reported once and not everywhere it is used.

Every error has a number that never changes.

## E101: a character that has no meaning

Names can use letters from `a` to `z`, digits and `_`. Other characters are fine in strings
and comments.

```loonie
let café = 1;
```

```output
error[E101]: unexpected character 'é'
 --> example.loonie:1:8
  |
1 | let café = 1;
  |        ^
```

## E102: a string without an end

A string has to end on the line where it starts. Use `\n` for a line break.

```loonie
print("abc);
```

```output
error[E102]: this string has no closing '"'
 --> example.loonie:1:7
  |
1 | print("abc);
  |       ^~~~~~
```

## E103: an unknown escape

```loonie
print("C:\temp\quotes");
```

```output
error[E103]: unknown escape
 --> example.loonie:1:15
  |
1 | print("C:\temp\quotes");
  |               ^~
  = help: the escapes are \n, \t, \r, \0, \", \', \\ and \x41 for the byte 0x41
```

## E104: a number that is too big

An int has 64 bits, so the largest one is 9223372036854775807.

```loonie
print(9223372036854775808);
```

```output
error[E104]: this number does not fit in a 64-bit int
 --> example.loonie:1:7
  |
1 | print(9223372036854775808);
  |       ^~~~~~~~~~~~~~~~~~~
```

## E105: something is missing, or something is in the way

```loonie
let total = (1 + 2;
```

```output
error[E105]: expected ')' to match '(', found ';'
 --> example.loonie:1:19
  |
1 | let total = (1 + 2;
  |                   ^
```

## E106: an expression is missing

```loonie
let total = ;
```

```output
error[E106]: expected an expression, found ';'
 --> example.loonie:1:13
  |
1 | let total = ;
  |             ^
```

## E107: a type is missing

```loonie
fn half(x: ) -> float { return x / 2.0; }
```

```output
error[E107]: expected a type, found ')'
 --> example.loonie:1:12
  |
1 | fn half(x: ) -> float { return x / 2.0; }
  |            ^
```

## E108: the left side of an assignment is not a place

Only a variable, an array item or a field can be assigned to.

```loonie
let a = 1;
a + 1 = 2;
```

```output
error[E108]: the left side of '=' cannot be assigned to
 --> example.loonie:2:7
  |
2 | a + 1 = 2;
  |       ^
```

## E109: a declaration in the wrong place

```loonie
fn f() { struct Point { x: int } }
```

```output
error[E109]: a struct can only be declared at the top level
 --> example.loonie:1:10
  |
1 | fn f() { struct Point { x: int } }
  |          ^~~~~~
```

## E110: a wrong character literal

A char is one byte. Letters outside of ASCII take several, so they need a string.

```loonie
let c = 'ab';
```

```output
error[E110]: a character literal holds exactly one byte
 --> example.loonie:1:9
  |
1 | let c = 'ab';
  |         ^~~~
  = help: use a string for more than one: "..."
```

## E111: a digit that the base does not have

```loonie
let flags = 0b102;
```

```output
error[E111]: this is not a number in base 2
 --> example.loonie:1:13
  |
1 | let flags = 0b102;
  |             ^~~~~
```

## E201: an undefined name

The name was never declared, or only in a block that has ended. If a similar name exists,
the error suggests it.

```loonie
let length = 5;
print(lenght);
```

```output
error[E201]: undefined name 'lenght'
 --> example.loonie:2:7
  |
2 | print(lenght);
  |       ^~~~~~
  = help: did you mean 'length'?
```

## E202: a name that is already taken

A block can hide a name from outside, but one scope can declare it only once.

```loonie
let size = 1;
let size = 2;
```

```output
error[E202]: 'size' is already declared in this scope
 --> example.loonie:2:5
  |
1 | let size = 1;
  |     ---- first declared here
2 | let size = 2;
  |     ^~~~
```

## E203: the name of a builtin

```loonie
struct string { length: int }
```

```output
error[E203]: 'string' is a builtin name
 --> example.loonie:1:8
  |
1 | struct string { length: int }
  |        ^~~~~~
```

## E204: an unknown type

```loonie
fn half(x: flaot) -> float { return x / 2.0; }
```

```output
error[E204]: unknown type 'flaot'
 --> example.loonie:1:12
  |
1 | fn half(x: flaot) -> float { return x / 2.0; }
  |            ^~~~~
  = help: did you mean 'float'?
```

## E205: an unknown field

```loonie
struct Point { x: int, y: int }
print(Point(1, 2).z);
```

```output
error[E205]: struct 'Point' has no field 'z'
 --> example.loonie:2:19
  |
2 | print(Point(1, 2).z);
  |                   ^
```

## E206: a name that is not a value

Structs and builtin functions can be called, but not stored in a variable.

```loonie
let f = len;
```

```output
error[E206]: builtin 'len' can only be called
 --> example.loonie:1:9
  |
1 | let f = len;
  |         ^~~
```

## E301: the wrong type

```loonie
fn half(x: float) -> float { return x / 2.0; }
print(half(3));
```

```output
error[E301]: argument 1 of 'half' must be float, but this is int
 --> example.loonie:2:12
  |
2 | print(half(3));
  |            ^
  = help: use float(...) to convert an int
```

## E302: an operator that does not work on these types

There are no implicit conversions, and both sides must have the same type.

```loonie
print(1 + 2.5);
```

```output
error[E302]: operator '+' cannot combine int and float
 --> example.loonie:1:9
  |
1 | print(1 + 2.5);
  |         ^
  = help: there are no implicit conversions: use float(...) or int(...)
```

## E303: the wrong number of arguments

```loonie
fn add(a: int, b: int) -> int { return a + b; }
print(add(1));
```

```output
error[E303]: 'add' takes 2 arguments, but got 1
 --> example.loonie:2:7
  |
2 | print(add(1));
  |       ^~~
```

## E304: a call of something that is not a function

```loonie
let x = 5;
x(1);
```

```output
error[E304]: only functions can be called, and this is int
 --> example.loonie:2:1
  |
2 | x(1);
  | ^
```

## E305: an index into something that has no items

```loonie
let x = 5;
print(x[0]);
```

```output
error[E305]: cannot index into int
 --> example.loonie:2:7
  |
2 | print(x[0]);
  |       ^
```

## E306: a type that cannot be inferred

`[]` and `nil` have no type of their own. It has to come from the place where they are used.

```loonie
let items = [];
```

```output
error[E306]: cannot tell the element type of this empty array
 --> example.loonie:1:13
  |
1 | let items = [];
  |             ^
  = help: write the type, as in let items: [int] = [];
```

## E307: a call that gives no value

```loonie
fn greet() { print("hi"); }
let x = greet();
```

```output
error[E307]: this call does not return a value
 --> example.loonie:2:9
  |
2 | let x = greet();
  |         ^~~~~
```

## E308: nil where it does not fit

```loonie
let x: int = nil;
```

```output
error[E308]: only structs can be nil, but int is expected here
 --> example.loonie:1:14
  |
1 | let x: int = nil;
  |              ^~~
```

## E309: something that cannot change

Constants, functions, loop variables and the bytes of a string are fixed.

```loonie
for i in 0..3 { i += 1; }
```

```output
error[E309]: cannot assign to loop variable 'i'
 --> example.loonie:1:17
  |
1 | for i in 0..3 { i += 1; }
  |                 ^
  = help: copy it into a new variable, or use a while loop
```

## E310: a constant that is not known at compile time

```loonie
fn five() -> int { return 5; }
const LIMIT = five();
```

```output
error[E310]: the value of 'LIMIT' has to be known at compile time
 --> example.loonie:2:15
  |
2 | const LIMIT = five();
  |               ^~~~
  = help: it can use literals, other constants and operators; use let for the rest
```

## E311: types that never stop growing

Each set of type arguments gets a copy of the function or struct. Here every copy needs
another one, for a larger type.

```loonie
fn nest<T>(x: T, depth: int) {
  if depth > 0 { nest([x], depth - 1); }
}
nest(1, 3);
```

```output
error[E311]: the type arguments of 'nest' never stop growing
 --> example.loonie:2:18
  |
2 |   if depth > 0 { nest([x], depth - 1); }
  |                  ^~~~
  = help: a generic function or struct uses itself with a larger type each time
```

## E312: the wrong type arguments

```loonie
struct Pair<A, B> { first: A, second: B }
let both: Pair<int> = Pair(1, 2);
```

```output
error[E312]: 'Pair' takes 2 type arguments, but got 1
 --> example.loonie:2:11
  |
2 | let both: Pair<int> = Pair(1, 2);
  |           ^~~~
  = help: it is declared as Pair<A, B>
```

## E401: a path without a return

```loonie
fn sign(n: int) -> int {
  if n > 0 { return 1; }
}
```

```output
error[E401]: 'sign' can reach its end without returning int
 --> example.loonie:1:4
  |
1 | fn sign(n: int) -> int {
  |    ^~~~
```

## E402: a return that does not fit the function

```loonie
fn f() { return 1; }
```

```output
error[E402]: this function does not return a value
 --> example.loonie:1:17
  |
1 | fn f() { return 1; }
  |                 ^
  = help: add a return type, as in fn name() -> int
```

## E403: break or continue outside of a loop

A function inside a loop is not in that loop.

```loonie
for i in 0..3 {
  let stop = fn() { break; };
}
```

```output
error[E403]: 'break' outside of a loop
 --> example.loonie:2:21
  |
2 |   let stop = fn() { break; };
  |                     ^~~~~
```

## E501: too many variables in one function

A function has at most 255 registers. Split it into smaller ones.

## E502: a limit of the compiler

The program has more fields in a struct, constants or captured variables in a function, or
functions than an instruction can number.

## E503: code that is nested too deeply

Expressions, blocks and types can be nested 200 levels deep.

## E504: something that only the virtual machine can do

`--native` and `loonie build` do not know this part of the language yet. Run the program
without them.
