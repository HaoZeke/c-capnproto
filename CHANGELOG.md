# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).
Pre-1.0 minor releases may include breaking wire or API changes.

## [Unreleased]

### Added

- `CITATION.cff`, `codemeta.json` and the citation BibTeX entries record the concept DOI 10.5281/zenodo.25823088.
- `CITATION.cff` also carries that DOI in the top-level `doi` field, which GitHub's "Cite this repository" reads.
- `capn_init_flat` and `capn_init_flat_packed` read flat and flat-packed bytes, one segment with no segment table, into an owned segment.
- They read the input of `capnp convert flat:binary` and `flat-packed:binary`, and they drop 1 to 7 trailing bytes as that tool does.
- A truncated packed input and a segment larger than 64 MiB return -1.
- `fuzz/in/huge-segment-table.bin` claims one segment of 4294967295 words, and `fuzz/in/many-segments.bin` claims 65536 segments, both in 16 bytes.
- The 60 second smoke runs of `fuzz-mem`, `fuzz-fp` and `fuzz-reader` replay both, and the readers refuse them before any allocation for the segments, as C++ 1.6.1 does at framing.
- `write-mem-odd-test` writes 1-segment and 2-segment messages, packed and unpacked, with `capn_write_mem` at offsets 0 to 7 of a buffer, and checks every frame against the one at offset 0 and the 1-segment frames against `capnp convert` from C++ 1.6.1.
- The test sets `UBSAN_OPTIONS=halt_on_error=1`, so a misaligned store in the header writer fails it under UBSan.
- `ListAccess.SetvChangesOnlyTheRequestedElements` calls `capn_setv8`, `capn_setv16`, `capn_setv32` and `capn_setv64` on a list of that width and on a composite list, with guard words before, between and after, and checks that only the requested elements change.
- The composite values it reads back with `getv` match `capnp convert binary:text` from C++ 1.6.1.
- `ListAccess.BitVectorsChangeOnlyTheRequestedBits` does the same for `capn_setv1` and `capn_getv1` on a bit list of 40, with guard words around the list, guard bytes around the read buffer, and the negative, unaligned and past-end offsets that return -1.
- `Stream.StreamAndPackedReadersStopAt511Segments` checks that `capn_init_fp`, `capn_init_fd` and packed `capn_init_mem` read 511 segments and refuse 512 and 513, as C++ 1.6.1 `InputStreamMessageReader` and `PackedMessageReader` do.
- `capn_rpc_resolve_exception_type` rejects an exported promise with an `Exception.Type`, and types above 3 send 0.

### Changed

- `capn_dyn_from_json` keeps the raw bytes 0x01 to 0x1f in a string, as Cap'n Proto C++ 1.6.1 JsonCodec does.
- Before, such a byte failed with `control character in string`.
- `capn_dyn_from_json` stops reading at the first zero byte, as Cap'n Proto C++ 1.6.1 JsonCodec does.
- So bytes after a zero that follows a whole value are not read, and a value cut short by a zero fails.
- The `cpp14-oracle`, `cpp14-partial`, and `JsonAnn.BudgetOracle140` checks run against Cap'n Proto C++ 1.6.1 and skip under 1.4.0.
- 1 of 68 `cpp14-oracle` rows differs between the 2 versions.
- 1.6.1 refuses the 2-struct group cycle when it loads the schema, where 1.4.0 loaded it and its JSON codec threw.
- The `cpp14-oracle` check script and `cpp14-partial` check script link the oracle with an rpath to the pkg-config libdir.
- `scripts/install-capnp-140.sh` is now `scripts/install-capnp.sh`, which installs Cap'n Proto C++ 1.6.1 by default and still builds 1.4.0 when given that version.
- The parity page, the guides, the reference, the README, and the docs site name Cap'n Proto C++ 1.6.1 as the reference.
- The setp-extent words in the parity page and the reference are re-measured with 1.6.1 and match 1.4.0.
- The usage guide gives the 62-link text limit that `capn_dyn_from_text` applies.
- The parity table lists a same-segment far claim past the segment as an exception: C++ 1.6.1 writes past the segment or faults there, and `capn_setp` returns -1 and leaves the bytes.
- `tests/setp-extent-test.c` checks the boundary: a 2-word claim that ends at the end of a 4-word segment is cleared, and a 3-word claim is refused.
- A deep copy in `capn_setp` copies each pointer again, as C++ 1.6.1 does, instead of linking a repeated object to its first copy.
- A cyclic source now returns -1, where C++ 1.6.1 throws "Message is too deeply-nested or contains cycles".
- Before, a cyclic source returned 0 and linked the copy to itself.
- Two pointers to one object, two overlapping objects and two sets from one source each give 2 separate copies.
- Before, an overlapping pointer returned -1.
- A shared graph is read once per pointer and charged to the source traversal budget.
- A chain of 23 structs whose 2 pointers both name the next struct spends that budget and returns -1, as in C++ 1.6.1.
- A source in a standalone segment, whose `capn` is NULL, has no session budget, so each copy charges it against its own 64 MiB default and that chain returns -1 there too.
- A chain of composite lists whose elements have data and pointers now copies 63 levels and returns -1 at 64, as in C++ 1.6.1.
- Before, each such list used 2 copy stack entries, so the copy stopped after 32.
- A struct copied into a composite list element gets the source nesting limit, as a copy into a struct slot does.
- Before, a reader source started 1 level short and refused a chain of 64, and a builder source had no nesting check and copied a chain of 65.
- C++ 1.6.1 reads a builder with no nesting limit, so it copies a builder chain of 65; a builder source here keeps the 64-level default, which the parity page lists as an exception.
- A copy that returns -1 leaves the destination slot pointing at the levels copied before the refusal, as C++ 1.6.1 leaves them.
- A struct whose pointer is itself leaves 65 builder words, and a chain of 65 structs leaves its 64-level prefix.
- A copy no longer allocates copy-tree nodes, and `capn_reset_copy` has nothing left to free.
- A nonzero `dup_copy` now only makes a copy refuse a capability.
- The 4 tracking fields after `dup_copy` are unused and stay for layout.

### Fixed

- `capn_setp` copies an empty struct with no data section into a composite list element without passing a NULL source to `memcpy`.
- `capn_getv1` leaves the bits of the caller's last byte past the requested count as they were, as `capn_setv1` does in the list.
- Before, it copied the whole last byte and overwrote up to 7 bits of the caller's buffer.
- A NULL `data` with a nonzero count returns -1 from `capn_getv1`, as it does from `capn_setv1`.
- A relayed Return exception keeps its type instead of becoming 0, and types above 3 become 0 as in Cap'n Proto C++ 1.6.1.
- A relayed Return exception reason gains the prefix "remote exception: " once, as in Cap'n Proto C++ 1.6.1.
- A received Abort is answered with 1 Abort that carries its type and prefixed reason, as Cap'n Proto C++ 1.6.1 does.
- A second Abort gets no reply, so 2 vats never exchange more than 2 Aborts.
- `capnpc-c` built for a 32-bit target no longer crashes on a struct with a group field.
- `capnpc-c` built for a 32-bit target keeps the codec name, list count and union tag annotations.
- `scripts/smoke-m32.sh` links a 32-bit `capnpc-c` and checks its output against the checked-in and host-built files.
- `capn_dyn_from_text` refuses a token inside 64 brackets, as the Cap'n Proto C++ 1.6.1 lexer does.
- 64 brackets still parse when the innermost is empty, so a chain of 62 `(n = ...)` links around `(v = 1)` parses and a chain of 63 fails.
- JSON nesting is unchanged.
- `capn_dyn_get_bits` and `capn_dyn_set_bits` check a descriptor slot offset against the data section in 64 bits.
- A Bool at offset 0x80000000 used to write before the struct, and a UInt64 at 0x20000000 wrapped the int byte offset.
- Such a slot now reads the default and refuses a set with -1, the fields the Cap'n Proto C++ 1.6.1 `SchemaLoader` rejects.
- `capnpc-c` refuses a request whose slot or union discriminant offset ends past its section, with the bound computed in 64 bits.
- `capnpc-c` refuses a group field unless its type is a group scoped to the struct holding the field.
- Both exit with status 2, where `capnpc-c` used to emit wrapped offsets or crash; `capnpc-c++` 1.6.1 refuses the same requests.
- `capnpc-c` refuses a union with 1 member, a `discriminantCount` that differs from the number of union fields, and a repeated or out-of-range discriminant value.
- `capnpc-c` requires a group node's `scopeId` to name a struct node, and refuses 0.
- A group field whose type names a plain struct is refused with status 2, where `capnpc-c` used to run without end.
- `capnpc-c` grows a struct to the size of a larger group inside it, up the scope chain, as Cap'n Proto C++ 1.6.1 does.
- `capn_resolve_interface` rejects a capability reached through a far or double-far pointer, as C++ 1.6.1 `readCapabilityPointer` does.
- That capability becomes `CAPN_NULL` and sets `decode_err`, so a generated interface getter returns null for it.
- `capn_getp` still returns the capability and `capn_setp` still copies it as a capability pointer, as C++ 1.6.1 `copyPointer` does.
- `capn_get1` on a list of 1-byte to 8-byte elements reads bit `off` of the list body instead of bit 0 of element `off`, as C++ 1.6.1 reads `List(Bool)` from such a list.
- `capn_set1` on such a list writes that same bit; a composite list still uses bit 0 of each element.
- A union tag of 0xffff selects no union member in `capn_dyn_to_json`, as in Cap'n Proto C++ 1.6.1.
- Before, JSON repeated the first non-union field or wrote it as the union member.
- `capn_dyn_from_json` reads a JSON string for a Float32 or Float64 field as `parseAs<double>` in Cap'n Proto C++ 1.6.1 reads it.
- Before, only `NaN`, `Infinity`, `-Infinity`, `nan`, `inf` and `-inf` were accepted.
- `" 1.5"`, `"1e3"`, `"0x1p3"` and `"INF"` are numbers, and `"1.5 "` and `""` fail.
- JSON `null` for a float field is NaN instead of an error.
- Under a process locale whose radix is a comma, the JSON string `"0,75"` reads as 0.75, as in Cap'n Proto C++ 1.6.1.
- JSON numbers that are not quoted, text numbers and printed numbers use a `.` radix under any process locale.
- `capn_dyn_from_text` wraps an integer literal modulo 2^64 and then range-checks it, as Cap'n Proto C++ 1.6.1 does.
- Before, a literal of 2^64 or more failed; now `(i32 = 18446744073709551617)` stores 1.
- A negative literal whose wrapped magnitude is 0, such as `-0`, is 0 in an unsigned field.
- `capn_dyn_to_text_pretty` indents past column 80 instead of stopping at 79 spaces, so deep values match Cap'n Proto C++ 1.6.1 output.
- `capn_dyn_from_text` rejects an empty data literal such as `0x""` or `0x" "` and the uppercase prefix `0X"..."`, as Cap'n Proto C++ 1.6.1 does.
- White space between hex pairs in a data literal may be form feed, carriage return or vertical tab as well as space, tab and newline.
- `capn_dyn_from_json` stores empty data for `null`, a bool or a number in a `$Json.base64` or `$Json.hex` field instead of failing, as a Cap'n Proto C++ 1.6.1 release build does.
- `capn_dyn_from_json` rejects an object that gives 2 known discriminators for the same union, as Cap'n Proto C++ 1.6.1 does, where the last one used to win.
- `capn_dyn_from_json` reads a quoted integer with `strtoll` or `strtoull` as Cap'n Proto C++ 1.6.1 does, so leading white space and a `+` sign are accepted.
- `capn_dyn_to_text` and `capn_dyn_to_text_pretty` print a set AnyPointer field as `<opaque pointer>` without reading its target, as Cap'n Proto C++ 1.6.1 does.
- Before, a target outside the message left the field out and set `decode_err`.
- A bad AnyPointer field in a struct of a standalone segment, whose `capn` is NULL, prints as it does from a message reader.
- Before, the printers wrote `decode_err` through the NULL session and crashed.
- `capn_dyn_to_json` returns NULL and sets `decode_err` for a set AnyPointer, AnyStruct, AnyList, Capability or interface field, where Cap'n Proto C++ 1.6.1 JsonCodec fails.
- Before, the field was left out and the rest of the object was returned.
- An active union arm of those kinds also returns NULL.
- With `CAPN_DYN_PLAIN`, a null active arm is `null`, and a null first arm is left out.
- `capn_dyn_to_json` classifies a failed pointer read without writing the session's traversal limit or `lookup` callback.
- Other threads that read the same session see the limit and the callback as the caller set them.
- The traversal budget moves with relaxed atomics under GCC and Clang.
- The printers may run on several threads over one reader session that has no lookup callback.
- Unpacked `capn_init_mem` counts the bytes of the segment table in `size_t`, so a buffer that declares 2^30 or more segments reads the whole table.
- Before, that count wrapped in 32 bits and only 4 bytes of the table were read.
- The other segment sizes then came from memory that was never written.
- The frame readers of `interop/tail_client.c` and `interop/release_client.c` refuse segment sizes whose sum, or whose byte count, does not fit in `size_t`, as `interop/rpc_client.c` already did.
- Before, `tail_client` summed sizes in 32 bits, so 0x80000000 plus 0x80000001 words read as a 24-byte frame.
- `release_client` had the same wrap on a 32-bit host.
- `frame-read-rpc-test`, `frame-read-tail-test` and `frame-read-release-test` feed each client's reader such headers on a socketpair.
- `capn_size`, `capn_write_mem`, `capn_write_fp` and `capn_write_fd` count the segment table in `size_t`.
- A flat buffer of 4 GiB + 8 bytes can declare 2^30 segments.
- Before, the table size of such a session wrapped to 8 bytes in 32 bits.
- `capn_write_mem` then stored the pad word of that table 4 GiB past the buffer.
- On a 32-bit host a table that does not fit in `size_t` returns -1.
- `capn_write_fd` and `capn_write_fp` return -1 for a stream longer than `INT_MAX` bytes, the largest count their `int` result holds.
- Before, a 2 GiB segment returned -2147483640 after it was written.
- An unpacked stream of that size is now refused before any byte is written, and a packed one is written and returns -1.
- A builder allocation on a session of 2^32 - 1 segments fails instead of adding a segment.
- Before, that segment took id 2^32 - 1 and the segment count wrapped to 0.

## [0.5.1] - 2026-12-31

### Added

- `LICENSE` at the repository root carries the MIT text of `COPYING`.

### Changed

- `capn_setp` allocates its two copy stacks only when it copies or clears a non-null slot.
- At the default nesting limit of 64 those stacks are 2 malloc calls and 6336 bytes on LP64.
- A set that only stores a pointer allocates neither stack, as in a generated setter or `capn_set_text` into an empty slot.
- A set that skips those stacks, such as a store into an empty slot, no longer returns -1 when the stack allocation would fail.
- JSON and text encoding start each piece buffer at 16 bytes instead of 256.
- The document buffer still starts at 256 bytes.
- Spaced JSON and `capn_dyn_to_text_pretty` keep one piece buffer per list element.
- A spaced 100000-element List(Int32) peaks at 4,248,592 requested bytes instead of 28,248,592.
- Compact JSON and one-line text make the same allocator calls as before.

## [0.5.0] - 2026-12-30

### Added

- `$C.reflect` and `lib/capn-dyn.h`: a descriptor per struct, group and
  enum (`<Name>_dyn`), with field access by name, union selection and
  setters, `capn_dyn_to_text` (`capnp decode --short`),
  `capn_dyn_to_json` (`capnp convert binary:json`), and
  `capn_dyn_from_text` / `capn_dyn_from_json`, which build the canonical
  message `capnp encode` builds. Generic instantiations are resolved
  through their brands.
- `capn_rpc_free`, `capn_rpc_send_abort`, `capn_rpc_is_aborted` and
  `capn_rpc_set_result_size`.
- RPC capabilities in payloads: `capn_rpc_new_export_cap` and
  `capn_rpc_new_import_cap` build a capability pointer and the capTable,
  `capn_rpc_param_cap` and `capn_rpc_answer_cap` read one, and
  `capn_rpc_send_pipelined_call` calls a capability inside an answer that
  has not arrived.
- Deferred RPC replies: `dispatch` returns `CAPN_RPC_PENDING` and answers
  later with `capn_rpc_return` or `capn_rpc_return_exception`; a `Finish` in
  between cancels the call.
- `$C.rpcstubs`: per interface, the method parameter and result structs, a
  client call helper and result reader per method, and a server vtable with
  a `<Interface>_dispatch` for `capn-rpc.h`.
- `capn_rpc_fd_send`, `capn_rpc_fd_read_frame` and `capn_rpc_fd_pump`: a
  blocking descriptor transport for the vat on Unix-like systems.
- `scripts/regen-generated.sh`, which rewrites every checked-in
  `*.capnp.[ch]` or, with `--check`, fails on a stale one; CI runs it.
- Tests that read back the values baked into generated constants, that
  compare read/write round trips and far-pointer messages with `capnp`,
  and that check RPC frames over 8 KiB.

### Changed

- A packed primitive list reads and writes one element by index.
- The element width matches the accessor, and that list has zero pointer words.
- A far pointer or any other list uses the same path as before.
- Each later segment is at least twice the previous floor, unless the request is larger.
- Each malloc session keeps its own doubling step.
- A foreign segment does not continue that step.
- A JSON or text list is counted. Each element is parsed and written, and the node is freed before the next element.
- A list the span scan rejects is still one tree.
- JSON encoding stops at the nesting limit of 64.
- The closed prefix stays in the document and decode_err is 1.
- A pointer cycle returns no document.
- A three-struct flatten hop matches Cap'n Proto 1.4.0.
- That hop is root to A, then A to B, then B back to A.
- JsonAnn.BuilderFlattenCycleMatches140 omits the document.
- decode_err is 1 on that row.
- JsonAnn.JoinFrameAtTheLiveCountStaysADocument pins a nested flatten.
- Its base equals the live key count.
- That nested document stays.
- `$Json.flatten` joins the child's fields into the parent object.
- A self-typed flatten cycle is walked once.
- The joined keys stay in the document.
- An acyclic message encodes as before.
- `lib/capn.c` includes `lib/capn-dyn.c`.
- The ancestor check is a heap set in that file.
- The first struct stays one pointer on the encode state.
- A second struct allocates the set.
- The set grows by doubling.
- A reset frees the blocks the used slots live in.
- A kernel build that defines `__KERNEL__` leaves that include out.
- A vendored link that listed `lib/capn-dyn.c` drops that object.
- `CAPN_DYN_PLAIN` selects schema names.
- It combines with `CAPN_DYN_COMPACT`.
- A JSON session is single-thread.
- During a bounded follow the encoder lifts the traversal limit.
- It clears lookup, then restores both.
- A second thread can observe the lifted limit and the NULL lookup.
- That thread can restore them and leave the limit off.
- ThreadSanitizer reports a traversal_used read in json_take.
- The previous write is the rewind in json_hard.
- The same report names the traversal_limit lift.
- It also names the lookup clear and the decode_err write.
- Some completed runs also report the traversal_used write in json_hard.
- The shared library soname is 2 (meson `soversion: 2`, libtool
  `-version-info 2:0:0`, CMake `SOVERSION 2`). Public RPC structs grew,
  including `capn_rpc_queued` and `capn_rpc_conn`, so a binary built
  against soname 1 cannot use this library.
- `struct capn_rpc_pending_call` carries `caps` and `ncaps` until
  `capn_rpc_return`. `struct capn_rpc_conn` carries `cap_dest` and
  `cap_dest_n`, which name that table during dispatch.
  `capn_rpc_pending_results` reads the parked results struct. A generated
  stub can return `CAPN_RPC_PENDING` and finish with
  `<Interface>_return_<method>`.
- `capn_rpc_new_export_cap`, `capn_rpc_new_import_cap`,
  `capn_rpc_new_promise_cap` and `capn_rpc_new_answer_cap` append to
  `cap_dest` while a call is being filled or dispatched, otherwise to the
  parked call whose message owns the segment, otherwise to the connection
  list.
- `CAPN_RPC_MAX_ANSWERS`, `CAPN_RPC_MAX_EXPORTS` and
  `CAPN_RPC_MAX_QUESTIONS` are gone. Tables grow up to
  `CAPN_RPC_MAX_TABLE_CAPACITY` (1024). `CAPN_RPC_MAX_ANSWER_BYTES` is
  gone: RPC frames are sized from the message, and `capn_rpc_answer` /
  `capn_rpc_question` hold heap frames that `capn_rpc_free` releases.
  Every `capn_rpc_init` must be paired with `capn_rpc_free`.
- Stream readers refuse a message over 64 MiB, as C++ does, and a buffer
  whose segment table claims more than the buffer holds
  (`CAPN_MAX_MESSAGE_BYTES` overrides the limit at compile time).
- `capn_new_*` return a null pointer for a negative or oversized count.
- The names `which`, `errno`, `stdin`, `stdout`, `stderr`, `unix`, `linux`,
  `i386`, `noreturn`, `complex` and `imaginary` are renamed with a leading
  underscore when a schema field uses them.
- Clearing a chain of 10000 two-pointer structs takes 1.69 times as long as in 0.4.4.
  The clear records each struct on the current path in a table, and each doubling of that table reinserts the whole path.

### Fixed

- A struct list element at the nesting limit is omitted.
- The closed prefix stays in the document and decode_err is 1.
- A null self-flatten under another parent type records the joined keys.
- Those keys are real names.
- A repeated key returns no document and decode_err is 1.
- Distinct keys stay in the document.
- Two union arms that share a JSON name return no document.
- `capn_dyn_from_json` rejects that text.
- Two union arms whose JSON name is empty return no document.
- `capn_dyn_from_json` rejects `{"":9}`.
- Cap'n Proto 1.4.0 throws "inserted row already exists in table".
- Encoding drops a flatten cycle that reaches a type on the path.
- decode_err becomes 1.
- Detection stays inside the walk, and key names play no part.
- Distinct scalars on a two-type cycle follow this drop.
- P and A under root R drop the same way.
- The edge from R into P leaves the duplicate-key allowance unchanged.
- Cap'n Proto 1.4.0 throws "cyclic JSON flattening detected".
- A JSON object that needs a second name entry reports out of memory.
- That failure sets the error offset to -1.
- Two fields that share a name still report a duplicate JSON key.
- Field-name checks cover a struct with more than 64 names.
- Joined-key checks cover an object past 256 joined keys.
- Closing a joined object removes the keys that object inserted.
- A flatten walk records each struct once per encode.
- A JSON list past the segment with a typed element drops the document.
- Cap'n Proto 1.4.0 throws on that word.
- The throw leaves no document, so decode_err is 1.

- Overwriting a pointer zeroes the object that slot held. A null
  source stores null and does not allocate. Any other source is
  copied into new space. The zero stops at the segment. A null slot
  set from a standalone struct in this message adopts. A composite
  list element in this message is copied. A null slot set from
  another message copies the source. A pointer set to the object it
  already names becomes zero. A child shared with the replaced object
  is copied as zero, and the next set of that source is a separate
  copy. A list element set to itself is left as it is. Any other
  element zeroes its old pointer targets, then copies the source's
  pointers. A rejected composite keeps its old bytes.
- A nested struct, list, or far pointer in the replaced object is
  cleared before the parent body. The slot itself is cleared only
  after that walk succeeds.
- A cycle found before any store leaves the replaced object unchanged,
  and the overwrite fails.
- A cycle found after an earlier store fails the overwrite, and the
  bytes already stored stay zero.
- A struct pointer that runs past the end of its segment keeps that
  pointer's target unchanged. A non-null replacement is still stored.
  A null replacement fails and leaves the word.
- A capability reached by that walk is cleared.
- A composite of 65536 elements of 32768 pointers is left unchanged,
  and the overwrite fails.
- A segment longer than 536870911 words is left unchanged, and the
  overwrite fails.
- A composite tag that is not a struct is left unchanged, and the
  overwrite fails.
- A composite element that runs past the segment is left unchanged,
  and the overwrite fails.
- A pointer list or a composite whose body runs past the segment keeps
  that body unchanged. A non-null replacement of the root is still stored.
- A list element whose body starts past the segment still takes a
  non-null replacement.
- A primitive list whose rounded body does not fit clears the pointer
  and keeps the bytes already in the segment. The overwrite returns 0.
- A double-far whose landing word is not a far pointer, including a
  zero word, clears the 16-byte pad and the root. The other words stay.
- A List(UInt64) of 268435456 elements copies across messages. The
  byte count is 2147483648. data_size returns 0 for a size past signed
  int, as develop does, and the copy uses the element count.
  A product that does not fit is 0 there as well.
- Count 268435455 copies into a segment of 2147483648 bytes.
  Element 0 is hex 5a on 1.4.0, on develop, and on this tip.
- A far or a double far whose pad does not fit in a present segment
  returns 0. A two-pointer struct and a composite element clear that
  pointer word. A one-pointer struct leaves that far word, as develop
  does.
- `kind0-16`, `dfar-short`, `dfar-miss`, `dfar-a5`, and
  `dfar-2node-5` return 0 and clear the far word. 1.4.0 throws
  after clearing word 0 on `kind0-16` and `dfar-short`. The text
  says the far pointer was unexpected.
- A one-pointer struct whose far pad is past the end returns 0,
  clears the struct word, and leaves the far word. Develop does the
  same. 1.4.0 clears both words.
- A one-pointer struct whose only slot is a composite list whose
  tag overruns the list returns 0, clears the struct word, and
  leaves the slot and the tag. Develop does the same. 1.4.0 returns
  and clears the slot and the tag.
- A root composite list whose tag overruns the list returns 0 and
  clears the pointer word. The tag and the following words stay.
  Develop does the same. 1.4.0 returns and clears the tag and the
  next two words.
- A two-pointer struct, a root far, and a composite element with
  that pad return 0. Develop clears the same words. 1.4.0 returns
  and clears those words.
- A far whose segment id is not in the message returns -1 and keeps
  the image. `off-1-7` and the offm rows report signal 11 and change
  no word. `rnd-10` returns -1 and keeps the image. 1.4.0 throws on
  `rnd-10` and leaves the image until the builder destructor.
- `nullfar` returns 0. Words 0 and 5 become 0. Words 1, 2, 3, and 6
  stay. 1.4.0 returns on `nullfar` and also zeroes words 1, 2, and 3.
  Develop returns 0 and keeps those three words.
- `kind0`, `kind1`, and `kind3` return 0. Words 0, 1, and 2 become 0.
  Word 4 stays. 1.4.0 returns and also zeroes word 4. Develop returns
  0 and keeps word 4. `kind2` clears word 4, because that landing is
  a far pointer.
- `dfar-list`, `dfar24`, `dfar24a5`, and `dfar32` return 0. Those
  rows clear the root and the pad. `dfar32` keeps its last word.
- `share-cover` returns 0. The first `addr-wrap` case returns 0 and
  clears its pointer. The wrapped far length returns -1 and keeps its
  bytes.
- A primitive list whose body does not fit clears the pointer and
  keeps the other words. 1.4.0 returns and also zeroes that body.
- `nest-kind0` and `list-kind0` return 0 and clear words 0, 1, 2,
  and 8. 1.4.0 throws and zeroes words 0 and 8.
- `part43` returns -1 after word 3 is zero. 1.4.0 throws and also
  zeroes word 0. Develop returns 0 and clears words 0 through 3.
- A pointer whose target starts before the segment is left unchanged,
  and the overwrite fails.
- A double-far pointer into a segment of length 0, whose tag is a
  zero-size struct, clears the landing pad and the root word.
- A double-far pointer into a segment of length 0, whose tag is one
  data word, is left unchanged, and the overwrite fails.
- A double-far pointer whose offset is past the length of a
  one-word segment, with a zero-size struct tag, clears the pad and
  the root word. The bytes in that segment stay, and so does every
  word past that length.
- The same pointer with a zero-count list tag clears the pad and the
  root word. Those landing bytes stay.
- The same pointer with a one-data-word struct tag clears the pad
  and the root word. The object word past that segment stays.
- The same pointer with a list tag of one byte clears the pad and
  the root word. The object word past that segment stays.
- The same pointer with a composite list tag clears the pad and the
  root word. The element word past that segment is a struct tag of
  one data word, and that word stays.
- An offset equal to the length of a one-word segment, with a
  one-data-word struct tag, clears the pad and the root. The first
  word past that segment stays.
- That same offset with a zero-size struct tag clears the pad and
  the root. The bytes past that length stay.
- That same offset with a byte list of count 1 clears the pad and
  the root. The first word past that segment stays.
- That same offset with a composite list of one word clears the pad
  and the root. Its element word is a struct tag of one data word,
  and that word stays.
- A segment of length 0 whose pointer is not null, with an offset
  of 0 and a one-data-word struct tag, clears the pad and the root.
  Word 0 of that buffer stays.
- That length of 0, with a non-null pointer, an offset of one word,
  and the same struct tag, clears the pad and the root. Word 1 of
  that buffer stays.
- A 1.4.0 clear writes 0 past the segment on dfar-past-pos,
  dfar-past-byte1, dfar-past-comp, dfar-eq-pos, dfar-eq-byte,
  dfar-eq-comp, dfar-zlen-0, and dfar-zlen-1. This clear keeps
  that word, as develop does.
- The soname test reads a Mach-O install name with `otool -D`, and RPC
  listeners are detected with `netstat` when `/proc/net/tcp` is absent.
- The soname test checks the install name of every architecture in a fat
  Mach-O library and fails when any of them names another library.
- RPC promise and release servers bind loopback through
  `posix_loopback_addr()`, so macOS with `_POSIX_C_SOURCE=200809L`
  compiles them.
- An unknown JSON union discriminator is ignored. The union stays at
  its default.
- A JSON union tag follows key order and clears a value written earlier
  for that member.
- A JSON enumerant with `$Json.name` accepts that name only. The schema
  name is an error. Enumerants without the annotation keep the schema name.
- `$Json.hex` decodes the strings Cap'n Proto 1.4.0 `kj::decodeHex` decodes. Odd length `0` is empty and `zz` is a zero byte.
- `$Json.base64` decodes the strings Cap'n Proto 1.4.0 `kj::decodeBase64` decodes. `YWI`, `AA==AAAA`, and `AA=A` keep those bytes.
- A text float with a leading zero accepts a signed exponent, so `0.1e-5`,
  `0e-1` and `0.5e+2` parse.
- Text input rejects a leading plus, the names `NaN` and `Infinity`, an
  upper-case `0X` prefix, a leading zero outside octal digits, a numeric or
  quoted enumerant, and a number list used as Data.
- A text integer with a leading `0` is octal, so `010` is 8. `0` and `00`
  stay 0.
- A bare text value in a struct field fills that struct's first field, so
  a list of numbers can build a list of structs.
- A binary literal is rejected for Text, both as a named field and as a
  bare first field.
- A bare value fills a struct's first field only when it matches that
  field, so a quoted string or a binary literal is rejected for an integer.
- A named integer or float in text input rejects a quoted string and a
  binary literal, as does a list element of those types. JSON integer
  strings stay exact.
- JSON `null` is rejected for a struct field. `-010` stays rejected, and
  nested pretty JSON matches Cap'n Proto 1.4.0 byte for byte.
- A JSON value for a flattened union is ignored when that union has no
  tag yet. The discriminant stays at its default, and a flattened struct
  pointer is allocated empty.
- Unquoted JSON `9223372036854775807` and `18446744073709551615` are
  rejected before a 64-bit conversion. `9223372036854774784` and
  `18446744073709549568` still decode exactly.
- JSON numbers decode as doubles, matching Cap'n Proto 1.4.0: `9007199254740993`
  becomes `9007199254740992`, and `18446744073709551615` is out of range.
  Quoted 64-bit integers stay exact.
- JSON `null` is rejected for text, data, and list fields. Void `null` is
  still accepted.
- An unannotated Data field rejects a JSON string. Number arrays,
  `$Json.base64`, and `$Json.hex` are unchanged.
- Unknown JSON field names are ignored.
- A JSON number with a leading zero, such as `010`, is rejected. `0`,
  `0.5`, and `-0` stay valid.
- A JSON `\u` surrogate is stored as its own three-byte sequence, so
  `\uD83D\uDE00` is `ed a0 bd ed b8 80`.
- `capn_dyn_to_json` without `CAPN_DYN_COMPACT` pretty-prints with the
  spacing of `capnp convert binary:json`. Compact JSON is unchanged.
- A flattened union `$Json.discriminator` value with no tag leaves the
  union unset. A tag together with the value still selects that member.
- Reading `List(T)` through a brand uses the bound element size, so a
  data-only struct list is read back in text and JSON.
- Reading a struct list as `List(Text)` or `List(Data)` returns the
  first pointer of each element.
- A far pointer to a composite list is resolved before `List(Text)` and
  `List(Data)` read the first pointer of each element.
- `$C.fieldgetset` emits `<Struct>_has_<field>` for a pointer member of
  an unnamed union. The accessor is true when the discriminant selects
  that field and the pointer is non-null.
- A `List(T)` field of a generic instantiation uses the list type of the
  bound type, so `List(T)` bound to a struct is a struct list.
- Each generic instantiation types its own groups. A brand no longer
  retypes the unbound struct's group fields, and a union in a group gets
  enum names from the instantiation.
- A Windows DLL exports the `rpc.capnp` and `rpc-threeparty.capnp`
  accessors. Their generated code carries `CAPN_SCHEMA_EXPORT`, which is
  empty outside the library.
- `$C.rpcstubs` handlers receive the results pointer. `CAPN_RPC_PENDING`
  is `-2` and preserves results written through it; a plain return of
  `1` is an exception.
- Calls queued on one promise are replayed in arrival order. A resolve
  of another promise can free a lower queue slot, and a later call must
  not be delivered before an earlier one on the same promise.
- A `senderLoopback` Disembargo is echoed only after its target settles
  to a capability the sender hosts. An ordinary local export aborts the
  connection.
- A Text field read from a null pointer wrote back as an empty string,
  turning a schema default or a null into explicit data; it now writes a
  null again.
- `capn_setp` with a same-session far pointer stored the pointer word in
  the struct's first data word instead of the named slot. A far pointer
  that does land in the right slot now deep-copies the object it names;
  copying the word aliases the landing pad. A far pointer that does not
  resolve is stored as null.
- Reusing a question id that is still live aborts the connection. The
  reason is the Call text from C++ 1.4.0: `expected !answer.active;
  questionId is already in use`. That covers an answer still waiting for
  Finish, a call that has not returned, a queued frame, and an unfinished
  Join. A Bootstrap appends `; answerId = N`, which is the extra
  argument on that check.
- `capn_getv`/`capn_setv` for 16, 32 and 64 bit lists treated the element
  offset as bytes; `getv1`/`setv1` mixed bits and bytes; negative offsets
  and counts are rejected, as are negative indices to `capn_get*`,
  `capn_set*`, `capn_getp` and `capn_setp`.
- RPC: frames over 8 KiB were dropped; `Unimplemented` and `Abort` were
  answered with an `Unimplemented` of their own and the echo wrapped the
  message in a second one; a `Release` count of 0xffffffff overflowed.
- `capn_rpc_export` reused an export whenever the server pointer matched,
  so one object served by two dispatchers collapsed into the first.
- `capnpc-c`: a header for a `-> stream` method included the nonexistent
  `capnp/stream.capnp.h`; two schemas in one request read freed memory;
  an all-Void union produced an empty C union; generated constants warned
  under `-Wextra`.
- The checked-in generated sources matched an older plugin (no `has_`
  accessors); they are regenerated.
- An installed `capnpc-c` could not find `libcapnp_c.so`; the meson
  `.pc` file lacked `codegen`; `make dist` failed and the tarball lacked
  files; `.travis.yml` was dead and is removed.
- Overwriting a pointer walks the old object with frames on the heap.
  A chain of 100000 two-pointer structs no longer overflows the C stack.

## [0.4.4] - 2026-12-16

### Fixed

- A present empty `$Json` name, discriminator name or valueName is
  the empty JSON key. The code generator records whether a struct,
  group or enum has repeated JSON keys, and encode and decode reject
  it. A struct's keys are its own names and its discriminator. A
  flattened struct or group adds its keys with the flatten prefix.
  Two of those keys may match only when both come from flattened
  members of one union. A group outside a union, a flattened struct
  or group, or an enum field with repeated keys also marks the
  struct that holds it. Through a flatten cycle that mark reaches
  every node in the cycle and every node that reaches it, in any
  declaration order. A node in or reaching a flatten cycle adds none of its keys
  to its parent, so keys that repeat only across the cycle are
  accepted as before. A flatten cycle with null pointers still
  encodes and decodes. A struct or enum with repeated keys keeps an
  empty name unset, as before, so a flattened generic parameter
  bound to it encodes and decodes as it did. A generated enum with
  repeated JSON names stores a negative `n`, and the enumerant count
  is its magnitude. A hand-built `n` of `INT_MIN` is malformed, and
  encode and decode fail. A failed schema read exits before a
  descriptor is written. An annotation value that sits in the next
  segment of the request is read in full. Regenerate sources to detect repeated JSON
  keys. An older generated file has unique names.

### Added

- The user guide and the API reference document the public library.
  `scripts/check-api-docs.py` checks pinned sentences in
  `docs/orgmode/reference.org` and `docs/orgmode/parity.org`. Guide
  programs live under `examples/doc/`. `tests/setp-extent-test.c` pins
  the quoted wire words. Meson test `cpp14-oracle` runs
  `tests/cpp14-oracle-check.sh`. That script compares
  `tests/cpp14-oracle.out` when Cap'n Proto 1.4.0 is installed.
  Another capnp version exits 77.

## [0.4.3] - 2026-12-09

### Fixed

- Renamed static `putw` helper in `tests/zero-overwrite-test.c` to `put_word` to avoid macOS `<stdio.h>` collision.
- Added `libcapnp-dev` to release workflow and updated pinned GitHub Actions SHAs.

## [0.4.2] - 2026-11-21

### Added

- A `v*` tag publishes a `meson dist` tarball after the test jobs. The
  tarball job runs `make check` on the extracted tree.
- `scripts/backfill-releases.sh` opens GitHub Releases for `v0.4.0` and
  `v0.4.1` from their changelog sections. It does not create tags.
- A pull request that changes the library must add a `CHANGELOG.md`
  bullet. A docs-only or CI-only diff is skipped.
- Sanitizer jobs run ASan and UBSan with gcc and clang.
- A prerelease tag uploads `c-capnproto-<version>.tar.xz`, and the
  archive root uses that same name. `<version>` is the tag without `v`.

### Fixed

- `capnpc-c` accepts an empty string append without passing a null pointer to
  `memcpy`, including under UBSan.
- Generator-only helper parameters are limited to values that affect emitted
  code, keeping production builds clean under `warning_level=3` and `werror`.
- The installed-package smoke build disables the producer's optional test
  dependencies, so downstream CMake consumers do not inherit GTest setup.
- Meson installs `c-capnproto.pc` from `c-capnproto.pc.in`. `codegen` is
  `${bindir}/capnpc-c` and `bindir` is set. The description is
  `Cap'n Proto C bindings`. The `URL` field is removed.
- Encoding a null pointer no longer applies an offset to a null data address.
- Packed framing copies the segment header with `memcpy`. The two-byte
  offset is not a misaligned `uint32_t` store.
- The Meson shared library SONAME is `libcapnp_c.so.0`. Builds before
  0.4.2 used an unversioned `libcapnp_c.so`, so those consumers should relink.
- With `enable_tests` set to `auto`, unit tests are skipped when `gtest`
  is absent. `-Denable_tests=enabled` fails setup if `gtest` cannot be built.
- `-Denable_tests=true` and `-Denable_tests=false` still select the
  feature values. Meson warns that those booleans are deprecated.

## [0.4.1] - 2026-08-15

### Changed

- The C++ compiler is requested where the gtest suites and the live
  capnp-C++ interop peer are built, not in `project()`. Building the C
  runtime and `capnpc-c` no longer needs a C++ toolchain at all, which
  is what a consumer of a C library expects. Found while packaging for
  conda-forge, where the build environment has only what the recipe asks
  for and meson stopped with `Unknown compiler(s): c++`.

## [0.4.0] - 2026-08-15

RPC levels 1 through 4, with level 3 over a network layer this family
defines. The vat builds under every build system, not meson alone.

### Added

- RPC level 3, both halves. `Provide` holds a capability under the
  recipient's nonce and `Accept` claims it; an `Accept` with `embargo`
  waits for `Disembargo` with `context.provide`. A `thirdPartyHosted`
  CapDescriptor records an introduction, handed over by
  `capn_rpc_pending_introductions` and finished by
  `capn_rpc_introduction_done`, which releases the vine.
  `capn_rpc_send_provide`, `capn_rpc_send_accept` and
  `capn_rpc_send_disembargo_provide` are the introducer's side.
- `compiler/rpc-threeparty.capnp`, the network layer that names a third
  vat, shared verbatim with capnp-fortran, capnp-janet and capnp-ts.
  `rpc.capnp` leaves those ids to the network, and `rpc-twoparty.capnp`
  declares them empty because a two-party connection has no third to
  name. A vat speaks one layer or the other, not both.
- `capn_rpc_set_vat`: level 3 arrangements belong to a vat rather than a
  connection, since a handoff is made on one and claimed on another.
- `capn_rpc_answer_cap_id`, without which a capability returned in an
  answer could not be called.
- Level 3 goldens the reference `capnp` CLI encodes
  (`tests/fixtures/rpc-{provide,accept,introduce}.bin`), regenerated and
  verified by `scripts/gen-rpc-frames.sh`.
- Sphinx docs from `docs/orgmode/` via ox-rst (`emacs --batch -l docs/export.el`).
  Generated RST is not tracked.

### Fixed

- `libcapnp_c` builds the RPC vat under CMake and autotools too, not
  meson alone, and installs `capn-rpc.h`. The vat tests no longer sit
  behind the `capnp` CLI, which had made the whole RPC suite vanish on a
  runner without the compiler.

## [0.3.0] - 2026-08-10

Wire encode is byte-equivalent with official `capnp` 1.0.2 when objects
are allocated in schema order. Canonical form and packed of the same
unpacked bytes match `capnp convert`.

### Added

- `capn_canonicalize`: single-segment preorder rewrite
  (`encoding.html`). Empty struct is B=-1. Trailing zero data and null
  pointer words are truncated.
- `capn_init_fd` with a read callback (unpacked and packed).
- `capn_set_data` so empty `List(UInt8)` and a null Data pointer stay
  distinct.
- Generated `Foo_has_bar` for pointer fields.
- `capn_new_struct_list`: `List(Struct)` is always C=7 plus a tag,
  including empty lists and 0-pointer / 1-word structs.
- `capn_ok` / `decode_err` so a failed decode is not a wire null.
- Live `capnp` CLI gtests: schema-order encode, canonicalize, and packed
  `memcmp` AddressBook, TestAllTypes, empty struct, one primitive, Text,
  Data, a 32-bit int list, a void list, a bool list, an empty struct list.

### Fixed

- Zero-size struct encodes as offset -1 (`0xFFFFFFFC`), not null.
- C=6 pointer lists upgrade to 0-data / 1-pointer structs on `getp`
  when the schema says `List(Struct)`.
- Packed `0xFF` extra-word count is 0..255 (one byte). Truncated packed
  input is an error.
- Packed `0xFF` extra words follow the C++ rule: keep a following word
  when it has fewer than two zero bytes. One trailing null stays in the
  uncompressed span.
- Packed `capn_write_fp` / `capn_write_fd` stream past a 4 KiB stack
  buffer.
- `capn_validate` keys composite lists by type so `List(T)` and `T[0]`
  are distinct.
- `TestUnion.union1` same-type cases keep per-field offsets.
- `struct_ptr` on a pointer-list of structs uses `read_ptr` (words, not
  bytes; `STRUCT_PTR == 0` is a real struct).
- codecgen encodes NULL Text as a wire null.

### Changed

- Schema-order C encode of AddressBook and TestAllTypes matches
  `capnp encode` byte for byte. A different allocation order is still
  valid wire.

## [0.2.0] - 2026-08-10

First feature release on the HaoZeke fork after the v0.1.0 baseline.

### Added

- `capn_validate` pointer-graph walk (nesting limit 64). Not C++
  `MessageReader` throw parity.
- Decode landing-pad checks and a 64 MiB traversal budget.
- `capn_write_fp` for packed and unpacked stdio. Packed `capn_init_fp`
  reads the first chunk before inflate.
- `capn_new_interface` capability pointers (A=3, B=0, C=index).
- `List(Bool)` `getp` / `setp` / `get1` / `set1`.
- `$C.codecgen`, `$C.extraheader`, `$C.extendedattribute`.
- Ubuntu, macOS, Windows CI plus ASan+UBSan. Ubuntu smokes
  `fuzz-mem` / `fuzz-fp`.
- capnp-fortran AddressBook golden decode.

### Fixed

- Write overflow returns -1. Unset pointers encode as wire null.
- `List(Text)` / `List(Data)` codecgen through `capn_ptr_list.p`.
- Nested fieldgetset get-after-set. Empty Data defaults.

## [0.1.0] - 2026-07-01

HaoZeke fork baseline of the unmaintained
opensourcerouting/c-capnproto tree.

[Unreleased]: https://github.com/HaoZeke/c-capnproto/compare/v0.5.1...main
[0.5.1]: https://github.com/HaoZeke/c-capnproto/compare/v0.5.0...v0.5.1
[0.5.0]: https://github.com/HaoZeke/c-capnproto/compare/v0.4.4...v0.5.0
[0.4.4]: https://github.com/HaoZeke/c-capnproto/compare/v0.4.3...v0.4.4
[0.4.3]: https://github.com/HaoZeke/c-capnproto/compare/v0.4.2...v0.4.3
[0.4.2]: https://github.com/HaoZeke/c-capnproto/compare/v0.4.1...v0.4.2
[0.4.1]: https://github.com/HaoZeke/c-capnproto/compare/v0.4.0...v0.4.1
[0.4.0]: https://github.com/HaoZeke/c-capnproto/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/HaoZeke/c-capnproto/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/HaoZeke/c-capnproto/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/HaoZeke/c-capnproto/releases/tag/v0.1.0
