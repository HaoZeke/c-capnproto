AC_PREREQ(2.60)

AC_INIT(c-capnproto, 0.4.4, [])
AC_CONFIG_SRCDIR(lib/capnp_c.h)
AC_CONFIG_MACRO_DIR([m4])
AC_CONFIG_AUX_DIR([ac])

AC_CANONICAL_BUILD()
AC_CANONICAL_HOST()
AC_CANONICAL_TARGET()

AM_INIT_AUTOMAKE([1.11 tar-ustar])
AM_SILENT_RULES([yes])
AC_CONFIG_HEADERS([config.h])

AC_USE_SYSTEM_EXTENSIONS

LT_INIT

AC_LANG([C])
AC_PROG_CC
AC_PROG_CXX

# The gtest submodule is not part of the release tarball. Use it when
# it is checked out, and the system library otherwise.
AM_CONDITIONAL([BUNDLED_GTEST],
  [test -f "$srcdir/gtest/googletest/include/gtest/gtest.h"])

AC_PROG_INSTALL
AC_PROG_LN_S

AC_ARG_ENABLE(werror,
  AS_HELP_STRING([--enable-werror], [enable -Werror (for developers only)]))
if test x"${enable_werror}" = x"yes" ; then
  WERROR="-Werror"
fi
AC_SUBST(WERROR)

AC_ARG_WITH(capnpdir,
  AS_HELP_STRING([--with-capnpdir=DIR], [directory to install c.capnp file in (default: $includedir/capnp)]))
if test x"${with_capnpdir}" != x ; then
  capnpdir="${with_capnpdir}"
else
  capnpdir="${includedir}/capnp"
fi
AC_SUBST(capnpdir)

#PKG_CHECK_MODULES(CAPNP, [capnp >= 0.5.2], [], [
#  AC_MSG_ERROR([capnproto base package (0.5.2 or newer) not found])
#])

AC_ARG_ENABLE([tests],
  [AS_HELP_STRING([--disable-tests], [do not build the gtest suite])],
  [],
  [enable_tests=yes])
# The submodule is absent from a release tarball. Tests stay on and link
# the system library. A checkout that has the submodule builds that copy.
have_bundled_gtest=no
AS_IF([test -d "${srcdir}/gtest/googletest"], [have_bundled_gtest=yes])
have_system_gtest=no
AS_IF([test "x${enable_tests}" != xno && test "x${have_bundled_gtest}" = xno],
  [AC_LANG_PUSH([C++])
   saved_LIBS=$LIBS
   LIBS="-lgtest -pthread $LIBS"
   AC_LINK_IFELSE(
     [AC_LANG_PROGRAM(
        [#include <gtest/gtest.h>],
        [int argc = 0; char **argv = 0;
         testing::InitGoogleTest(&argc, argv);])],
     [have_system_gtest=yes],
     [have_system_gtest=no])
   LIBS=$saved_LIBS
   AC_LANG_POP([C++])
   AS_IF([test "x${have_system_gtest}" != xyes],
     [AC_MSG_ERROR([tests are enabled and gtest was not found])])])
AM_CONDITIONAL([WITH_GTEST],
  [test "x${enable_tests}" != xno && test "x${have_bundled_gtest}${have_system_gtest}" != xnono])
AS_IF([test "x${enable_tests}" != xno && test "x${have_bundled_gtest}" = xyes],
  [gtest_dist_subdirs=gtest/googletest
   AC_CONFIG_SUBDIRS([gtest/googletest])],
  [gtest_dist_subdirs=])
AC_SUBST([gtest_dist_subdirs])

AC_CONFIG_FILES([
	Makefile
	c-capnproto.pc
])
AC_OUTPUT
