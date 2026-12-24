# The Loonie language

Loonie is statically typed: every mistake about types is found before the program starts.
Types are inferred inside functions and written out in signatures. Ints, floats and bools
are copied. Strings never change. Arrays and structs are references.

1. [Basics](basics.md): values, variables, operators, strings, printing
2. [Control flow](control-flow.md): `if`, `while`, `for`, `break` and `continue`
3. [Functions](functions.md): declarations, functions as values, closures
4. [Arrays and structs](data.md)
5. [Generics](generics.md): functions and structs for more than one type
6. [Enums and match](enums.md): variants, patterns, `Option`, `Result` and `?`
7. [Methods and interfaces](methods.md): `impl`, bounds such as `<T: Ordered>`, operators
8. [Modules](modules.md): `import`, programs in more than one file
9. [The standard library](library.md): strings, arrays, `Map`, `Set`, files, random numbers
10. [Compile errors](errors.md): what every error means

Every example in this guide is a test. `tests/guide.py` runs it, with and without
optimizations and under GC stress, and compares the output.
