# Security

## Trust model

Generated accessors do not validate untrusted input. `read_Person` and the other `read_*` / `get_*` functions from `capnpc-c` call `capn_resolve_struct`, `capn_getp`, and the typed readers. They do not call `capn_validate`, and they do not check `capn_ok`. You call `capn_validate` after the bytes are in a session and before those accessors.

```c
if (capn_init_mem(&c, bytes, len, 0) != 0)
    return -1;
if (capn_validate(&c) != 0) {
    capn_free(&c);
    return -1;
}
```

`capn_init_mem` copies the frame and does not walk the pointer graph. `capn_validate` walks from the root. It returns 0 when every landing is in its segment, nesting stays within the limit, the traversal budget is not exceeded, and the graph has no cycle. It returns -1 otherwise. Nesting limit 0 selects 64 (`CAPN_NESTING_DEFAULT`). Traversal limit 0 selects 64 MiB (`CAPN_TRAVERSAL_DEFAULT`). The walk restores `traversal_used`.

A return of -1 can leave `capn_ok` at 1. `FarIntoAnEmptySegmentIsRejected` in `tests/wire-parity-test.cpp` is that case: `capn_validate` returns -1 and `capn_ok` stays 1. The next `capn_getp` sets `capn_ok` to 0. You check the return value of `capn_validate`.

Each `capn_getp` / `capn_resolve` hop also decrements the nesting that remains, so a cycle cannot loop forever. A failed hop still returns `CAPN_NULL`, the same value as a missing or wire-null field. `capn_ok(c)` is 0 once `read_ptr` hits an out-of-segment landing, the budget, the nesting limit, or a broken (non-null) pointer. A legitimate null pointer word leaves `capn_ok` at 1. `capn_clear_err` resets that sticky flag.

This is not C++ `MessageReader` throw-parity. There is no exception and no fail-closed generated getter. `capn_validate` stays opt-in. `tests/bounds-test.cpp` covers the walk. That suite is not a fuzz-proven match to libkj's exception model.

Do not pass untrusted bytes to `read_*` or `get_*` until `capn_validate` has returned 0.

## Reporting

Report security issues privately to the HaoZeke maintainer (GitHub security
advisories on [HaoZeke/c-capnproto](https://github.com/HaoZeke/c-capnproto)
preferred). Do not open public issues for exploitable decode bugs.

## Lineage

Fork of `opensourcerouting/c-capnproto` (MIT). Bounds-checking and release
hygiene are explicit goals of this fork.
