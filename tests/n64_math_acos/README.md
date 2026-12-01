# `core:math` acos and asin on a big-endian target

`acos_f64` and `asin_f64` are fdlibm ports that classify the input by the high
32 bits of the `f64`. They split the bits by value (`bits >> 32` and
`u32(bits)`), not by indexing a transmuted `[2]u32`, whose element 1 is the high
word only on little-endian targets. On `-target:n64` the indexed form read the
low mantissa word, sent ordinary inputs down the `|x| >= 1` path, and computed
`0/(x-x)`, which raises the VR4300's invalid-operation exception.

The ROM calls `math.acos` and `math.asin` on inputs from every branch of the
routines (0, ±0.25, ±0.5, ±0.9, ±0.99, ±0.999999, ±1) through the `f64` and
`f32` overloads and compares each result with a reference value.

```sh
./odin check tests/n64_math_acos/rom -target:n64 -vet -warnings-as-errors
./odin build tests/n64_math_acos/rom -target:n64 -out:math_acos.z64
"$ARES_TEST" tests/n64_math_acos/rom.test.js math_acos.z64 --timeout 30
```

Building the ROM needs an [installed SDK](../../N64_BUILD.md); running it needs
the ares-64 `ares-test` runner.
