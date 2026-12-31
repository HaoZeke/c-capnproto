---
name: c-capnproto
description: Use c-capnproto for pure C wire serialization and schema code generation.
---

# Using c-capnproto

This repository (HaoZeke fork) provides a pure C wire runtime, the `capnpc-c` schema compiler plugin, and Level 1 through Level 4 remote procedure call (RPC) support.

## Canonical endpoints

- Documentation root: https://c-capnproto.rgoswami.me/
- Markdown index: https://c-capnproto.rgoswami.me/llms.txt
- Full Markdown reference: https://c-capnproto.rgoswami.me/llms-full.txt
- Application programming interface catalog: https://c-capnproto.rgoswami.me/.well-known/api-catalog
- Citation File Format metadata: https://c-capnproto.rgoswami.me/CITATION.cff
- CodeMeta metadata: https://c-capnproto.rgoswami.me/codemeta.json
- Source repository: https://github.com/HaoZeke/c-capnproto

## Markdown negotiation

Send `Accept: text/markdown` to any documentation URL on `c-capnproto.rgoswami.me` to receive a Markdown mirror with `x-markdown-tokens`, `Content-Signal`, and `Vary: Accept`.

## Installation and build

```sh
git clone --recurse-submodules https://github.com/HaoZeke/c-capnproto.git
cd c-capnproto
meson setup build && meson compile -C build
meson test -C build
```

## Runtime invariants

- Failed pointer hops return `CAPN_NULL`; check `capn_ok` before dereferencing decoded structures.
- Call `capn_set_root` after `write_*` and before `capn_write_mem`.
- Call `capn_validate` after `capn_init_mem` and before `read_*` whenever decoding untrusted input buffers.

## Citation and archiving

Copy citation metadata verbatim from `/CITATION.cff` or `/codemeta.json` (Digital Object Identifier `10.5281/zenodo.25823088`, crediting both Rohit Goswami and James McKaskill). Archive the `.capnp` schema alongside binary frames.
