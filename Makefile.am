ACLOCAL_AMFLAGS = -I m4
AUTOMAKE_OPTIONS = foreign subdir-objects

lib_LTLIBRARIES =
bin_PROGRAMS =
check_PROGRAMS =
EXTRA_DIST =
noinst_HEADERS =
include_HEADERS =


EXTRA_DIST += README.md KERNEL.md CMakeLists.txt CHANGELOG.md MAINTAINING.md SECURITY.md COPYING \
	VERSION.txt meson.build meson_options.txt subprojects/gtest.wrap \
	cmake/c_capnprotoConfig.cmake.in cmake/consumer_smoke/CMakeLists.txt \
	cmake/consumer_smoke/smoke.c
EXTRA_DIST += \
	examples/kernel/GNUmakefile \
	examples/kernel/Kbuild \
	examples/kernel/main.c \
	examples/kernel/runtime.c

EXTRA_DIST += c-capnproto.pc.in
pkgconfigdir = $(libdir)/pkgconfig
pkgconfig_DATA = c-capnproto.pc

EXTRA_DIST += compiler/c.capnp compiler/capnp/stream.capnp
capnp_DATA = compiler/c.capnp
AM_CPPFLAGS = \
	-I${srcdir}/compiler \
	-I${srcdir}/lib

lib_LTLIBRARIES += libcapnp_c.la
libcapnp_c_la_LDFLAGS = -version-info 2:0:0
libcapnp_c_la_CPPFLAGS = $(AM_CPPFLAGS) -DCAPNP_C_BUILDING
libcapnp_c_la_SOURCES = \
	lib/capn-malloc.c \
	lib/capn-stream.c \
	lib/capn.c \
	lib/capn-rpc.c \
	lib/capn-rpc-schema.c \
	lib/capn-rpc-threeparty-schema.c
# capn.c includes capn-dyn.c. capn-dyn.c includes capn-json-plain.inc.
EXTRA_DIST += \
	lib/capn-list.inc \
	lib/capn-dyn.c \
	lib/capn-json-plain.inc \
	scripts/check-json-arena.sh \
	scripts/check-json-dup-gen.sh \
	compiler/rpc.capnp.c \
	compiler/rpc-threeparty.capnp.c

bin_PROGRAMS += capnpc-c
capnpc_c_SOURCES = \
	compiler/capnpc-c.c \
	compiler/codecgen.c \
	compiler/reflectgen.c \
	compiler/schema.capnp.c \
	compiler/str.c
capnpc_c_LDADD = libcapnp_c.la
include_HEADERS += \
	lib/capnp_c.h \
	lib/capn-rpc.h \
	lib/capn-dyn.h \
	compiler/c.capnp.h \
	compiler/rpc.capnp.h \
	compiler/rpc-threeparty.capnp.h

noinst_HEADERS += \
	lib/capnp_priv.h \
	compiler/str.h \
	compiler/codecgen.h \
	compiler/reflectgen.h \
	compiler/schema.capnp.h \
	compiler/c++.capnp.h \
	compiler/rpc.capnp.h \
	compiler/rpc-threeparty.capnp.h

# Don't try to generate any *.capnp files. Otherwise make wants to compile them
# from *.capnp.c and fails.
%.capnp: ;

# googletest is optional. @gtest_dist_subdirs@ is set only when the
# suite is configured, so automake does not require the directory.
DIST_SUBDIRS = @gtest_dist_subdirs@

if WITH_GTEST
# A release tarball has no submodule, so use the system library there.
# An in-tree checkout keeps building the bundled copy.
if BUNDLED_GTEST
GTEST_LDADD = gtest/googletest/lib/libgtest.la
gtest/googletest/lib/libgtest.la:
	make -C gtest/googletest lib/libgtest.la
GTEST_CPPFLAGS = -I${srcdir}/gtest/googletest/include
# gtest distributes fused sources and rebuilds them in the source tree.
# Create any missing files, then write a marker that is not older than
# those inputs so the rebuild does not run. A read-only distcheck tree
# already contains the files, so this only writes the marker.
BUILT_SOURCES = gtest-fused-prepare
DISTCLEANFILES = gtest/googletest/fused-gtest
gtest-fused-prepare:
	@if test ! -f $(srcdir)/gtest/googletest/fused-src/gtest/gtest-all.cc \
	    || test ! -f $(srcdir)/gtest/googletest/fused-src/gtest/gtest.h \
	    || test ! -f $(srcdir)/gtest/googletest/fused-src/gtest/gtest_main.cc; then \
	  $(MKDIR_P) $(srcdir)/gtest/googletest/fused-src && \
	  python3 $(srcdir)/gtest/googletest/scripts/fuse_gtest_files.py $(srcdir)/gtest/googletest/fused-src && \
	  cp -f $(srcdir)/gtest/googletest/src/gtest_main.cc $(srcdir)/gtest/googletest/fused-src/gtest/; \
	fi
	@$(MKDIR_P) gtest/googletest
	@touch -r $(srcdir)/gtest/googletest/fused-src/gtest/gtest-all.cc gtest/googletest/fused-gtest
else
GTEST_LDADD = -lgtest
GTEST_CPPFLAGS =
endif

# Tests
check_PROGRAMS += \
	capn-test \
	rpc-schema-export-test
rpc_schema_export_test_SOURCES = tests/rpc-schema-export-test.c
rpc_schema_export_test_LDADD = libcapnp_c.la
capn_test_SOURCES = \
	tests/capn-test.cpp \
	tests/capn-stream-test.cpp \
	tests/example-test.cpp \
	tests/fortran-golden-test.cpp \
	tests/extraheader-test.cpp \
	tests/fieldgetset-test.cpp \
	tests/codegen-defaults-test.cpp \
	tests/bounds-test.cpp \
	tests/interface-test.cpp \
	tests/list-c6-upgrade-test.cpp \
	tests/constants-test.cpp \
	tests/testunion-union1-test.cpp \
	tests/addressbook.capnp.c \
	tests/extraheader.capnp.c \
	tests/fieldgetset.capnp.c \
	tests/codegen-defaults.capnp.c \
	compiler/test.capnp.c \
	compiler/schema-test.cpp \
	compiler/schema.capnp.c
noinst_HEADERS += \
	compiler/test.capnp.h \
	tests/addressbook.capnp.h \
	tests/extraheader.capnp.h \
	tests/extraheader-probe.h \
	tests/fieldgetset.capnp.h \
	tests/codegen-defaults.capnp.h
endif

# Meson builds its tests from a tarball, so the lists below stay
# outside WITH_GTEST.
EXTRA_DIST += \
	tests/overlap-expect.bin \
	tests/overlap-layouts.h \
	tests/null-ptr-write-test.c \
	tests/packed-header-write-test.c \
	tests/write-mem-odd-test.c \
	.github/workflows/ci.yml \
	interop/frame_wrap_test.c \
	tests/gate-r5-test.cpp \
	cross/s390x.ini \
	tests/wire-parity-test.cpp \
	interop/posix_net.h \
	tests/no-bsd-socket.h \
	tests/posix-socket-check.sh \
	tests/posix-socket-test.c \
	tests/spell-finish-test.c \
	tests/read-defaults.capnp \
	tests/read-defaults-test.cpp \
	interop/tail.capnp \
	interop/tail_client.c \
	interop/tail_server.c++ \
	tests/nested-const.capnp \
	tests/nested-const-test.c \
	tests/uses-nested.capnp \
	interop/frame_le.h \
	tests/frame-le-test.c \
	tests/frame-read-test.c \
	interop/mirror.capnp \
	interop/reflect_client.c++ \
	interop/reflect_server.c \
	tests/a.capnp \
	tests/b.capnp \
	tests/brand-import.sh \
	tests/brand-multifile.capnp \
	tests/brand-reuse.capnp \
	tests/e.capnp \
	tests/brand-clash.capnp \
	tests/brand-clash.sh \
	tests/brand-hold.capnp \
	tests/brand-separate.capnp \
	tests/interop-wrapper-check.sh \
	tests/ptr-const.capnp \
	tests/ptr-const-test.c \
	interop/release_client.c \
	interop/release_c_server.c \
	interop/release_server.c++

EXTRA_DIST += \
	compiler/c.capnp \
	compiler/capnp/stream.capnp \
	compiler/c++.capnp \
	scripts/overlap-oracle.cc \
	scripts/zero-clear-bench.c \
	scripts/zero-clear-bench.sh \
	scripts/pair-rows.sh \
	tests/cpp14-partial.cc \
	tests/cpp14-partial.out \
	tests/cpp14-partial-check.sh \
	tests/cgr-validate.capnp \
	tests/cgr-mutate.cc \
	tests/cgr-validate-check.sh \
	scripts/check-stream-schema.sh \
	scripts/check-rpc-listen-wait.sh \
	scripts/check-const-name.sh \
	compiler/schema.capnp \
	compiler/test.capnp \
	tests/addressbook.capnp \
	tests/extraheader.capnp \
	tests/codegen-defaults.capnp \
	tests/codec-roundtrip.capnp \
	tests/codec-roundtrip.h \
	tests/codec-roundtrip-test.cpp \
	tests/group-in-union.capnp \
	tests/group-in-union.h \
	tests/group-in-union-test.cpp \
	tests/union-pointer-has.capnp \
	tests/union-pointer-has-test.cpp \
	tests/fieldgetset.capnp \
	tests/create-min-sz-test.cpp \
	tests/fortran-golden.md \
	compiler/adder.capnp \
	compiler/adder.capnp.c \
	compiler/adder.capnp.h \
	compiler/c.capnp.c \
	compiler/c++.capnp.c \
	compiler/rpc.capnp \
	compiler/rpc-threeparty.capnp \
	compiler/rpc-threeparty-frames.capnp \
	compiler/rpc-twoparty.capnp \
	compiler/rpc-twoparty.capnp.c \
	compiler/rpc-twoparty.capnp.h \
	compiler/update-notes.md \
	interop/rpc_client.c \
	interop/rpc_peer_server.c++ \
	interop/rpc_promise_server.c \
	interop/run_rpc_interop.sh \
	interop/run_rpc_promise.sh \
	scripts/gen-rpc-frames.sh \
	scripts/packaging-smoke.sh \
	scripts/regen-generated.sh \
	scripts/smoke-m32.sh \
	tests/compiler-str-test.c \
	tests/check-dyn-export.sh \
	tests/check-dyn-export-comment.sh \
	tests/check-schema-export.sh \
	tests/data-codec.capnp \
	tests/data-codec.h \
	tests/data-codec-test.cpp \
	tests/empty-list.capnp \
	tests/empty-list.h \
	tests/empty-list-test.cpp \
	tests/list-decode-srcdest.capnp \
	tests/list-decode-srcdest.h \
	tests/list-decode-srcdest-test.cpp \
	tests/null-text.capnp \
	tests/null-text.h \
	tests/null-text-test.cpp \
	tests/rpc-client-test.cpp \
	tests/rpc-handoff-test.cpp \
	tests/rpc-join-test.cpp \
	tests/fixtures/rpc-accept.bin \
	tests/fixtures/rpc-introduce.bin \
	tests/fixtures/rpc-provide.bin \
	tests/fixtures/addressbook.bin \
	tests/fixtures/addressbook.packed.bin \
	tests/fixtures/addressbook.canonical.bin \
	tests/fixtures/addressbook.txt \
	tests/fixtures/testalltypes.txt \
	tests/fixtures/dyn-export-comment.h \
	tests/capnp-cli-interop-test.cpp \
	tests/capnp-cli.h \
	tests/reflect-test.cpp \
	tests/reflect.capnp \
	tests/jsonann.capnp \
	tests/json-budget.capnp \
	tests/json-ann-test.cpp \
	tests/json-parity-test.cpp \
	tests/brand-test.cpp \
	tests/rpcstubs.capnp \
	tests/rpcstubs-test.cpp \
	tests/reflect-other.capnp \
	tests/interface-field.capnp \
	tests/interface-field-test.cpp \
	fuzz/Person.txt \
	fuzz/in/Person.bin \
	fuzz/read_mem.c \
	fuzz/read_fp.c \
	fuzz/read_message.c \
	fuzz/rpc_frame.c \
	fuzz/dyn_text.c \
	fuzz/in/cap-index-frame.bin \
	fuzz/in/dyn-cap-16.bin \
	fuzz/in/huge-segment-table.bin \
	fuzz/in/many-segments.bin \
	scripts/fuzz-smoke.sh \
	interop/rpc_server.c \
	interop/rpc_peer_client.c++

if WITH_GTEST
capn_test_CPPFLAGS = $(AM_CPPFLAGS) $(GTEST_CPPFLAGS) \
	-DEXTRAHEADER_GENERATED_H=\"$(abs_srcdir)/tests/extraheader.capnp.h\" \
	-DCODEGEN_DEFAULTS_GENERATED_C=\"$(abs_srcdir)/tests/codegen-defaults.capnp.c\" \
	-DCODEGEN_DEFAULTS_GENERATED_H=\"$(abs_srcdir)/tests/codegen-defaults.capnp.h\" \
	-DTEST_CAPNP_GENERATED_C=\"$(abs_srcdir)/compiler/test.capnp.c\" \
	-DFORTRAN_GOLDEN_DIR=\"$(abs_srcdir)/tests/fixtures\"
capn_test_CXXFLAGS = -std=gnu++14 -pthread
capn_test_LDADD = libcapnp_c.la $(GTEST_LDADD)
capn_test_LDFLAGS = -pthread
check_SCRIPTS = capn-public-exports.sh capn-public-exports-comment.sh \
	json-oom-check.sh
CLEANFILES = $(check_SCRIPTS)

capn-public-exports.sh: libcapnp_c.la $(srcdir)/tests/check-dyn-export.sh
	@{ \
	  printf '%s\n' '#!/bin/sh' 'set -eu' 'dlname=""; old_library=""'; \
	  printf '%s\n' '. ./libcapnp_c.la'; \
	  printf '%s\n' 'lib=".libs/$${dlname:-$$old_library}"'; \
	  printf '%s\n' 's="$(abs_srcdir)/tests/check-dyn-export.sh"'; \
	  printf '%s\n' 'exec sh "$$s" "$$lib" "$(abs_srcdir)/lib"'; \
	} > $@
	@chmod +x $@

capn-public-exports-comment.sh: libcapnp_c.la \
	$(srcdir)/tests/check-dyn-export-comment.sh
	@{ \
	  printf '%s\n' '#!/bin/sh' 'set -eu' 'dlname=""; old_library=""'; \
	  printf '%s\n' '. ./libcapnp_c.la'; \
	  printf '%s\n' 'lib=".libs/$${dlname:-$$old_library}"'; \
	  printf '%s\n' 's="$(abs_srcdir)/tests/check-dyn-export-comment.sh"'; \
	  printf '%s\n' 'f="$(abs_srcdir)/tests/fixtures/dyn-export-comment.h"'; \
	  printf '%s\n' 'exec sh "$$s" "$$lib" "$$f"'; \
	} > $@
	@chmod +x $@

TESTS = capn-test rpc-schema-export-test \
	capn-public-exports.sh capn-public-exports-comment.sh \
	json-stack-test json-peak-test json-oom-check.sh

check_PROGRAMS += json-stack-test json-peak-test json-oom-test
json_stack_test_SOURCES = tests/json-stack-test.c
json_stack_test_LDADD = libcapnp_c.la
# The malloc in json-peak-test has to be the one the library calls.
# -static links libcapnp_c.a, so macOS does not bind it to libSystem.
json_peak_test_SOURCES = tests/json-peak-test.c
json_peak_test_LDADD = libcapnp_c.la
json_peak_test_LDFLAGS = -static -ldl
# macOS strips DYLD_INSERT_LIBRARIES when the libtool wrapper starts
# /bin/sh, so json-oom-test is not a wrapper either.
json_oom_test_SOURCES = tests/json-oom-test.c
json_oom_test_LDADD = libcapnp_c.la
json_oom_test_LDFLAGS = -static -ldl

EXTRA_DIST += tests/json-oom-preload.c
CLEANFILES += json-oom-preload.so
json-oom-preload.so: $(srcdir)/tests/json-oom-preload.c
	$(CC) -shared -fPIC -o $@ $< -ldl

json-oom-check.sh: json-oom-preload.so json-oom-test
	@{ \
	  printf '%s\n' '#!/bin/sh' 'set -eu'; \
	  printf '%s\n' 'pre="$$PWD/json-oom-preload.so"'; \
	  printf '%s\n' 'test -f "$$pre"'; \
	  printf '%s\n' 'DYLD_INSERT_LIBRARIES="$$pre$${DYLD_INSERT_LIBRARIES:+:$$DYLD_INSERT_LIBRARIES}"'; \
	  printf '%s\n' 'LD_PRELOAD="$$pre$${LD_PRELOAD:+:$$LD_PRELOAD}"'; \
	  printf '%s\n' 'export DYLD_INSERT_LIBRARIES LD_PRELOAD'; \
	  printf '%s\n' 'exec ./json-oom-test'; \
	} > $@
	@chmod +x $@
endif

CAPNP_SCHEMA_FILES := $(shell find . -type f -name \*.capnp)

CAPNP ?= capnp
.PHONY: capnp-compile fuzz-mem fuzz-fp gtest-fused-prepare
capnp-compile:
	$(CAPNP) compile \
		--output=./capnpc-c \
		-Icompiler \
		$(CAPNP_SCHEMA_FILES)

# fuzz
AFLCC ?= afl-clang
AFL-FUZZ ?= afl-fuzz

fuzz/in/Person.bin: fuzz/Person.txt
	mkdir -p fuzz/in
	$(CAPNP) encode tests/addressbook.capnp Person < $< > $@

fuzz/read-mem: fuzz/read_mem.c tests/addressbook.capnp.c lib/capn-malloc.c lib/capn-stream.c lib/capn.c
	AFL_USE_ASAN=1 $(AFLCC) $(CFLAGS) -DCAPN_TEST_INCLUDE -Ilib -Itests -Icompiler  $^ -o $@

fuzz/read-fp: fuzz/read_fp.c tests/addressbook.capnp.c lib/capn-malloc.c lib/capn-stream.c lib/capn.c
	AFL_USE_ASAN=1 $(AFLCC) $(CFLAGS) -DCAPN_TEST_INCLUDE -Ilib -Itests -Icompiler  $^ -o $@

fuzz-mem: fuzz/read-mem fuzz/in/Person.bin
	$(AFL-FUZZ) -i fuzz/in -o fuzz/out ./fuzz/read-mem @@

fuzz-fp: fuzz/read-fp fuzz/in/Person.bin
	$(AFL-FUZZ) -i fuzz/in -o fuzz/out ./fuzz/read-fp @@
