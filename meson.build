# C only. The C++ compiler is for the gtest suites and the live capnp-C++
# interop peer, so it is added where those are built: a consumer of the C
# runtime should not need a C++ toolchain to compile it.
project(
  'c-capnproto',
  'c',
  version: '0.5.1',
  # c_shared_args / c_static_args below arrived in 1.3.0.
  meson_version: '>=1.3.0',
  default_options: ['c_std=c99', 'cpp_std=c++14', 'warning_level=1'],
)

cc = meson.get_compiler('c')

common_c_args = []
common_cpp_args = []
libcapnp_c_args = []

libcapnp_src = [
  'lib' / 'capn-malloc.c',
  'lib' / 'capn-stream.c',
  'lib' / 'capn.c',
  'lib' / 'capn-rpc.c',
  # RPC needs the rpc.capnp / rpc-threeparty.capnp accessors; the wrappers
  # push default visibility so generated accessors stay exported under
  # hidden builds.
  'lib' / 'capn-rpc-schema.c',
  'lib' / 'capn-rpc-threeparty-schema.c',
]

# MSVC shared builds only emit capnp_c.lib when something is dllexport.
# CAPNP_C_BUILDING marks library objects; CAPNP_C_STATIC keeps the header
# from dllimport when the archive is static.
capnp_c_consumer_args = []
if get_option('default_library') == 'static'
  capnp_c_consumer_args += '-DCAPNP_C_STATIC'
endif

# Library name libcapnp_c matches historical pc and avoids clashing with C++ libcapnp.
# Sanitizer runtimes are resolved when the executable is linked.
# --no-undefined fails the shared library on those symbols under clang.
lib_override = []
if get_option('b_sanitize') != 'none'
  lib_override += 'b_lundef=false'
endif
# The library's link dependencies. The objects linked into the malloc
# tests below take the same list.
libcapnp_c_link_deps = []
libcapnp_c = library(
  'capnp_c',
  libcapnp_src,
  dependencies: libcapnp_c_link_deps,
  # capn.c includes capn-dyn.c. capn-dyn.c includes the plain encoder.
  extra_files: ['lib' / 'capn-dyn.c', 'lib' / 'capn-json-plain.inc'],
  c_args: common_c_args + libcapnp_c_args + capnp_c_consumer_args,
  c_shared_args: ['-DCAPNP_C_BUILDING'],
  c_static_args: ['-DCAPNP_C_STATIC'],
  gnu_symbol_visibility: 'hidden',
  include_directories: include_directories(['lib', 'compiler']),
  implicit_include_directories: false,
  override_options: lib_override,
  soversion: '2',
  install: true,
  version: meson.project_version(),
)

# Generated user headers #include "c.capnp.h" and capn-rpc.h includes
# rpc.capnp.h; install the generated schema headers next to capnp_c.h.
install_headers(
  'lib' / 'capnp_c.h',
  'lib' / 'capn-rpc.h',
  'lib' / 'capn-dyn.h',
  'compiler' / 'c.capnp.h',
  'compiler' / 'rpc.capnp.h',
  'compiler' / 'rpc-threeparty.capnp.h',
)

libcapnp_dep = declare_dependency(
  link_with: libcapnp_c,
  # compiler/ carries c.capnp.h, which every generated header includes.
  include_directories: include_directories(['lib', 'compiler']),
  compile_args: capnp_c_consumer_args,
)

# Tests that define malloc have to be the allocator the library calls.
# macOS binds a shared library's malloc to libSystem, so the counters
# stay at 0 and an injected failure never trips. These objects resolve
# the calls to the definition in the test. The test links them like a
# static archive, so its headers must not ask for dllimport on Windows.
libcapnp_in_test = declare_dependency(
  objects: libcapnp_c.extract_all_objects(recursive: true),
  dependencies: libcapnp_c_link_deps,
  include_directories: include_directories(['lib', 'compiler']),
  compile_args: ['-DCAPNP_C_STATIC'],
)

# Consumers reach this through `dependency('c-capnproto')`, which falls back
# to this subproject via a .wrap.
meson.override_dependency('c-capnproto', libcapnp_dep)

# c-capnproto.pc.in is the file autotools and CMake install too.
# Substitute @PACKAGE_VERSION@ and the path variables for this prefix.
pc_prefix = get_option('prefix')
pc_bindir = get_option('bindir')
pc_libdir = get_option('libdir')
pc_includedir = get_option('includedir')
pc_data = configuration_data()
pc_data.set('prefix', pc_prefix)
pc_data.set('exec_prefix', '${prefix}')
if pc_bindir.startswith('/')
  pc_data.set('bindir', pc_bindir)
else
  pc_data.set('bindir', '${exec_prefix}/' + pc_bindir)
endif
if pc_libdir.startswith('/')
  pc_data.set('libdir', pc_libdir)
else
  pc_data.set('libdir', '${exec_prefix}/' + pc_libdir)
endif
if pc_includedir.startswith('/')
  pc_data.set('includedir', pc_includedir)
else
  pc_data.set('includedir', '${prefix}/' + pc_includedir)
endif
pc_data.set('PACKAGE_VERSION', meson.project_version())
configure_file(
  input: 'c-capnproto.pc.in',
  output: 'c-capnproto.pc',
  configuration: pc_data,
  install: true,
  install_dir: get_option('libdir') / 'pkgconfig',
)

capnpc_src = [
  'compiler' / 'capnpc-c.c',
  'compiler' / 'codecgen.c',
  'compiler' / 'schema.capnp.c',
  'compiler' / 'str.c',
  'compiler' / 'reflectgen.c',
]

capnpc_c = executable(
  'capnpc-c',
  capnpc_src,
  include_directories: include_directories(['lib', 'compiler']),
  dependencies: [libcapnp_dep],
  c_args: common_c_args,
  install: true,
  # The plugin links the shared runtime, which installs outside the
  # default loader path on multiarch systems.
  install_rpath: get_option('prefix') / get_option('libdir'),
)

# Codegen runs on the build machine. A cross build still compiles the
# host plugin above, and uses this native one to feed `capnp compile`.
if meson.is_cross_build()
  libcapnp_c_native = library(
    'capnp_c_native',
    libcapnp_src,
    c_args: common_c_args + libcapnp_c_args + capnp_c_consumer_args,
    c_shared_args: ['-DCAPNP_C_BUILDING'],
    c_static_args: ['-DCAPNP_C_STATIC'],
    include_directories: include_directories(['lib', 'compiler']),
    implicit_include_directories: false,
    native: true,
    install: false,
  )
  capnpc_codegen = executable(
    'capnpc-c-native',
    capnpc_src,
    include_directories: include_directories(['lib', 'compiler']),
    link_with: libcapnp_c_native,
    c_args: common_c_args,
    native: true,
    install: false,
  )
else
  capnpc_codegen = capnpc_c
endif

# Schema annotations used by generators / fieldgetset.
install_data(
  'compiler' / 'c.capnp',
  install_dir: get_option('datadir') / 'c-capnproto',
)

if not meson.is_subproject() and get_option('enable_tests').allowed()
  gtest_proj = subproject('gtest', required: get_option('enable_tests'))
  if not gtest_proj.found()
    message('gtest is absent; unit tests are skipped')
  endif
  if gtest_proj.found()
  # The suites are C++; ask for the compiler here rather than at the top.
  add_languages('cpp', native: false)
  thread_dep = dependency('threads')
  gtest_dep = gtest_proj.get_variable('gtest_dep')
  gmock_dep = gtest_proj.get_variable('gmock_dep')
  gtest_main_dep = gtest_proj.get_variable('gtest_main_dep')

  test_dependencies = [libcapnp_dep, gtest_dep, gmock_dep, thread_dep]

  if get_option('b_sanitize').contains('address')
    test_dependencies += cc.find_library('asan', required: false)
  endif
  if get_option('b_sanitize').contains('undefined')
    test_dependencies += cc.find_library('ubsan', required: false)
  endif

  malloc_test_dependencies = [libcapnp_in_test, gtest_dep, gmock_dep, thread_dep]
  if get_option('b_sanitize').contains('address')
    malloc_test_dependencies += cc.find_library('asan', required: false)
  endif
  if get_option('b_sanitize').contains('undefined')
    malloc_test_dependencies += cc.find_library('ubsan', required: false)
  endif

  capn_test_src = [
    'tests' / 'capn-test.cpp',
    'tests' / 'capn-stream-test.cpp',
    'tests' / 'example-test.cpp',
    'tests' / 'fortran-golden-test.cpp',
    'tests' / 'extraheader-test.cpp',
    'tests' / 'fieldgetset-test.cpp',
    'tests' / 'codegen-defaults-test.cpp',
    'tests' / 'bounds-test.cpp',
    'tests' / 'interface-test.cpp',
    'tests' / 'testunion-union1-test.cpp',
    'tests' / 'list-c6-upgrade-test.cpp',
    'tests' / 'list-read-parity-test.cpp',
    'tests' / 'constants-test.cpp',
    'tests' / 'addressbook.capnp.c',
    'tests' / 'extraheader.capnp.c',
    'tests' / 'fieldgetset.capnp.c',
    'tests' / 'codegen-defaults.capnp.c',
    'compiler' / 'test.capnp.c',
    'compiler' / 'schema-test.cpp',
    'compiler' / 'schema.capnp.c',
  ]

  extraheader_h = meson.project_source_root() / 'tests' / 'extraheader.capnp.h'
  codegen_defaults_c = meson.project_source_root() / 'tests' / 'codegen-defaults.capnp.c'
  codegen_defaults_h = meson.project_source_root() / 'tests' / 'codegen-defaults.capnp.h'
  test_capnp_c = meson.project_source_root() / 'compiler' / 'test.capnp.c'
  fortran_golden_dir = meson.project_source_root() / 'tests' / 'fixtures'

  exe = executable(
    'capn-test',
    capn_test_src,
    include_directories: include_directories(['lib', 'tests', 'compiler']),
    dependencies: test_dependencies,
    c_args: common_c_args,
    cpp_args: common_cpp_args + [
      '-DEXTRAHEADER_GENERATED_H="' + extraheader_h + '"',
      '-DCODEGEN_DEFAULTS_GENERATED_C="' + codegen_defaults_c + '"',
      '-DCODEGEN_DEFAULTS_GENERATED_H="' + codegen_defaults_h + '"',
      '-DTEST_CAPNP_GENERATED_C="' + test_capnp_c + '"',
      '-DFORTRAN_GOLDEN_DIR="' + fortran_golden_dir + '"',
    ],
    install: false,
    implicit_include_directories: false,
  )
  test(
    'capn-test',
    exe,
    env: {
      'CAPNP_SOURCE_ROOT': meson.project_source_root(),
      # A huge list is refused with NULL. ASan and TSan abort that
      # allocation unless they are allowed to return NULL.
      'ASAN_OPTIONS': 'halt_on_error=1:abort_on_error=1:print_summary=1:allocator_may_return_null=1',
      'TSAN_OPTIONS': 'halt_on_error=1:abort_on_error=1:allocator_may_return_null=1',
    },
  )

  compiler_str_test = executable(
    'compiler-str-test',
    ['tests' / 'compiler-str-test.c', 'compiler' / 'str.c'],
    include_directories: include_directories(['lib', 'compiler']),
    dependencies: test_dependencies,
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )
  test('compiler-str-test', compiler_str_test)
  export_sh = find_program('sh', required: false)
  if export_sh.found()
    export_tests = meson.project_source_root() / 'tests'
    test(
      'capn-public-exports',
      export_sh,
      args: [
        export_tests / 'check-dyn-export.sh',
        libcapnp_c.full_path(),
        meson.project_source_root() / 'lib',
      ],
      depends: [libcapnp_c],
    )
    test(
      'capn-public-exports-comment',
      export_sh,
      args: [
        export_tests / 'check-dyn-export-comment.sh',
        libcapnp_c.full_path(),
        export_tests / 'fixtures' / 'dyn-export-comment.h',
      ],
      depends: [libcapnp_c],
    )
    test(
      'rpc-schema-exports',
      export_sh,
      args: [
        export_tests / 'check-schema-export.sh',
        meson.project_source_root(),
      ],
      timeout: 120,
    )
    test(
      'cpp14-oracle',
      export_sh,
      args: [
        export_tests / 'cpp14-oracle-check.sh',
        meson.project_source_root(),
      ],
      timeout: 120,
    )
    test(
      'cpp14-partial',
      export_sh,
      args: [
        export_tests / 'cpp14-partial-check.sh',
        meson.project_source_root(),
      ],
    )
  endif

  null_ptr_write_test = executable(
    'null-ptr-write-test',
    'tests' / 'null-ptr-write-test.c',
    include_directories: include_directories(['lib', 'compiler']),
    dependencies: test_dependencies,
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )
  test('null-ptr-write-test', null_ptr_write_test)

  zero_overwrite_test = executable(
    'zero-overwrite-test',
    'tests' / 'zero-overwrite-test.c',
    include_directories: include_directories(['lib', 'compiler']),
    dependencies: malloc_test_dependencies,
    c_args: common_c_args + [
      '-DOV_EXPECT_PATH="' + meson.current_source_dir() + '/tests/overlap-expect.bin"',
    ],
    install: false,
    implicit_include_directories: false,
  )
  # Plain zero-overwrite-test runs past Meson's 30 second default.
  # The gcc and clang thread-sanitizer runs of that test do the same.
  # The limit is 900 seconds so those runs finish. No row is dropped.
  # A cross build that runs its tests runs them under an emulator such
  # as qemu-user. ZERO_TIME_SCALE multiplies the row time budgets there.
  # qemu-user on x86_64 spent 1.71 s of thread CPU time on the s390x
  # seg1-1000000 row, against 0.21 s natively, both at -O0.
  zero_overwrite_env = {}
  if meson.is_cross_build() and meson.can_run_host_binaries()
    zero_overwrite_env = {'ZERO_TIME_SCALE': '10'}
  endif
  test(
    'zero-overwrite-test',
    zero_overwrite_test,
    env: zero_overwrite_env,
    timeout: 900,
  )
  # The long walks are a second native test.
  # The cross build keeps the short cases in zero-overwrite-test.
  if not meson.is_cross_build()
    test(
      'zero-overwrite-deep-test',
      zero_overwrite_test,
      env: {'ZERO_HEAVY': '1'},
    )
    # The long multi-segment diamonds and the far offsets are separate tests.
    test(
      'zero-overwrite-dia100k-test',
      zero_overwrite_test,
      env: {'ZERO_DIA': '100000'},
    )
    # These rows finish inside 30 seconds alone and run past that
    # when the sanitizer suite shares the machine.
    test(
      'zero-overwrite-dia1m-test',
      zero_overwrite_test,
      env: {'ZERO_DIA': '1000000'},
      timeout: 120,
    )
    test(
      'zero-overwrite-dia1m64-test',
      zero_overwrite_test,
      env: {'ZERO_DIA': '1000000-64k'},
      timeout: 120,
    )
    test(
      'zero-overwrite-off-test',
      zero_overwrite_test,
      env: {'ZERO_DIA': 'off'},
    )
    # Counts 1 through 4, every fan-out, depths 4000 and 12000.
    # Native only.
    # The cross job keeps zero-overwrite-test.
    test(
      'zero-overwrite-list-test',
      zero_overwrite_test,
      env: {'ZERO_LISTS': '1'},
    )
  endif

  setp_extent_test = executable(
    'setp-extent-test',
    'tests' / 'setp-extent-test.c',
    include_directories: include_directories(['lib', 'compiler']),
    dependencies: test_dependencies,
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )
  test('setp-extent-test', setp_extent_test)

  packed_header_write_test = executable(
    'packed-header-write-test',
    'tests' / 'packed-header-write-test.c',
    include_directories: include_directories(['lib', 'compiler']),
    dependencies: test_dependencies,
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )
  test('packed-header-write-test', packed_header_write_test)

  write_mem_odd_test = executable(
    'write-mem-odd-test',
    'tests' / 'write-mem-odd-test.c',
    include_directories: include_directories(['lib', 'compiler']),
    dependencies: test_dependencies,
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )
  test(
    'write-mem-odd-test',
    write_mem_odd_test,
    env: {'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'},
  )

  create_min_sz_test = executable(
    'create-min-sz-test',
    [
      'tests' / 'create-min-sz-test.cpp',
      'lib' / 'capn.c',
      'lib' / 'capn-malloc.c',
      'lib' / 'capn-stream.c',
    ],
    include_directories: include_directories(['lib']),
    dependencies: [gtest_dep, gtest_main_dep, thread_dep],
    c_args: common_c_args + ['-DCAPN_CREATE_MIN_SZ=512', '-DCAPN_TEST_INCLUDE'],
    cpp_args: common_cpp_args,
    install: false,
    implicit_include_directories: false,
  )
  test('create-min-sz-test', create_min_sz_test)

  # The vat tests read checked-in generated sources, so they must not sit
  # behind the `capnp` CLI: gating them on it would make the whole RPC
  # suite disappear on a runner without the compiler installed.
  rpc_schema_export_test = executable(
    'rpc-schema-export-test',
    'tests' / 'rpc-schema-export-test.c',
    dependencies: [libcapnp_dep],
    c_args: common_c_args,
    implicit_include_directories: false,
    install: false,
  )
  test('rpc-schema-export-test', rpc_schema_export_test)

  rpc_join_test = executable(
    'rpc-join-test',
    'tests' / 'rpc-join-test.cpp',
    include_directories: include_directories(['lib', 'tests', 'compiler']),
    dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
    cpp_args: common_cpp_args + [
      '-DCAPNP_SOURCE_ROOT="' + meson.project_source_root() + '"',
    ],
    implicit_include_directories: false,
    install: false,
  )
  test(
    'rpc-join-test',
    rpc_join_test,
    env: {'CAPNP_SOURCE_ROOT': meson.project_source_root()},
  )

  rpc_handoff_test = executable(
    'rpc-handoff-test',
    'tests' / 'rpc-handoff-test.cpp',
    include_directories: include_directories(['lib', 'tests', 'compiler']),
    dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
    cpp_args: common_cpp_args,
    implicit_include_directories: false,
    install: false,
  )
  test('rpc-handoff-test', rpc_handoff_test)

  rpc_client_test = executable(
    'rpc-client-test',
    'tests' / 'rpc-client-test.cpp',
    include_directories: include_directories(['lib', 'tests', 'compiler']),
    dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
    cpp_args: common_cpp_args,
    implicit_include_directories: false,
    install: false,
  )
  test('rpc-client-test', rpc_client_test)

  gate_r5_test = executable(
    'gate-r5-test',
    'tests' / 'gate-r5-test.cpp',
    include_directories: include_directories(['lib', 'tests', 'compiler']),
    dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
    cpp_args: common_cpp_args,
    implicit_include_directories: false,
    install: false,
  )
  test('gate-r5-test', gate_r5_test)

  text_parse_parity_test = executable(
    'text-parse-parity-test',
    'tests' / 'text-parse-parity-test.cpp',
    include_directories: include_directories(['lib', 'tests', 'compiler']),
    dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
    cpp_args: common_cpp_args,
    implicit_include_directories: false,
    install: false,
  )
  test('text-parse-parity-test', text_parse_parity_test)

  # Codegen runs `capnpc_codegen`, a build-machine plugin, so a cross
  # build never executes the target capnpc-c.
  capnp = find_program('capnp', native: true, required: false)
  have_host_capnp = capnp.found()
  # Guest tests exec this binary. On a cross build it is the host tool.
  capnp_host = capnp
  if meson.is_cross_build()
    host_capnp = find_program('capnp', native: false, required: false)
    if host_capnp.found()
      capnp_host = host_capnp
    endif
  endif
  wire_cli = []
  if have_host_capnp
    wire_cli = [
      '-DCAPNP_CLI="' + capnp_host.full_path() + '"',
      '-DCAPNP_SOURCE_ROOT="' + meson.project_source_root() + '"',
    ]
  endif
  wire_parity_test = executable(
    'wire-parity-test',
    'tests' / 'wire-parity-test.cpp',
    include_directories: include_directories(['lib', 'tests', 'compiler']),
    dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
    cpp_args: common_cpp_args + wire_cli,
    implicit_include_directories: false,
    install: false,
  )
  test(
    'wire-parity-test',
    wire_parity_test,
    env: capnp_host.found() ? {'CAPNP_CLI': capnp_host.full_path()} : {},
    timeout: 120,
  )

  posix_socket_test = executable(
    'posix-socket-test',
    'tests' / 'posix-socket-test.c',
    include_directories: include_directories(['interop']),
    c_args: ['-D_POSIX_C_SOURCE=200809L'],
    implicit_include_directories: false,
    install: false,
  )
  test('posix-socket-test', posix_socket_test)
  test(
    'posix-socket-check',
    find_program('sh'),
    args: [
      meson.project_source_root() / 'tests' / 'posix-socket-check.sh',
      cc.cmd_array()[-1],
      meson.project_source_root(),
    ],
  )
  wrapper_bash = find_program('bash', native: true, required: false)
  wrapper_python = find_program('python3', native: true, required: false)
  if wrapper_bash.found() and wrapper_python.found()
    test(
      'interop-wrapper-check',
      wrapper_bash,
      args: [
        meson.project_source_root() / 'tests' / 'interop-wrapper-check.sh',
        meson.project_source_root(),
      ],
    )
  endif

  frame_le_test = executable(
    'frame-le-test',
    'tests' / 'frame-le-test.c',
    include_directories: include_directories(['interop']),
    c_args: [
      '-DRPC_CLIENT_SOURCE="' + meson.project_source_root() / 'interop' / 'rpc_client.c' + '"',
      '-DTAIL_CLIENT_SOURCE="' + meson.project_source_root() / 'interop' / 'tail_client.c' + '"',
    ],
    implicit_include_directories: false,
    install: false,
  )
  test('frame-le-test', frame_le_test)

  # Each interop client's own read_frame, against frame headers whose
  # segment sizes wrap a 32-bit or a size_t sum.
  foreach client : [
    ['rpc', 'rpc_client.c', ['compiler' / 'adder.capnp.c']],
    ['tail', 'tail_client.c', []],
    ['release', 'release_client.c', ['compiler' / 'adder.capnp.c']],
  ]
    frame_read_test = executable(
      'frame-read-' + client[0] + '-test',
      ['tests' / 'frame-read-test.c'] + client[2],
      include_directories: include_directories(['lib', 'compiler', 'interop']),
      dependencies: [libcapnp_dep],
      c_args: [
        '-D_POSIX_C_SOURCE=200809L',
        '-DCLIENT_SOURCE="' + meson.project_source_root() / 'interop' / client[1] + '"',
      ],
      implicit_include_directories: false,
      install: false,
    )
    test('frame-read-' + client[0] + '-test', frame_read_test)
  endforeach

  spell_finish_test = executable(
    'spell-finish-test',
    'tests' / 'spell-finish-test.c',
    c_args: ['-DSOURCE_FILE="' + meson.project_source_root() / 'lib' / 'capn-rpc.c' + '"'],
    implicit_include_directories: false,
    install: false,
  )
  test('spell-finish-test', spell_finish_test)

  # The struct layout grew, so the shared object name moved with it.
  # ELF uses readelf. Mach-O uses otool -D. Neither format exits 77.
  test(
    'soname',
    find_program('sh', native: true),
    args: [
      meson.project_source_root() / 'scripts' / 'check-soname.sh',
      libcapnp_c.full_path(),
    ],
  )
  test(
    'soname-parse',
    find_program('sh', native: true),
    args: [
      meson.project_source_root() / 'scripts' / 'check-soname-parse.sh',
    ],
  )

  if have_host_capnp
    test(
      'regen-generated',
      find_program('bash', native: true),
      args: [
        meson.project_source_root() / 'scripts' / 'regen-generated.sh',
        '--check',
        capnpc_codegen.full_path(),
      ],
      workdir: meson.project_source_root(),
    )

    # The brand samples build with the compilers this build uses, and
    # link the sanitizer runtime the library expects.
    brand_san = ''
    if get_option('b_sanitize') != 'none' and not meson.is_cross_build()
      brand_san = '-fsanitize=' + get_option('b_sanitize')
    endif
    # A target argument, unlike its path, marks a test as running guest
    # code, and meson then exports `MESON_EXE_WRAPPER` to the script.
    brand_env = {
      'CC': cc.cmd_array()[-1],
      'CXX': meson.get_compiler('cpp').cmd_array()[-1],
      'SAN_FLAGS': brand_san,
    }
    test(
      'brand-import',
      find_program('bash', native: true),
      args: [
        meson.project_source_root() / 'tests' / 'brand-import.sh',
        capnp.full_path(),
        capnpc_codegen.full_path(),
        meson.project_source_root(),
        libcapnp_c,
      ],
      env: brand_env,
    )

    test(
      'brand-clash',
      find_program('bash', native: true),
      args: [
        meson.project_source_root() / 'tests' / 'brand-clash.sh',
        capnp.full_path(),
        capnpc_codegen.full_path(),
        meson.project_source_root(),
        libcapnp_c,
      ],
      env: brand_env,
    )

    test(
      'cgr-validate',
      find_program('sh', native: true),
      args: [
        meson.project_source_root() / 'tests' / 'cgr-validate-check.sh',
        meson.project_source_root(),
        capnp.full_path(),
        capnpc_codegen.full_path(),
      ],
      depends: [capnpc_codegen],
      timeout: 120,
    )

    codec_c_args = common_c_args + ['-D_POSIX_C_SOURCE=200809L']

    read_defaults_gen = custom_target(
      'read-defaults-capnp',
      input: 'tests' / 'read-defaults.capnp',
      output: ['read-defaults.capnp.c', 'read-defaults.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )
    read_defaults_test = executable(
      'read-defaults-test',
      ['tests' / 'read-defaults-test.cpp', read_defaults_gen],
      include_directories: include_directories(['lib', 'tests', 'compiler']),
      dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
      cpp_args: common_cpp_args,
      install: false,
    )
    test('read-defaults-test', read_defaults_test)

    test(
      'stream-schema',
      find_program('sh', native: true),
      args: [meson.project_source_root() / 'scripts' / 'check-stream-schema.sh'],
    )
    test(
      'rpc-listen-wait',
      find_program('bash', native: true),
      args: [meson.project_source_root() / 'scripts' / 'check-rpc-listen-wait.sh'],
      timeout: 30,
    )
    test(
      'const-name',
      find_program('sh', native: true),
      args: [meson.project_source_root() / 'scripts' / 'check-const-name.sh'],
    )

    # Official `capnp` CLI interop. Skip these tests only when the
    # binary is missing (this branch is not taken). Do not GTEST_SKIP
    # when meson found capnp.
    # Schemas compiled with $C.reflect, for the reflection, text and JSON
    # tests that compare capn-dyn output with the official tool.
    reflect_gen = custom_target(
      'reflect-capnp',
      input: ['tests' / 'reflect.capnp', 'tests' / 'reflect-other.capnp',
              'tests' / 'jsonann.capnp'],
      output: [
        'reflect.capnp.c', 'reflect.capnp.h',
        'reflect-other.capnp.c', 'reflect-other.capnp.h',
        'jsonann.capnp.c', 'jsonann.capnp.h',
      ],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )

    cli_interop_test = executable(
      'capnp-cli-interop-test',
      [
        'tests' / 'capnp-cli-interop-test.cpp',
        'tests' / 'reflect-test.cpp',
        'tests' / 'json-ann-test.cpp',
        'tests' / 'json-parity-test.cpp',
        'tests' / 'brand-test.cpp',
        'tests' / 'list-read-parity-cli-test.cpp',
        'tests' / 'addressbook.capnp.c',
        'compiler' / 'test.capnp.c',
        reflect_gen,
      ],
      include_directories: include_directories(['.', 'lib', 'tests', 'compiler']),
      dependencies: [libcapnp_in_test, gtest_dep, gtest_main_dep, thread_dep],
      cpp_args: common_cpp_args + [
        '-DCAPNP_CLI="' + capnp_host.full_path() + '"',
        '-DCAPNP_SOURCE_ROOT="' + meson.project_source_root() + '"',
      ],
      install: false,
      implicit_include_directories: false,
    )
    # Address and undefined sanitizers take 34 seconds for this binary.
    test(
      'capnp-cli-interop-test',
      cli_interop_test,
      env: {
        'CAPNP_CLI': capnp_host.full_path(),
        'CAPNP_SOURCE_ROOT': meson.project_source_root(),
      },
      timeout: 120,
    )
    if get_option('b_sanitize') == 'none'
      json_oom_preload = shared_library(
        'json-oom-preload',
        'tests' / 'json-oom-preload.c',
        c_args: ['-fPIC'],
        link_args: ['-ldl'],
        install: false,
        implicit_include_directories: false,
      )
      json_oom_test = executable(
        'json-oom-test',
        'tests' / 'json-oom-test.c',
        include_directories: include_directories(['.', 'lib', 'compiler']),
        dependencies: [libcapnp_dep],
        c_args: common_c_args,
        link_args: ['-ldl'],
        install: false,
        implicit_include_directories: false,
      )
      test(
        'json-oom',
        json_oom_test,
        # Linux reads LD_PRELOAD. macOS reads DYLD_INSERT_LIBRARIES, and
        # the preload's __DATA,__interpose table replaces malloc there.
        env: {
          'LD_PRELOAD': json_oom_preload.full_path(),
          'DYLD_INSERT_LIBRARIES': json_oom_preload.full_path(),
        },
        depends: [json_oom_preload],
      )
      json_stack_test = executable(
        'json-stack-test',
        'tests' / 'json-stack-test.c',
        include_directories: include_directories(['.', 'lib', 'compiler']),
        dependencies: [libcapnp_dep, thread_dep],
        c_args: common_c_args,
        install: false,
        implicit_include_directories: false,
      )
      test('json-stack', json_stack_test)
      json_peak_test = executable(
        'json-peak-test',
        'tests' / 'json-peak-test.c',
        include_directories: include_directories(['.', 'lib', 'compiler']),
        dependencies: [libcapnp_in_test],
        c_args: common_c_args,
        link_args: ['-ldl'],
        install: false,
        implicit_include_directories: false,
      )
      test('json-peak', json_peak_test)
    endif
    test(
      'json-dup-gen',
      find_program('sh', native: true),
      args: [
        meson.project_source_root() / 'scripts' / 'check-json-dup-gen.sh',
        capnp_host.full_path(),
        capnpc_codegen.full_path(),
      ],
      timeout: 180,
    )
    test(
      'json-arena-pages',
      find_program('sh', native: true),
      args: [
        meson.project_source_root() / 'scripts' / 'check-json-arena.sh',
        capnp_host.full_path(),
        capnpc_codegen.full_path(),
      ],
      # The watcher is preloaded into capnpc_codegen, which a cross
      # build compiles for the build machine.
      env: {'CC': meson.get_compiler('c', native: true).cmd_array()[-1]},
      timeout: 180,
    )


    # --- live-peer RPC interop: this vat against capnp-C++ -----------
    #
    # Byte equality against our own encoders says nothing about whether
    # the reference implementation will talk to us, so this bootstraps a
    # real EzRpcServer and calls it.
    cpp_ok = add_languages('cpp', required: false, native: false)
    # C++ peers link the build-machine capnp-rpc. A cross build
    # compiles them with the build compiler, and skips them without one.
    peer_native = false
    if meson.is_cross_build()
      peer_native = add_languages('cpp', native: true, required: false)
      cpp_ok = cpp_ok and peer_native
    endif
    capnp_rpc_dep = dependency('capnp-rpc', native: true, required: false)
    capnpc_cpp = find_program('capnpc-c++', native: true, required: false)
    bash = find_program('bash', native: true, required: false)

    if cpp_ok and capnp_rpc_dep.found() and capnpc_cpp.found() and bash.found()
      adder_cpp = custom_target(
        'adder-capnp-cpp',
        input: 'compiler' / 'adder.capnp',
        output: ['adder.capnp.c++', 'adder.capnp.h'],
        command: [
          capnp, 'compile',
          '--src-prefix=' + meson.current_source_dir() / 'compiler',
          '-I', meson.current_source_dir() / 'compiler',
          '-o' + capnpc_cpp.full_path() + ':@OUTDIR@',
          '@INPUT@',
        ],
      )

      # The generated adder.capnp.h lands in the build directory, so this
      # target keeps the implicit include dirs the others drop.
      rpc_peer_server = executable(
        'rpc_peer_server',
        ['interop' / 'rpc_peer_server.c++', adder_cpp],
        dependencies: capnp_rpc_dep,
        override_options: ['cpp_std=c++17'],
        native: peer_native,
      )

      # The C bindings are checked in beside the other generated schema
      # code, as elsewhere in this repo; regenerate with capnpc-c after
      # changing compiler/adder.capnp.
      rpc_client_c = executable(
        'rpc_client_c',
        ['interop' / 'rpc_client.c', 'compiler' / 'adder.capnp.c'],
        include_directories: include_directories(['lib', 'compiler']),
        dependencies: [libcapnp_dep],
        # usleep is POSIX, and -std=c99 hides it without this.
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )
      frame_wrap_test = executable(
        'frame-wrap-test',
        'interop' / 'frame_wrap_test.c',
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )
      test('frame-wrap', frame_wrap_test, args: [rpc_client_c.full_path()],
           depends: [rpc_client_c], timeout: 10)

      rpc_server_c = executable(
        'rpc_server_c',
        ['interop' / 'rpc_server.c', 'compiler' / 'adder.capnp.c'],
        include_directories: include_directories(['lib', 'compiler']),
        dependencies: [libcapnp_dep],
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )
      rpc_peer_client = executable(
        'rpc_peer_client',
        ['interop' / 'rpc_peer_client.c++', adder_cpp],
        dependencies: capnp_rpc_dep,
        override_options: ['cpp_std=c++17'],
        native: peer_native,
      )

      # Targets in args give the script `MESON_EXE_WRAPPER`, as for the
      # brand tests.
      test(
        'rpc_interop_cpp',
        bash,
        args: [
          meson.current_source_dir() / 'interop' / 'run_rpc_interop.sh',
          rpc_peer_server,
          rpc_client_c,
          rpc_server_c,
          rpc_peer_client,
        ],
        depends: [rpc_peer_server, rpc_client_c, rpc_server_c, rpc_peer_client],
        timeout: 60,
      )

      rpc_promise_server = executable(
        'rpc_promise_server',
        ['interop' / 'rpc_promise_server.c', 'compiler' / 'adder.capnp.c'],
        include_directories: include_directories(['lib', 'compiler']),
        dependencies: [libcapnp_dep],
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )

      test(
        'rpc_interop_cpp_promise',
        bash,
        args: [
          meson.current_source_dir() / 'interop' / 'run_rpc_promise.sh',
          rpc_promise_server,
          rpc_peer_server,
        ],
        depends: [rpc_promise_server, rpc_peer_server],
        timeout: 60,
      )

      tail_cpp = custom_target(
        'tail-capnp-cpp',
        input: 'interop' / 'tail.capnp',
        output: ['tail.capnp.c++', 'tail.capnp.h'],
        command: [
          capnp, 'compile',
          '--src-prefix=' + meson.current_source_dir() / 'interop',
          '-o' + capnpc_cpp.full_path() + ':@OUTDIR@',
          '@INPUT@',
        ],
      )
      tail_server = executable(
        'tail_server',
        ['interop' / 'tail_server.c++', tail_cpp],
        dependencies: capnp_rpc_dep,
        override_options: ['cpp_std=c++17'],
        native: peer_native,
      )
      tail_client = executable(
        'tail_client',
        'interop' / 'tail_client.c',
        include_directories: include_directories(['lib', 'compiler']),
        dependencies: [libcapnp_dep],
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )
      test(
        'rpc_tail_cpp',
        bash,
        args: [
          meson.current_source_dir() / 'interop' / 'run_rpc_interop.sh',
          tail_server,
          tail_client,
        ],
        depends: [tail_server, tail_client],
        timeout: 60,
      )

      reflect_cpp = custom_target(
        'mirror-capnp-cpp',
        input: 'interop' / 'mirror.capnp',
        output: ['mirror.capnp.c++', 'mirror.capnp.h'],
        command: [
          capnp, 'compile',
          '-I', meson.current_source_dir() / 'compiler',
          '--src-prefix=' + meson.current_source_dir() / 'interop',
          '-o' + capnpc_cpp.full_path() + ':@OUTDIR@',
          '@INPUT@',
        ],
      )
      reflect_server = executable(
        'reflect_server',
        'interop' / 'reflect_server.c',
        include_directories: include_directories(['lib', 'compiler', 'interop']),
        dependencies: [libcapnp_dep],
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )
      reflect_client = executable(
        'reflect_client',
        ['interop' / 'reflect_client.c++', reflect_cpp],
        dependencies: capnp_rpc_dep,
        override_options: ['cpp_std=c++17'],
        native: peer_native,
      )
      test(
        'rpc_reflect_cpp',
        bash,
        args: [
          meson.current_source_dir() / 'interop' / 'run_rpc_interop.sh',
          reflect_server,
          reflect_client,
        ],
        depends: [reflect_server, reflect_client],
        timeout: 60,
      )

      # rpc.c++ keeps a returned cap alive until its caller lets go, so
      # a live count shows which caps a Finish or Release dropped.
      release_server = executable(
        'release_server',
        ['interop' / 'release_server.c++', adder_cpp],
        dependencies: capnp_rpc_dep,
        override_options: ['cpp_std=c++17'],
        native: peer_native,
      )
      release_client = executable(
        'release_client',
        ['interop' / 'release_client.c', 'compiler' / 'adder.capnp.c'],
        include_directories: include_directories(['lib', 'compiler']),
        dependencies: [libcapnp_dep],
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )
      test(
        'rpc_release_cpp',
        bash,
        args: [
          meson.current_source_dir() / 'interop' / 'run_rpc_interop.sh',
          release_server,
          release_client,
        ],
        depends: [release_server, release_client],
        timeout: 60,
      )
      release_c_server = executable(
        'release_c_server',
        ['interop' / 'release_c_server.c', 'compiler' / 'adder.capnp.c'],
        include_directories: include_directories(['lib', 'compiler']),
        dependencies: [libcapnp_dep],
        c_args: ['-D_POSIX_C_SOURCE=200809L'],
        implicit_include_directories: false,
      )
      test(
        'rpc_release_cpp_finish',
        bash,
        args: [
          meson.current_source_dir() / 'interop' / 'run_rpc_promise.sh',
          release_c_server,
          release_server,
        ],
        depends: [release_c_server, release_server],
        timeout: 60,
      )
    else
      message('interop/rpc: skipped (needs a C++ toolchain, capnp-rpc, and the capnp tools).')
    endif

    # An imported struct whose nested constant is unused still has that
    # constant in the schema. The request omits it. The compiler must
    # accept the file.
    nested_holder_gen = custom_target(
      'nested-const-capnp',
      input: 'tests' / 'nested-const.capnp',
      output: ['nested-const.capnp.c', 'nested-const.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'tests',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )
    # Compile the importer by itself. The imported nested constant is
    # not in the request. Passing both files hides that.
    nested_const_gen = custom_target(
      'uses-nested-capnp',
      input: 'tests' / 'uses-nested.capnp',
      output: ['uses-nested.capnp.c', 'uses-nested.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'tests',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen, nested_holder_gen],
    )
    nested_const_test = executable(
      'nested-const-test',
      'tests' / 'nested-const-test.c',
      nested_const_gen,
      nested_holder_gen,
      include_directories: include_directories(['lib', 'compiler']),
      dependencies: [libcapnp_dep],
    )
    test('nested-const', nested_const_test)

    ptr_const_gen = custom_target(
      'ptr-const-capnp',
      input: 'tests' / 'ptr-const.capnp',
      output: ['ptr-const.capnp.c', 'ptr-const.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )
    ptr_const_test = executable(
      'ptr-const-test',
      'tests' / 'ptr-const-test.c',
      ptr_const_gen,
      c_args: cc.get_supported_arguments(
        ['-Wextra', '-Werror=missing-field-initializers']),
      include_directories: include_directories(['lib', 'compiler']),
      dependencies: [libcapnp_dep],
    )
    test('ptr-const', ptr_const_test)

    codec_roundtrip_gen = custom_target(
      'codec-roundtrip-capnp',
      input: 'tests' / 'codec-roundtrip.capnp',
      output: ['codec-roundtrip.capnp.c', 'codec-roundtrip.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )

    codec_roundtrip_test = executable(
      'codec-roundtrip-test',
      'tests' / 'codec-roundtrip-test.cpp',
      codec_roundtrip_gen,
      include_directories: include_directories(['lib', 'tests', 'compiler']),
      dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
      c_args: codec_c_args + ['-include', meson.current_source_dir() / 'tests' / 'codec-roundtrip.h'],
      cpp_args: common_cpp_args,
      install: false,
    )
    test('codec-roundtrip-test', codec_roundtrip_test)

    rpcstubs_gen = custom_target(
      'rpcstubs-capnp',
      input: 'tests' / 'rpcstubs.capnp',
      output: ['rpcstubs.capnp.c', 'rpcstubs.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )

    rpcstubs_test = executable(
      'rpcstubs-test',
      'tests' / 'rpcstubs-test.cpp',
      rpcstubs_gen,
      include_directories: include_directories(['lib', 'tests', 'compiler']),
      dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
      c_args: codec_c_args,
      cpp_args: common_cpp_args,
      install: false,
    )
    test('rpcstubs-test', rpcstubs_test)

    group_in_union_gen = custom_target(
      'group-in-union-capnp',
      input: 'tests' / 'group-in-union.capnp',
      output: ['group-in-union.capnp.c', 'group-in-union.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )

    group_in_union_test = executable(
      'group-in-union-test',
      'tests' / 'group-in-union-test.cpp',
      group_in_union_gen,
      include_directories: include_directories(['lib', 'tests', 'compiler']),
      dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
      c_args: codec_c_args + ['-include', meson.current_source_dir() / 'tests' / 'group-in-union.h'],
      cpp_args: common_cpp_args,
      install: false,
    )
    test('group-in-union-test', group_in_union_test)

    union_pointer_has_gen = custom_target(
      'union-pointer-has-capnp',
      input: 'tests' / 'union-pointer-has.capnp',
      output: ['union-pointer-has.capnp.c', 'union-pointer-has.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )

    union_pointer_has_test = executable(
      'union-pointer-has-test',
      'tests' / 'union-pointer-has-test.cpp',
      union_pointer_has_gen,
      include_directories: include_directories(['lib', 'tests', 'compiler']),
      dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
      cpp_args: common_cpp_args,
      install: false,
    )
    test('union-pointer-has-test', union_pointer_has_test)

    list_decode_srcdest_gen = custom_target(
      'list-decode-srcdest-capnp',
      input: 'tests' / 'list-decode-srcdest.capnp',
      output: ['list-decode-srcdest.capnp.c', 'list-decode-srcdest.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )

    list_decode_srcdest_test = executable(
      'list-decode-srcdest-test',
      'tests' / 'list-decode-srcdest-test.cpp',
      list_decode_srcdest_gen,
      include_directories: include_directories(['lib', 'tests', 'compiler']),
      dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
      c_args: codec_c_args + ['-include', meson.current_source_dir() / 'tests' / 'list-decode-srcdest.h'],
      cpp_args: common_cpp_args,
      install: false,
    )
    test('list-decode-srcdest-test', list_decode_srcdest_test)

    interface_field_gen = custom_target(
      'interface-field-capnp',
      input: 'tests' / 'interface-field.capnp',
      output: ['interface-field.capnp.c', 'interface-field.capnp.h'],
      command: [
        capnp, 'compile',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '-I', meson.current_source_dir() / 'compiler',
        '--src-prefix', meson.current_source_dir() / 'tests',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )

    interface_field_test = executable(
      'interface-field-test',
      'tests' / 'interface-field-test.cpp',
      interface_field_gen,
      include_directories: include_directories(['lib', 'tests', 'compiler']),
      dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
      c_args: codec_c_args,
      cpp_args: common_cpp_args,
      install: false,
    )
    test('interface-field-test', interface_field_test)

    foreach t : ['data-codec', 'empty-list', 'null-text']
      gen = custom_target(
        t + '-capnp',
        input: 'tests' / (t + '.capnp'),
        output: [t + '.capnp.c', t + '.capnp.h'],
        command: [
          capnp, 'compile',
          '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
          '-I', meson.current_source_dir() / 'compiler',
          '--src-prefix', meson.current_source_dir() / 'tests',
          '@INPUT@',
        ],
        depends: [capnpc_codegen],
      )
      t_exe = executable(
        t + '-test',
        'tests' / (t + '-test.cpp'),
        gen,
        include_directories: include_directories(['lib', 'tests', 'compiler']),
        dependencies: [libcapnp_dep, gtest_dep, gtest_main_dep, thread_dep],
        c_args: codec_c_args + ['-include', meson.current_source_dir() / 'tests' / (t + '.h')],
        cpp_args: common_cpp_args,
        install: false,
      )
      test(t + '-test', t_exe)
    endforeach
  endif
  endif

  # Programs from the user guide. They link the runtime and the
  # checked-in generated sources the pages cite.
  doc_inc = include_directories(['lib', 'compiler', 'tests'])
  doc_dep = [libcapnp_dep]
  doc_quick = executable(
    'doc-quickstart',
    'examples' / 'quickstart' / 'main.c',
    'tests' / 'addressbook.capnp.c',
    include_directories: doc_inc,
    dependencies: doc_dep,
    install: false,
  )
  test('doc-quickstart', doc_quick)

  foreach name : ['packed', 'canonical', 'limits']
    doc_exe = executable(
      'doc-' + name,
      'examples' / 'doc' / (name + '.c'),
      'tests' / 'addressbook.capnp.c',
      include_directories: doc_inc,
      dependencies: doc_dep,
      install: false,
    )
    test('doc-' + name, doc_exe)
  endforeach

  foreach name : ['empty', 'multiseg', 'rpc-call']
    doc_exe = executable(
      'doc-' + name,
      'examples' / 'doc' / (name + '.c'),
      include_directories: doc_inc,
      dependencies: doc_dep,
      install: false,
    )
    test('doc-' + name, doc_exe)
  endforeach

  doc_defaults = executable(
    'doc-defaults',
    'examples' / 'doc' / 'defaults.c',
    'tests' / 'codegen-defaults.capnp.c',
    include_directories: doc_inc,
    dependencies: doc_dep,
    install: false,
  )
  test('doc-defaults', doc_defaults)

  doc_groups = executable(
    'doc-groups',
    'examples' / 'doc' / 'groups.c',
    'compiler' / 'test.capnp.c',
    include_directories: doc_inc,
    dependencies: doc_dep,
    install: false,
  )
  test('doc-groups', doc_groups)

  capnp_doc = find_program('capnp', native: true, required: false)
  if capnp_doc.found()
    note_gen = custom_target(
      'doc-note-capnp',
      input: 'examples' / 'doc' / 'note.capnp',
      output: ['note.capnp.c', 'note.capnp.h'],
      command: [
        capnp_doc, 'compile',
        '--src-prefix', meson.current_source_dir() / 'examples' / 'doc',
        '-I', meson.current_source_dir() / 'compiler',
        '-o', capnpc_codegen.full_path() + ':' + '@OUTDIR@',
        '@INPUT@',
      ],
      depends: [capnpc_codegen],
    )
    doc_reflect = executable(
      'doc-reflect',
      'examples' / 'doc' / 'reflect.c',
      note_gen,
      include_directories: doc_inc,
      dependencies: doc_dep,
      install: false,
    )
    test('doc-reflect', doc_reflect)
  endif

  test(
    'doc-api-names',
    find_program('python3', native: true),
    args: [meson.project_source_root() / 'scripts' / 'check-api-docs.py'],
  )
endif

if get_option('fuzz')
  fuzz_inc = include_directories(['lib', 'tests', 'compiler'])
  fuzz_reader = executable(
    'fuzz-reader',
    'fuzz' / 'read_message.c',
    include_directories: fuzz_inc,
    dependencies: [libcapnp_dep],
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )
  # read_mem.c uses lstat; strict c99 hides POSIX declarations.
  fuzz_mem = executable(
    'fuzz-mem',
    ['fuzz' / 'read_mem.c', 'tests' / 'addressbook.capnp.c'],
    include_directories: fuzz_inc,
    dependencies: [libcapnp_dep],
    c_args: common_c_args,
    override_options: ['c_std=gnu99'],
    install: false,
    implicit_include_directories: false,
  )
  fuzz_fp = executable(
    'fuzz-fp',
    ['fuzz' / 'read_fp.c', 'tests' / 'addressbook.capnp.c'],
    include_directories: fuzz_inc,
    dependencies: [libcapnp_dep],
    c_args: common_c_args,
    override_options: ['c_std=gnu99'],
    install: false,
    implicit_include_directories: false,
  )
  fuzz_rpc = executable(
    'fuzz-rpc-frame',
    'fuzz' / 'rpc_frame.c',
    include_directories: fuzz_inc,
    dependencies: [libcapnp_dep],
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )
  fuzz_dyn = executable(
    'fuzz-dyn-text',
    'fuzz' / 'dyn_text.c',
    include_directories: fuzz_inc,
    dependencies: [libcapnp_dep],
    c_args: common_c_args,
    install: false,
    implicit_include_directories: false,
  )

  # One-shot smoke on the seed corpus. Prefer a freshly encoded Person.bin
  # when capnp is on PATH (same as the autotools fuzz/in/Person.bin rule);
  # otherwise use the checked-in seed. Not unbounded AFL.
  fs = import('fs')
  fuzz_seed = meson.project_source_root() / 'fuzz' / 'in' / 'Person.bin'
  capnp_fuzz = find_program('capnp', native: true, required: false)
  sh = find_program('sh', native: true, required: false)
  if capnp_fuzz.found() and sh.found()
    fuzz_person_bin = custom_target(
      'fuzz-person-bin',
      input: files('fuzz' / 'Person.txt'),
      output: 'Person.bin',
      command: [
        sh,
        '-c',
        '"$1" encode -I "$2" "$3" Person < "$4" > "$5"',
        '--',
        capnp_fuzz.full_path(),
        meson.project_source_root() / 'compiler',
        meson.project_source_root() / 'tests' / 'addressbook.capnp',
        '@INPUT@',
        '@OUTPUT@',
      ],
    )
    test('fuzz-mem-smoke', fuzz_mem, args: [fuzz_person_bin])
    test('fuzz-fp-smoke', fuzz_fp, args: [fuzz_person_bin])
    test('fuzz-reader-smoke', fuzz_reader, args: [fuzz_person_bin])
    test('fuzz-rpc-frame-smoke', fuzz_rpc,
         args: [meson.project_source_root() / 'tests' / 'fixtures' / 'rpc-accept.bin'])
  elif fs.exists(fuzz_seed)
    test('fuzz-mem-smoke', fuzz_mem, args: [fuzz_seed])
    test('fuzz-fp-smoke', fuzz_fp, args: [fuzz_seed])
    test('fuzz-reader-smoke', fuzz_reader, args: [fuzz_seed])
    test('fuzz-rpc-frame-smoke', fuzz_rpc,
         args: [meson.project_source_root() / 'tests' / 'fixtures' / 'rpc-accept.bin'])
  endif
  if sh.found()
    smoke = meson.project_source_root() / 'scripts' / 'fuzz-smoke.sh'
    person = meson.project_source_root() / 'fuzz' / 'in' / 'Person.bin'
    cap_frame = meson.project_source_root() / 'fuzz' / 'in' / 'cap-index-frame.bin'
    dyn16 = meson.project_source_root() / 'fuzz' / 'in' / 'dyn-cap-16.bin'
    rpc_fix = meson.project_source_root() / 'tests' / 'fixtures' / 'rpc-accept.bin'
    huge_table = meson.project_source_root() / 'fuzz' / 'in' / 'huge-segment-table.bin'
    many_segs = meson.project_source_root() / 'fuzz' / 'in' / 'many-segments.bin'
    test('fuzz-reader-60s', sh,
         args: [smoke, '60', fuzz_reader, '--mutate', '3016077', '60', person, cap_frame, dyn16, huge_table, many_segs],
         timeout: 120)
    test('fuzz-mem-60s', sh,
         args: [smoke, '60', fuzz_mem, '--mutate', '3016077', '60', person, huge_table, many_segs],
         timeout: 120)
    test('fuzz-fp-60s', sh,
         args: [smoke, '60', fuzz_fp, '--mutate', '3016077', '60', person, huge_table, many_segs],
         timeout: 120)
    test('fuzz-rpc-60s', sh,
         args: [smoke, '60', fuzz_rpc, '--mutate', '3016077', '60', cap_frame, rpc_fix],
         timeout: 120)
    test('fuzz-dyn-60s', sh,
         args: [smoke, '60', fuzz_dyn, '--mutate', '3016077', '60', dyn16, cap_frame],
         timeout: 120)
  endif
endif
