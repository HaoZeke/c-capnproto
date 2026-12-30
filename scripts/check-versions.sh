#!/usr/bin/env bash
# VERSION.txt, meson.build, and configure.ac carry one version.
# CMakeLists.txt GIT_TAG and the README wrap revision are v plus that
# version. On a vX.Y.Z tag (GITHUB_REF_TYPE=tag, or an exact tag on
# HEAD) the files must say X.Y.Z. A tag vX.Y.Z-<id> is a prerelease of
# X.Y.Z when the files still say X.Y.Z.
set -euo pipefail

root=$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)
cd "$root"

vt=$(tr -d '[:space:]' < VERSION.txt)
meson_v=$(sed -n "s/^[[:space:]]*version:[[:space:]]*'\([^']*\)'.*/\1/p" meson.build | head -1)
ac_v=$(sed -n "s/^AC_INIT([^,]*,[[:space:]]*\[\{0,1\}\([^]),]*\).*/\1/p" configure.ac | head -1)

echo "VERSION.txt=${vt}"
echo "meson.build=${meson_v}"
echo "configure.ac=${ac_v}"

if [[ -z "$vt" || -z "$meson_v" || -z "$ac_v" ]]; then
  echo "could not read a version from one of the three files" >&2
  exit 1
fi
if [[ "$vt" != "$meson_v" ]] || [[ "$vt" != "$ac_v" ]]; then
  echo "version files disagree" >&2
  exit 1
fi

# The FetchContent comment and the wrap snippet are copied by users.
cmake_tag=$(sed -n 's/^#[[:space:]]*GIT_TAG[[:space:]]\{1,\}\(v[^[:space:]]*\).*/\1/p' CMakeLists.txt | head -1)
wrap_rev=$(sed -n 's/^revision = \(v[^[:space:]]*\).*/\1/p' README.md | head -1)
echo "CMakeLists.txt GIT_TAG=${cmake_tag}"
echo "README wrap revision=${wrap_rev}"
expect="v${vt}"
if [[ -z "$cmake_tag" || "$cmake_tag" != "$expect" ]]; then
  echo "CMakeLists.txt GIT_TAG ${cmake_tag} does not match ${expect}" >&2
  exit 1
fi
if [[ -z "$wrap_rev" || "$wrap_rev" != "$expect" ]]; then
  echo "README wrap revision ${wrap_rev} does not match ${expect}" >&2
  exit 1
fi

# CodeMeta, the citation file, the llms and citing BibTeX entries, and
# the badge endpoint are the pins the site copies into discovery metadata.
code_v=$(sed -n 's/^[[:space:]]*"version":[[:space:]]*"\([^"]*\)".*/\1/p' codemeta.json | head -1)
cite_v=$(sed -n 's/^version:[[:space:]]*//p' CITATION.cff | head -1 | tr -d '[:space:]')
llms_v=$(sed -n 's/^[[:space:]]*version = {\([^}]*\)}.*/\1/p' docs/source/llms.txt | head -1)
cite_org_v=$(sed -n 's/^[[:space:]]*version = {\([^}]*\)}.*/\1/p' docs/orgmode/citing.org | head -1)
badge_v=$(sed -n 's/^[[:space:]]*"message":[[:space:]]*"c-capnproto v\([^"]*\)".*/\1/p' docs/source/badge-endpoint.json | head -1)
echo "codemeta.json=${code_v}"
echo "CITATION.cff=${cite_v}"
echo "docs/source/llms.txt=${llms_v}"
echo "docs/orgmode/citing.org=${cite_org_v}"
echo "docs/source/badge-endpoint.json=${badge_v}"
if [[ "$code_v" != "$vt" || "$cite_v" != "$vt" || "$llms_v" != "$vt" || "$cite_org_v" != "$vt" || "$badge_v" != "$vt" ]]; then
  echo "citation or discovery version does not match ${vt}" >&2
  exit 1
fi

# The contributor guides state the version, and the install table
# names the meson and CMake shared library file twice.
contrib_v=$(sed -n 's/.*The current line is `\([^`]*\)`.*/\1/p' CONTRIBUTING.md | head -1)
contrib_org_v=$(sed -n 's/.*The current line is =\([^=]*\)=.*/\1/p' docs/orgmode/contributing.org | head -1)
conv_v=$(sed -n 's/.*The version in this tree is `\([^`]*\)`.*/\1/p' CONVENTIONS.md | head -1)
so_n=$(grep -o "libcapnp_c\.so\.${vt//./\\.}=" docs/orgmode/install.org | wc -l | tr -d '[:space:]')
echo "CONTRIBUTING.md=${contrib_v}"
echo "docs/orgmode/contributing.org=${contrib_org_v}"
echo "CONVENTIONS.md=${conv_v}"
echo "docs/orgmode/install.org libcapnp_c.so.${vt} names=${so_n}"
if [[ "$contrib_v" != "$vt" || "$contrib_org_v" != "$vt" || "$conv_v" != "$vt" || "$so_n" != 2 ]]; then
  echo "contributor guide or install table version does not match ${vt}" >&2
  exit 1
fi

tag=""
if [[ "${GITHUB_REF_TYPE:-}" == "tag" && -n "${GITHUB_REF_NAME:-}" ]]; then
  tag=$GITHUB_REF_NAME
elif tag=$(git describe --exact-match --tags HEAD 2>/dev/null); then
  :
else
  tag=""
fi

if [[ -n "$tag" ]]; then
  case "$tag" in
    v*) ver=${tag#v} ;;
    *)
      echo "tag ${tag} does not use the v prefix" >&2
      exit 1
      ;;
  esac
  echo "tag=${tag}"
  if [[ "$ver" == "$vt" ]]; then
    echo "version matches tag ${tag}"
  elif [[ "$vt" != *-* ]]; then
    case "$ver" in
      "$vt"-*)
        id=${ver#"${vt}-"}
        if [[ -z "$id" ]]; then
          echo "version ${vt} does not match tag ${tag}" >&2
          exit 1
        fi
        echo "version matches prerelease tag ${tag}"
        ;;
      *)
        echo "version ${vt} does not match tag ${tag}" >&2
        exit 1
        ;;
    esac
  else
    echo "version ${vt} does not match tag ${tag}" >&2
    exit 1
  fi
  # The Actions checkout ref is a lightweight tag. check-annotated-tag.sh
  # rejects that ref, so run it only for a local tag outside Actions.
  if [[ -z "${GITHUB_ACTIONS+x}" ]] && git show-ref --verify --quiet "refs/tags/${tag}"; then
    bash scripts/check-annotated-tag.sh "$tag"
  fi
else
  echo "no exact v tag on HEAD; checked file agreement only"
fi
