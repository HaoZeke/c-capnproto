capnpc-c (HaoZeke fork)
=======================

[![CI](https://github.com/HaoZeke/c-capnproto/actions/workflows/ci.yml/badge.svg)](https://github.com/HaoZeke/c-capnproto/actions/workflows/ci.yml)

Pure **C** runtime + `capnpc-c` plugin for [Cap'n Proto](https://capnproto.org/).
Docs: <https://c-capnproto.rgoswami.me/> (org-mode source in `docs/orgmode/`).
The guide programs live under `examples/` and run as Meson tests named `doc-*`.
The public function list is `docs/orgmode/reference.org`. Cap'n Proto 1.4.0
coverage is `docs/orgmode/parity.org`. Contributor notes are `CONTRIBUTING.md`.

This repository is **[HaoZeke/c-capnproto](https://github.com/HaoZeke/c-capnproto)**,
a maintained fork of `opensourcerouting/c-capnproto` (itself from
`jmckaskill/c-capnproto`). Upstream declared itself unmaintained (no releases,
unreviewed PRs; last real work ~2023). Public forks surveyed 2026-07: no
active maintainer with a credible commit series. This fork exists as the
canonical pure-C Cap'n home next to
[HaoZeke/capnp-fortran](https://github.com/HaoZeke/capnp-fortran),
[HaoZeke/capnp-janet](https://github.com/HaoZeke/capnp-janet) and
[HaoZeke/capnp-ts](https://github.com/HaoZeke/capnp-ts). All four share
`rpc-threeparty.capnp`, the level 3 network layer.

**Upstream lineage:** `jmckaskill` → `opensourcerouting` → **this fork**.

> ## Security warning

> Each pointer hop rejects an out-of-segment landing and counts against a
> 64MiB traversal budget (nesting limit 64). A failed hop returns
> `CAPN_NULL`, the same value as a missing field. `capn_ok` is 0 after
> that hop. Generated accessors such as `read_Person` do not call
> `capn_validate` and do not check `capn_ok`. You call `capn_validate`
> after `capn_init_mem` and before those accessors. It returns -1 when
> the graph is out of bounds, over the nesting limit, over the budget,
> or cyclic. This is not C++ `MessageReader` throw-parity. See
> [SECURITY.md](SECURITY.md).

## Building (Meson, recommended)

```sh
git clone --recurse-submodules https://github.com/HaoZeke/c-capnproto.git
cd c-capnproto
meson setup build
meson compile -C build
# plugin: build/capnpc-c
# runtime: build/libcapnp_c.so (default) or build/libcapnp_c.a
meson install -C build   # optional: put capnpc-c on PATH
```

`enable_tests` defaults to `auto`. Setup skips the gtest suite when `gtest` is absent, and still builds the guide programs (`doc-quickstart` and the other `doc-*` tests). `-Denable_tests=enabled` fails if `gtest` cannot be built. `-Denable_tests=disabled` builds the library and `capnpc-c` only.

## One example

[`examples/quickstart/main.c`](examples/quickstart/main.c) writes one `Person` and reads it back. `read_Person` does not validate the bytes. The program calls `capn_validate` first:

```c
if (capn_init_mem(&rc, buf, (size_t)sz, 0) != 0)
    return fail("read");
if (capn_validate(&rc) != 0) {
    capn_free(&rc);
    return fail("validate");
}
rp.p = capn_getp(capn_root(&rc), 0, 1);
read_Person(&out, rp);
```

```sh
meson compile -C build
./build/doc-quickstart
```

The program prints `id=17 name=Firstname Lastname phones=2 school=of life`.

## Building (CMake, optional)

Meson is the recommended build. CMake is an install-path alternative
(MSVC / IDE / packagers) and is not the default. It does not use the
DKML `dk` wrapper and does not fetch or delete the `gtest/` submodule.

```sh
cmake -S . -B build-cmake
cmake --build build-cmake
cmake --install build-cmake   # optional: libcapnp_c, capnpc-c, header, c.capnp, pc
ctest --test-dir build-cmake
```

`capn-test` runs when GTest is found.
`ctest` also runs `rpc-schema-export-test`.
It also runs `capn-public-exports` and `capn-public-exports-comment`.
The default CMake library is static.
`capn-public-exports` skips on that archive and checks a shared library.
`make check` runs that same set.
Meson runs the RPC programs and the codec programs.
It also runs the `capnp` CLI interop programs.

## Building (autotools)

```sh
git clone --recurse-submodules https://github.com/HaoZeke/c-capnproto.git
cd c-capnproto
autoreconf -f -i -s
./configure
make
make check
```

## Install and consume

Install into a prefix, then build a program against that prefix. Each
build installs `capnpc-c`, the public headers, `libcapnp_c`, and
`c-capnproto.pc`. The library file, the schema path, and the CMake
package files differ (see [Install layout](#install-layout)).

### System install

Meson:

```sh
meson setup build --prefix=/usr/local
meson compile -C build
meson install -C build
```

CMake:

```sh
cmake -S . -B build-cmake -DCMAKE_INSTALL_PREFIX=/usr/local
cmake --build build-cmake
cmake --install build-cmake
```

A program in another CMake project then uses the installed package:

```cmake
find_package(c_capnproto REQUIRED)
target_link_libraries(app PRIVATE c_capnproto::capnp_c)
```

Pass `-DCMAKE_PREFIX_PATH=/usr/local` when that prefix is not on the
default search path. `find_package` needs the CMake package files, which
the CMake install provides. A Meson or autotools prefix does not.

Autotools, after `./configure --prefix=/usr/local` and `make`:

```sh
make install
```

### pkg-config

`c-capnproto.pc` is generated from `c-capnproto.pc.in`. Meson, CMake, and
autotools each substitute `@PACKAGE_VERSION@`, `@prefix@`, `@exec_prefix@`,
`@libdir@`, `@bindir@`, and `@includedir@`.

A Meson install puts `c-capnproto.pc` in `lib/<triplet>/pkgconfig`.
`lib/pkgconfig` under the prefix does not hold that file. `lib/<triplet>` is
also off the default loader path, so the link line records it with
`-rpath`. CMake and autotools install the `.pc` file in `lib/pkgconfig`.
The `find` below locates the file for any of the three.

`app.c`:

```c
#include <capnp_c.h>
int main(void) {
    struct capn c;
    capn_init_malloc(&c);
    if (capn_validate(&c) != 0)
        return 1;
    capn_free(&c);
    return 0;
}
```

```sh
prefix=/usr/local
pc="$(find "${prefix}/lib" -name c-capnproto.pc -print -quit)"
export PKG_CONFIG_PATH="$(dirname "${pc}")${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
pkg-config --modversion c-capnproto
pkg-config --variable=codegen c-capnproto
cc -o app app.c $(pkg-config --cflags --libs c-capnproto) \
    -Wl,-rpath,"$(pkg-config --variable=libdir c-capnproto)"
```

`codegen` expands to the installed `capnpc-c`.

### Meson wrap and subproject

`meson.build` calls `meson.override_dependency('c-capnproto', libcapnp_dep)`.
An installed `c-capnproto.pc` satisfies `dependency('c-capnproto')`. With no
install, a wrap file builds this tree as a subproject. Tests stay off in
that subproject build.

`subprojects/c-capnproto.wrap`:

```ini
[wrap-git]
url = https://github.com/HaoZeke/c-capnproto.git
revision = v0.4.4
depth = 1

[provide]
c-capnproto = libcapnp_dep
```

A checkout already on disk can be named in the fallback:

```meson
project('myapp', 'c')
dep = dependency('c-capnproto', fallback: ['c-capnproto', 'libcapnp_dep'])
executable('app', 'app.c', dependencies: dep)
```

Put the sources at `subprojects/c-capnproto` (a directory or a git submodule)
when you use the fallback without a wrap file.

## Usage

### Generating C code from a `.capnp` schema file

The `compiler` directory contains the C language plugin (`capnpc-c`) for use with the `capnp` tool: https://capnproto.org/capnp-tool.html.

`capnp` will by default search `$PATH` for `capnpc-c` - if it's on your PATH, you can generate code for your schema as follows:

```sh
# after meson install; put ${prefix}/bin on PATH. ${prefix} is /usr/local by default
capnp compile -I${prefix}/share/c-capnproto -o c tests/addressbook.capnp
```

Otherwise, pass the plugin path. From a source checkout, after `meson compile -C build`, `-Icompiler` finds `c.capnp` and the plugin is `build/capnpc-c`. This command regenerates the checked-in addressbook sources:

```sh
capnp compile -Icompiler -o./build/capnpc-c tests/addressbook.capnp
```

Replace `tests/addressbook.capnp` with your schema. `-o ./capnpc-c` looks for the plugin in the current directory. The Meson build writes the plugin to `build/capnpc-c`.

`capnp` generates a C struct that corresponds to each capn proto struct, along with read/write functions that convert to/from capn proto form. Generated headers `#include <capnp_c.h>`. `c.capnp.h` is the annotation schema header and is installed next to `capnp_c.h`.

You **must** call `capn_set_root(c, person.p)` (or `capn_setp(capn_root(c), 0, person.p)`) after `new_*` / `write_*`. Those helpers only fill a struct in a segment; they do not attach it as the message root. Omitting the call writes a valid empty message (`capn_getp(root, 0)` is null; `capnp decode` shows `()`). Empty messages are legal -- they are just not the payload you built.

Zero-init C structs (`struct Person p = {0};` or `memset`) before `write_*` so optional pointer fields (nested structs, lists, text, data) stay unset. A zeroed pointer field is `CAPN_NULL` and encodes as a wire null. C++ `hasFoo()` is false and this reader returns `CAPN_NULL`. Leave pointer fields zeroed. `capn_new_struct(seg, 0, 0)` is a real empty struct (`struct Empty {}`): A=0 B=-1 C=D=0 (`0xFFFFFFFC`). A null pointer is the all-zero word. `examples/doc/empty.c` checks that word.

If you want accessor functions for struct members, import the C annotations (`/c.capnp`) and use `$C.fieldgetset`, as `tests/addressbook.capnp` does. `scripts/regen-generated.sh` compiles that schema.

Pointer fields also get `Foo_has_bar(Foo_ptr p)`: nonzero when the wire
pointer is present. That matches C++ `hasFoo()`. `get_` and `read_` still
substitute schema defaults, so a null Text reads as `""` and
`Foo_has_note` is 0. Use `capn_getp` or `has_` when a null pointer and an
empty value are different.

Empty Text is a `capn_text` with `str` non-NULL and `len == 0` (`capn_set_text`
writes a 1-byte NUL list). A zeroed `capn_text` writes a wire null.
Empty Data is `capn_new_list8(seg, 0)` then
`capn_set_data`. Null Data is a zeroed `capn_data`. Codecgen `NULL` Text
is wire null; a non-NULL Data pointer with length 0 is an empty list.

### Example C code

See the unit tests in [`tests/example-test.cpp`](tests/example-test.cpp).
The example schema file is [`tests/addressbook.capnp`](tests/addressbook.capnp).
The tests are written in C++, but only use C features.

Encode/decode against the capnp-fortran AddressBook goldens lives in
[`tests/fortran-golden-test.cpp`](tests/fortran-golden-test.cpp)
([`tests/fortran-golden.md`](tests/fortran-golden.md)).

Official `capnp` CLI interop lives in
[`tests/capnp-cli-interop-test.cpp`](tests/capnp-cli-interop-test.cpp).
Meson registers that gtest only when `find_program('capnp')` succeeds.
Ubuntu CI installs `capnproto` so the tests run there.

Schema-order C encode (root first, then each pointer field as the C++
text encoder sets it) memcmp-equals `capnp encode`. `capn_canonicalize`
memcmp-equals `capnp convert binary:canonical`. Packed of the same
unpacked bytes memcmp-equals `capnp convert binary:packed`. Allocating
nested objects in a different order is still valid wire, but the bytes
differ.

The runnable write and read is [`examples/quickstart/main.c`](examples/quickstart/main.c). It calls `capn_validate` before `read_Person`. Meson runs it as `doc-quickstart`. `./build/doc-quickstart` prints `id=17 name=Firstname Lastname phones=2 school=of life`.

Canonical form (`encoding.html`) is a single-segment rewrite with no far
pointers and no holes. The layout is preorder. Trailing zero data words
and null pointer words are removed (empty struct `B = -1`). [`examples/doc/canonical.c`](examples/doc/canonical.c)
calls `capn_canonicalize` and `capn_write_flat`. Meson runs it as `doc-canonical`.

Link `libcapnp_c`. A program that only encodes can compile these three files:

* [`lib/capn.c`](lib/capn.c)
* [`lib/capn-malloc.c`](lib/capn-malloc.c)
* [`lib/capn-stream.c`](lib/capn-stream.c)

The installed library also contains `lib/capn-rpc.c`. The RPC schema objects are in that library too.
`lib/capn.c` includes `lib/capn-dyn.c`. `lib/capn-dyn.c` includes `lib/capn-json-plain.inc` in that translation unit.

Your include path must contain the runtime library directory
[`lib`](lib). Header file [`lib/capnp_c.h`](lib/capnp_c.h) contains
the public interfaces of the library.

Using make-based builds, make may try to compile `${x}.capnp` from
`${x}.capnp.c` using its built-in rule for compiling `${y}` from
`${y}.c`. You can either disable make's built-in compile rules or just
this specific case with the no-op rule: `%.capnp: ;`.

For further reference, please see the other unit tests in [`tests`](tests), and header file [`lib/capnp_c.h`](lib/capnp_c.h).

The project [`quagga-capnproto`](https://github.com/opensourcerouting/quagga-capnproto) uses `c-capnproto` and contains some good examples, as found with [this github repository search](https://github.com/opensourcerouting/quagga-capnproto/search?utf8=%E2%9C%93&q=capn&type=):

* Serialization in function [`bgp_notify_send()`](https://github.com/opensourcerouting/quagga-capnproto/blob/27061648f3418fac0d217b16a46add534343e841/bgpd/bgp_zmq.c#L81-L96) in file `quagga-capnproto/bgpd/bgp_zmq.c`
* Deserialization in function [`qzc_callback()`](https://github.com/opensourcerouting/quagga-capnproto/blob/27061648f3418fac0d217b16a46add534343e841/lib/qzc.c#L249-L257) in file `quagga-capnproto/lib/qzc.c`

## Reflection, text and JSON (optional)

Add `$C.reflect;` to a schema file and `capnpc-c` also emits a const
descriptor per struct, group and enum, `<Name>_dyn`. `tests/addressbook.capnp`
does not set that annotation, so it has no `Person_dyn`. The runnable
program is [`examples/doc/reflect.c`](examples/doc/reflect.c) with
[`examples/doc/note.capnp`](examples/doc/note.capnp). Meson runs it as
`doc-reflect` when `capnp` is on `PATH`. It prints:

```
text=(id = 7, body = "hi")
json={"id":7,"body":"hi"}
```

[`lib/capn-dyn.h`](lib/capn-dyn.h) reads, prints and builds messages
from those descriptors. Output is compared byte for byte with the
official tool in `tests/reflect-test.cpp`, and the decoders rebuild the
same canonical message `capnp encode` does. Field access by name
(`capn_dyn_find_field`, `capn_dyn_get_bits`, `capn_dyn_which`, the
setters) works on any message. Interface and AnyPointer fields are
opaque. Pointer defaults are returned by `capn_dyn_get_ptr` and
`capn_dyn_get_text`. `capn_dyn_has` stays 0 while the wire pointer is
null. `lib/capn.c` includes `lib/capn-dyn.c`, so `libcapnp_c` contains those entry points.

## Linux kernel (optional)

The runtime can be compiled into a kernel module (`__KERNEL__`). This is
not the default and is not covered by CI. See [KERNEL.md](KERNEL.md) and
the sample in [`examples/kernel`](examples/kernel).

### Small messages

`capn_init_malloc` allocates a new 4096-byte segment on the first write of
each session (`-DCAPN_CREATE_MIN_SZ=<power of two>` overrides the floor).
Calling it once per small message pays that malloc every time.
Reuse one `struct capn` (and its arena) across messages, or skip the heap
allocator and feed a caller buffer with `capn_init_mem` /
`capn_append_segment`.

## Fuzzing

Harnesses live in [`fuzz/read_mem.c`](fuzz/read_mem.c) (memory reader) and
[`fuzz/read_fp.c`](fuzz/read_fp.c) (`FILE*` reader). They link the addressbook
example schema. Seed corpus: `fuzz/in/` (checked-in `Person.bin`; the autotools
`fuzz-mem` / `fuzz-fp` targets also create it via `capnp encode`). CI Ubuntu
builds the meson harnesses (`-Dfuzz=true`) and runs a one-shot smoke on that
seed; it does not launch unbounded AFL.

### Meson (libFuzzer or AFL++)

```sh
meson setup build-fuzz -Dfuzz=true -Denable_tests=disabled
meson compile -C build-fuzz
# harnesses: build-fuzz/fuzz-mem  build-fuzz/fuzz-fp
meson test -C build-fuzz   # fuzz-mem-smoke / fuzz-fp-smoke on Person.bin
# same one-shot: ./build-fuzz/fuzz-mem fuzz/in/Person.bin
```

libFuzzer: configure with clang and `-Db_sanitize=fuzzer,address`. AFL++: set
`CC`/`CXX` to `afl-clang-fast` (or `afl-clang`) before `meson setup`.

### Autotools (AFL)

With `afl-clang` and `capnp` on `PATH`:

```sh
make fuzz-mem    # packed-memory reader
make fuzz-fp     # FILE* reader
```

## RPC

`lib/capn-rpc.h` is a two-party vat over the C runtime, built into
`libcapnp_c` by all three build systems. It covers levels 1 through 4:

| Level | What | Here |
|-------|------|------|
| 1 | Calls and pipelining | yes, with cap tables. An incoming `Resolve` is applied and can send `Disembargo` |
| 2 | Persistence: `Persistent.save` as ordinary dispatch, SturdyRefs left to the application | no vat code needed |
| 3 | Three-party handoff (`Provide` / `Accept`, vines) | yes |
| 4 | `Join`, reference equality | yes |

`rpc.capnp` leaves `ProvisionId`, `RecipientId` and `ThirdPartyCapId` as
`AnyPointer` for the network layer to define, and `rpc-twoparty.capnp`
declares them empty because a two-party connection has no third vat to
name. So the family defines one: `compiler/rpc-threeparty.capnp` names a
vat by host and port and keys a handoff by a nonce, shared verbatim with
capnp-fortran, capnp-janet and capnp-ts. It carries the join keys as
well, so the vat speaks it instead of `rpc-twoparty.capnp`, not
alongside -- both declare the same C names.

Capabilities travel in params and results: inside a `fill` callback or
`dispatch`, `capn_rpc_new_export_cap` hands the peer one of this vat's
objects and `capn_rpc_new_import_cap` hands back one the peer hosts; the
receiver reads them with `capn_rpc_param_cap` or `capn_rpc_answer_cap`.
`capn_rpc_send_pipelined_call` calls a capability inside an answer that
has not arrived yet. A `dispatch` that cannot answer yet returns
`CAPN_RPC_PENDING` and answers later with `capn_rpc_return`. A `Finish` before that return cancels the call.
An incoming `Resolve` is applied and can send `Disembargo`.
`capn_rpc_send_abort` and `capn_rpc_is_aborted` end a
connection. For a stream socket or pipe, `capn_rpc_fd_send` and
`capn_rpc_fd_pump` are a blocking transport (Unix-like systems only).

With `$C.rpcstubs;` in a schema file, `capnpc-c` also generates, for each
interface, the parameter and result structs of every method, a client
helper `<Interface>_call_<method>` and result reader
`<Interface>_results_<method>`, and `struct <Interface>_server`, a vtable of
`on_<method>` handlers that `<Interface>_dispatch` routes to (set the
connection's result size from `<Interface>_RESULT_DATASZ` and
`_RESULT_PTRS`). Each handler is given the results pointer.
`CAPN_RPC_PENDING` preserves results written through that pointer, and the
call is answered later by `<Interface>_return_<method>` or `capn_rpc_return`;
any other non-zero return is an exception. `-> stream` methods get a call
helper and a handler without a result struct. A subclass dispatch forwards a call whose interface
id is a superclass, including a grandparent, to the server stored in
`super_<Superclass>`.

A handoff is arranged on one connection and claimed on another, so the
arrangement belongs to the vat rather than the connection:
`capn_rpc_set_vat` shares it between a vat's connections, and it holds
the capability rather than an export id, since ids are per-connection.
`tests/rpc-handoff-test.cpp` runs the whole flow across three vats.
Connections given no vat get one to themselves, which is what a
two-party deployment wants.

`Accept.embargo` is honoured: an embargoed Accept claims the capability
but is not answered until the introducer sends `Disembargo` with
`context.provide` naming its own Provide question. Answering sooner
would let a call sent straight to us overtake one still in flight
through the introducer.

Upstream C++ has no `Join` case at all (it falls to `default:` and
replies `unimplemented`), so level 4 here is ahead of the reference
rather than catching up to it.

Both halves of the introduction are here. Hosting is `Provide` and
`Accept`, above. Receiving is the `thirdPartyHosted` CapDescriptor: a
payload can name a capability that lives in a third vat and hand over a
vine, an ordinary import through the introducer, so calls work before
the pickup ever happens. That is the fallback the spec gives receivers
that cannot reach a third party, and it is why the vine must not be
released until the pickup succeeds. Dialling the third vat belongs to
the network layer, so `capn_rpc_pending_introductions` hands the
arrangement over and `capn_rpc_introduction_done` releases the vine once
it is finished.

The vat runs against a live capnp-C++ `EzRpcServer` in
`interop/run_rpc_interop.sh`. The level 3 tests additionally decode
frames the reference `capnp` CLI encoded
(`tests/fixtures/rpc-{provide,accept,introduce}.bin`, regenerated by
`scripts/gen-rpc-frames.sh`): a layout the vat shares with its own
builder but the wire format does not would pass every self-built test.

## Status

Lineage: [James McKaskill](https://github.com/jmckaskill/c-capnproto) merged with
[liamstask](https://github.com/liamstask/c-capnproto),
[baruch](https://github.com/baruch/c-capnproto), and
[kylemanna](https://github.com/kylemanna/c-capnproto), then
[opensourcerouting](https://github.com/opensourcerouting/c-capnproto).
This fork also carries C-level fixes from Jonah Beckford (DKML/MSVC),
Rongsong Shen (packed-header alignment, copy-tree parent), and Angelo
Haller (AFL harness). See [MAINTAINING.md](MAINTAINING.md).
Windows CI is x64; 32-bit coverage is the compile-time
`sizeof(capn_segment)%8` check. Optional
`sh scripts/smoke-m32.sh <directory> [base-ref]` when an ILP32
`gcc -m32` exists. Exit 0 builds the i386 objects and the alignment
asserts pass. Exit 2 is a missing directory argument or no working
`gcc -m32`. Exit 1 is a compile, alignment, or new-warning failure.
N/A on the maintainer builder.

## Install layout

`bin/capnpc-c`, `include/capnp_c.h`, `include/capn-rpc.h`, and
`include/c.capnp.h` are installed by all three builds. The other files
are not the same set.

| Piece | Meson | CMake | Autotools |
|-------|-------|-------|-----------|
| Library | `lib/<triplet>/libcapnp_c.so`, `lib/<triplet>/libcapnp_c.so.2`, `lib/<triplet>/libcapnp_c.so.0.4.4` | static: `lib/libcapnp_c.a`. shared: `lib/libcapnp_c.so`, `lib/libcapnp_c.so.2`, `lib/libcapnp_c.so.0.4.4` | `lib/libcapnp_c.a`, `lib/libcapnp_c.la`, `lib/libcapnp_c.so`, `lib/libcapnp_c.so.2`, `lib/libcapnp_c.so.2.0.0` |
| pkg-config | `lib/<triplet>/pkgconfig/c-capnproto.pc` | `lib/pkgconfig/c-capnproto.pc` | `lib/pkgconfig/c-capnproto.pc` |
| Schema | `share/c-capnproto/c.capnp` | `share/c-capnproto/c.capnp` | `include/capnp/c.capnp` |
| CMake package | not installed | `lib/cmake/c_capnproto/c_capnprotoConfig.cmake`, `lib/cmake/c_capnproto/c_capnprotoConfigVersion.cmake`, `lib/cmake/c_capnproto/c_capnprotoTargets.cmake`, `lib/cmake/c_capnproto/c_capnprotoTargets-release.cmake` | not installed |

`import "/c.capnp"` needs `-I` pointed at the directory that contains
`c.capnp`. For Meson and CMake that is `share/c-capnproto`. For autotools
it is `include/capnp`.

Changelog: [CHANGELOG.md](CHANGELOG.md). Maintaining: [MAINTAINING.md](MAINTAINING.md). Security: [SECURITY.md](SECURITY.md).
