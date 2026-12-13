# -no-rtti on N64

Run `python3 tests/n64_no_rtti/test_no_rtti.py` from the compiler checkout.
The test needs a built Odin compiler and Python, but no SDK or emulator.

`-target:n64` accepts `-no-rtti`, which drops the type-info table. On n64 an
`any` stays allowed, because it holds only a pointer and a typeid, and a typeid
is a constant hash that needs no table. `type_info_of` and `typeid_of` stay
refused.

`fixture` builds at `-o:none` with `-no-rtti`. It boxes values into `..any`,
switches on their typeids, passes `#c_vararg ..any`, ranges over an enum and a
`bit_set` of that enum, makes an `#soa` slice and imports `core:mem` and
`core:strconv/decimal`. The assembly must have no type-info table, and the enum
range must read a constant array holding the enum's values, one per enum and module.

`type_info_of` must still fail to build on n64, and `fixture` must still fail on
another freestanding target, where `any` stays refused.

`ODIN` selects the compiler under test.
