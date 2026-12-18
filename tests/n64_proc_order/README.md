# Procedure order

Run `python3 tests/n64_proc_order/test_proc_order.py` from the compiler checkout.
The test needs a built Odin compiler and Python, but no SDK or emulator. `ODIN`
selects the compiler under test.

The backend emits global procedures in a sorted order, and with `-function-sections`
that order is the order the ROM link places them in. The order is by file path, then
by position in the file. Ordering by byte offset first, across files, interleaved the
files, so an edit that lengthened text in one file, such as `@(export)` becoming
`@(export=FLAG)` or procedures moving into a `when` block, moved its procedures among
every other file's and changed the ROM although no code changed. The fixture's two
files each export two procedures, and the test checks that:

- they are emitted grouped by file, in source order;
- lengthening `a.odin`'s export attributes keeps that order;
- wrapping `a.odin`'s procedures in a `when` block keeps that order.
