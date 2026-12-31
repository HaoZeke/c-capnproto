# Contributing

The site page with the same notes is `docs/orgmode/contributing.org`.

## Layout

| Path | Role |
|------|------|
| `lib/` | runtime, RPC vat, reflection |
| `compiler/` | `capnpc-c`, `c.capnp`, checked-in schema sources |
| `tests/` | gtest suites and checked-in generated examples |
| `examples/` | programs the guide cites, including `examples/quickstart` |
| `examples/kernel/` | optional kernel module, outside CI |
| `fuzz/` | one-shot readers over a seed corpus |
| `interop/` | live C++ peer |
| `docs/orgmode/` | documentation source |
| `docs/source/` | Sphinx project; `.rst` files are generated |
| `scripts/` | version check, regeneration, packaging smoke |

Public headers installed by all 3 builds:

- `capnp_c.h` and `capn-rpc.h`
- `capn-dyn.h` and `c.capnp.h`
- `rpc.capnp.h` and `rpc-threeparty.capnp.h`

## Tests

Meson is the suite CI treats as complete.

```sh
meson setup build -Denable_tests=enabled -Dfuzz=true
meson compile -C build
meson test -C build --print-errorlogs
```

`enable_tests` defaults to `auto`. Setup skips the gtest suite when `gtest` is absent and still builds the guide programs. `-Denable_tests=enabled` fails if `gtest` cannot be built. `-Denable_tests=disabled` omits the guide programs. The `capnp` program must be on `PATH` before `meson setup`, because `find_program` bakes that path into `doc-reflect` and the CLI tests.

The guide programs in that run are `doc-quickstart`, `doc-packed`, `doc-canonical`, `doc-empty`, `doc-defaults`, `doc-groups`, `doc-limits`, `doc-multiseg`, `doc-rpc-call`, and, when `capnp` was found, `doc-reflect`. `doc-api-names` checks that `docs/orgmode/reference.org` names every `CAPN_EXPORT` function. Meson test `cpp14-oracle` runs `tests/cpp14-oracle-check.sh`. That script compiles `tests/cpp14-oracle.cc` when pkg-config reports Cap'n Proto 1.6.1. Its stdout must match `tests/cpp14-oracle.out`. Another capnp version exits 77. A missing pkg-config exits 77.

CMake `ctest` runs `rpc-schema-export-test`, `json-stack-test`, `json-peak-test`, and `json-oom-test` when `BUILD_TESTING` is on. It runs `capn-public-exports` and `capn-public-exports-comment` when `sh` is found. It runs `capn-test` when an installed GTest is found. A top-level build defaults to `BUILD_TESTING` on. A build with `BUILD_TESTING` set to `OFF` registers 0 tests. CMake sets `LD_PRELOAD` and `DYLD_INSERT_LIBRARIES` on the test named `json-oom-test`. Autotools `make check` runs 7 checks when tests are enabled and gtest is present. Those checks are `capn-test`, `rpc-schema-export-test`, `capn-public-exports.sh`, `capn-public-exports-comment.sh`, `json-stack-test`, `json-peak-test`, and `json-oom-check.sh`. The check `json-oom-check.sh` runs `json-oom-test` with `LD_PRELOAD` and `DYLD_INSERT_LIBRARIES` set. On macOS the preload replaces malloc through its `__DATA,__interpose` table. Passing `--disable-tests` to `./configure` leaves that list out. If tests stay enabled and gtest is missing, `./configure` stops with `tests are enabled and gtest was not found`. The RPC programs and the codec programs are the Meson suite. The `capnp` CLI programs are too.

## Generated sources

`scripts/regen-generated.sh` runs `capnp compile` over the schemas listed in that script and copies `.c` and `.h` next to them. `scripts/regen-generated.sh --check build/capnpc-c` fails when a checked-in file differs. Schemas that Meson compiles during the test build, such as `tests/reflect.capnp` and `examples/doc/note.capnp`, stay in the build directory.

`scripts/gen-rpc-frames.sh --check` rebuilds the level 3 fixtures under `tests/fixtures/` and compares them to the `capnp` tool.

## Versions

The version is the single line in `VERSION.txt`. `meson.build` and `AC_INIT` in `configure.ac` carry the same `X.Y.Z`. CMake reads `VERSION.txt`. `scripts/check-versions.sh` fails when they differ. The current line is `0.5.1`.

Versions follow semantic versioning. Before 1.0 a minor release may include a breaking wire or API change. `CONVENTIONS.md` records the release steps. `MAINTAINING.md` is the maintainer checklist. `CHANGELOG.md` uses Keep a Changelog. A library change adds an entry. A docs-only change does not.

## Documentation site

Edit `docs/orgmode/`, then export:

```sh
emacs --batch -l docs/export.el
uv venv --python 3.12
uv pip install -r docs/requirements.lock
uv run sphinx-build docs/source docs/build -b html
```

`docs/source/*.rst` is generated. Pages already linked from the site keep their file names: `install`, `tutorial`, `usage`, `wire`, `interop`, `rpc`, `reference`, `parity`, and `contributing`.
