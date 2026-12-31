#!/usr/bin/env bash
# Install Cap'n Proto C++ 1.4.0 into /usr/local.
# JsonAnn.BudgetOracle140 and the C++ oracles run for this version.
set -euo pipefail

want=1.4.0
prefix=/usr/local
sum=fa02378ad522b318916b9ad928d1372fc9abd43dd1f4f0392e50450f5c87828f
url=https://capnproto.org/capnproto-c++-1.4.0.tar.gz

as_root() {
  if [[ "$(id -u)" -eq 0 ]]; then
    "$@"
  else
    sudo "$@"
  fi
}

cli_ok() {
  local bin=$1 out
  [[ -x "$bin" ]] || return 1
  out=$("$bin" --version 2>&1) || return 1
  grep -Eq "version ${want}(\$|[^0-9])" <<< "$out"
}

pc_ok() {
  local pc
  pc=$(PKG_CONFIG_PATH="${prefix}/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}" \
    pkg-config --modversion capnp 2>/dev/null || true)
  [[ "$pc" == "$want" ]]
}

# CAPNP_CACHE names a directory that CI keeps between runs. The build
# installs there with DESTDIR, and a later run copies that tree into
# the prefix instead of building again.
stage=${CAPNP_CACHE:-}

staged_ok() {
  [[ -n "$stage" && -x "${stage}${prefix}/bin/capnp" ]] &&
    grep -qx "Version: ${want}" "${stage}${prefix}/lib/pkgconfig/capnp.pc" 2>/dev/null
}

ready() {
  cli_ok "${prefix}/bin/capnp" && pc_ok
}

build() {
  local got jobs
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  curl -fsSL -o "$tmp/src.tar.gz" "$url"
  if command -v sha256sum >/dev/null 2>&1; then
    got=$(sha256sum "$tmp/src.tar.gz" | awk '{print $1}')
  else
    got=$(shasum -a 256 "$tmp/src.tar.gz" | awk '{print $1}')
  fi
  if [[ "$got" != "$sum" ]]; then
    echo "capnp tarball sha256 ${got} != ${sum}" >&2
    exit 1
  fi
  tar -xzf "$tmp/src.tar.gz" -C "$tmp"
  jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
  (
    cd "$tmp/capnproto-c++-${want}"
    ./configure --prefix="$prefix"
    make -j"$jobs"
  )
  if [[ -n "$stage" ]]; then
    rm -rf "$stage"
    make -C "$tmp/capnproto-c++-${want}" install DESTDIR="$stage"
  else
    as_root make -C "$tmp/capnproto-c++-${want}" install
  fi
  trap - EXIT
  rm -rf "$tmp"
}

install_stage() {
  as_root mkdir -p "$prefix"
  as_root cp -R "${stage}${prefix}/." "${prefix}/"
}

refresh_ld() {
  if [[ "$(uname -s)" == Linux ]] && command -v ldconfig >/dev/null 2>&1; then
    if [[ -d /etc/ld.so.conf.d ]] && ! grep -Rqs '^/usr/local/lib$' /etc/ld.so.conf /etc/ld.so.conf.d; then
      echo /usr/local/lib | as_root tee /etc/ld.so.conf.d/usr-local.conf >/dev/null
    fi
    as_root ldconfig
  fi
}

# A restored tree that does not run on this runner image is rebuilt.
if ! ready && staged_ok; then
  install_stage
  refresh_ld
fi
if ! ready; then
  build
  if [[ -n "$stage" ]]; then
    install_stage
  fi
  refresh_ld
fi

if ! cli_ok "${prefix}/bin/capnp" || ! pc_ok; then
  echo "capnp ${want} is not available from ${prefix}" >&2
  exit 1
fi

if [[ -n "${GITHUB_PATH:-}" ]]; then
  echo "${prefix}/bin" >> "$GITHUB_PATH"
fi
if [[ -n "${GITHUB_ENV:-}" ]]; then
  echo "PKG_CONFIG_PATH=${prefix}/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}" >> "$GITHUB_ENV"
fi
echo "capnp ${want}"
"${prefix}/bin/capnp" --version
