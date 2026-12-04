# Parameters passed by value

Run `python3 tests/n64_by_value_params/test_by_value_params.py` from the compiler
checkout. The test needs a built Odin compiler and Python, but no SDK or emulator.
`ODIN` selects the compiler under test.

An Odin-convention parameter keeps the value it had at the call, at every size
(odin-lang/Odin#8489). O64 passes a struct that fits its four argument registers,
up to 32 bytes, as a value. A wider one goes through a pointer, which is where the
rule matters:

- the caller passes its own variable when nothing can write it during the call,
  and a copy otherwise, such as when the callee writes a global the argument is;
- the callee's pointer is `noalias`;
- a large operand is read where it is evaluated, so `take_two(g_big, mutate())`
  passes `g_big` as it was before `mutate` ran. That holds for a 17- to 32-byte
  struct too, which the backend treats as large but O64 passes in registers, a
  case no other target has.

The test reads the fixture's LLVM IR at `-o:none` and `-o:speed`, so it runs with
stock LLVM too.

[rom](rom) checks the same rules at run time, with 24-byte, 64-byte and 8 KB
structs, and a recursion that passes the 8 KB global to itself. `n64_validate.py
quick` type-checks it; `full` builds it at `-o:none` and `-o:speed` and runs it on
ares-test with [rom.test.js](rom.test.js).
