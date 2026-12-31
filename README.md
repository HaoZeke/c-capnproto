capnpc-c (HaoZeke fork)
=======================

[![CI](https://github.com/HaoZeke/c-capnproto/actions/workflows/ci.yml/badge.svg)](https://github.com/HaoZeke/c-capnproto/actions/workflows/ci.yml)
[![Cap'n Proto: c-capnproto](https://c-capnproto.rgoswami.me/c-capnproto-shield.svg)](https://c-capnproto.rgoswami.me/)
[![Cite with OokCite](https://ookcite.turtletech.us/ookcite-shield.svg)](https://c-capnproto.rgoswami.me/citing.html)

Pure **C** runtime and `capnpc-c` plugin for [Cap'n Proto](https://capnproto.org/).
This repository is [HaoZeke/c-capnproto](https://github.com/HaoZeke/c-capnproto),
a maintained fork of `opensourcerouting/c-capnproto` (from `jmckaskill/c-capnproto`).
The 3 other trees are
[capnp-fortran](https://github.com/HaoZeke/capnp-fortran),
[capnp-janet](https://github.com/HaoZeke/capnp-janet), and
[capnp-ts](https://github.com/HaoZeke/capnp-ts).
The 4 trees share `rpc-threeparty.capnp`, file id `@0xd94d1d3f0d9f8a11`.
This tree keeps that file at `compiler/rpc-threeparty.capnp`.
capnp-fortran, capnp-janet, and capnp-ts keep it at `schema/rpc-threeparty.capnp`.

Docs: <https://c-capnproto.rgoswami.me/>. Source: `docs/orgmode/`.
The guide programs live under `examples/` and run as Meson tests named `doc-*`.

## Untrusted input

Generated accessors leave untrusted input unchecked.
`read_*`, `get_*`, and the per-field getters leave `capn_validate` to you.
You call it after `capn_init_mem` and before you trust a field:

```c
if (capn_init_mem(&c, bytes, len, 0) != 0)
    return -1;
if (capn_validate(&c) != 0) {
    capn_free(&c);
    return -1;
}
```

A failed hop returns `CAPN_NULL`, the same value as a missing field.
`capn_ok` is 0 after that hop and 1 after a wire-null pointer.
A return of -1 from `capn_validate` can still leave `capn_ok` at 1.
You check the return value. The rules are [SECURITY.md](SECURITY.md).

## Install

Meson is the build you use for development and for the test suite.

```sh
git clone --recurse-submodules https://github.com/HaoZeke/c-capnproto.git
cd c-capnproto
meson setup build
meson compile -C build
meson install -C build
```

`build/capnpc-c` is the plugin.
`build/libcapnp_c.so` is the shared runtime.
`-Ddefault_library=static` builds `build/libcapnp_c.a`.
CMake, autotools, pkg-config, prefixes, and the installed file names are in
`docs/orgmode/install.org`.
A Meson install puts `c-capnproto.pc` in `<libdir>/pkgconfig`.
`meson setup` picks `libdir`.
A cross build uses `lib`.
A native build picks `libdir` from the first match.
A host with the file `/etc/debian_version` uses `lib/<triplet>` when `dpkg-architecture -qDEB_HOST_MULTIARCH` succeeds.
If that command fails, later matches still apply.
FreeBSD and IRIX use `lib`.
A host where `/usr/lib64` is a directory and not a symlink uses `lib64`.
Any other host uses `lib`.
`--libdir` overrides that choice.
The link line on that page records `libdir` with `-rpath`.

`scripts/check-versions.sh` reads this wrap revision:

```ini
[wrap-git]
url = https://github.com/HaoZeke/c-capnproto.git
revision = v0.5.1
depth = 1

[provide]
c-capnproto = libcapnp_dep
```

Copy that file to `subprojects/c-capnproto.wrap` in the program that consumes this library.
With no install, `dependency('c-capnproto', fallback: ['c-capnproto', 'libcapnp_dep'])` builds this tree as a subproject.

## One message

`examples/quickstart/main.c` writes a `Person` from `tests/addressbook.capnp` and reads it back.
It calls `capn_validate` after `capn_init_mem` and before `read_Person`.
`read_Person` does not call `capn_validate`.
Meson runs that program as `doc-quickstart`.
`enable_tests=auto` (the default) builds it.
`-Denable_tests=disabled` skips it.

```sh
meson setup build
meson compile -C build
./build/doc-quickstart
```

The program prints `id=17 name=Firstname Lastname phones=2 school=of life`.

You zero the C struct, call `write_Person`, then `capn_set_root`.
`write_Person` fills a struct in a segment.
The message root stays null until `capn_set_root`.
Without `capn_set_root` the bytes are an empty message.

```c
memset(&p, 0, sizeof p);
pp = new_Person(cs);
write_Person(&p, pp);
if (capn_set_root(&c, pp.p) != 0)
    return 1;
sz = capn_write_mem(&c, buf, sizeof buf, 0);
```

The walk-through, including the command that generates C into `build/tutorial`, is `docs/orgmode/tutorial.org`.

## Where to read next

| Page | File | What you use it for |
|------|------|---------------------|
| Install | `docs/orgmode/install.org` | CMake, autotools, pkg-config, prefixes |
| Tutorial | `docs/orgmode/tutorial.org` | Generate, write, read, packed, canonical |
| Usage | `docs/orgmode/usage.org` | `capnpc-c`, lists, unions, reflection |
| Wire | `docs/orgmode/wire.org` | Schema order, far pointers, limits |
| Interop | `docs/orgmode/interop.org` | `capnp` CLI and the sibling runtimes |
| RPC | `docs/orgmode/rpc.org` | Levels 1 through 4 |
| Reference | `docs/orgmode/reference.org` | Public types and every `CAPN_EXPORT` function |
| Parity | `docs/orgmode/parity.org` | Cap'n Proto 1.6.1 coverage |
| Contributing | `docs/orgmode/contributing.org` | Tests, fuzzing, versions |
| Citing and badges | `docs/orgmode/citing.org` | Citation metadata, self-hosted badges, machine-readable guides |
| Security | `SECURITY.md` | Trust model and `capn_validate` |

## Citation and badges

Cite as: Rohit Goswami and James McKaskill, *c-capnproto: pure C Cap'n Proto
runtime, capnpc-c plugin, and RPC vat (HaoZeke fork)*, 2026,
[doi:10.5281/zenodo.25823088](https://doi.org/10.5281/zenodo.25823088). Machine-readable
metadata is in [`CITATION.cff`](CITATION.cff), and the manual provides
self-hosted badge snippets and machine-readable guides:

- Citing and badges: <https://c-capnproto.rgoswami.me/citing.html>
- Downstream README shield: `https://c-capnproto.rgoswami.me/uses-c-capnproto.svg`
- Manual `llms.txt` integration guide: <https://c-capnproto.rgoswami.me/llms.txt>
- SciMap report and Capnpverse bearings: <https://scimap.rgoswami.me/reports/c-capnproto> and <https://scimap.rgoswami.me/#stack=c-capnproto,capnp-fortran,capnp-janet,capnp-ts> ([badge builder](https://scimap.rgoswami.me/badges#stack=c-capnproto))
- Shared OokCite bibliography record: <https://ookcite.turtletech.us/shared/-ncrROvWhZuA>

```markdown
[![Uses c-capnproto](https://c-capnproto.rgoswami.me/uses-c-capnproto.svg)](https://c-capnproto.rgoswami.me/)
```

Changelog: [CHANGELOG.md](CHANGELOG.md). Maintaining: [MAINTAINING.md](MAINTAINING.md). Contributing: [CONTRIBUTING.md](CONTRIBUTING.md).
