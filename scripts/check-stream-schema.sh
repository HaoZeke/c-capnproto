#!/bin/sh
# The streaming return type imports /capnp/stream.capnp. That file has to
# be present in the capnproto 1.6.1 layout under our schema include root,
# and the CI jobs that compile those schemas have to install that release.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$root"

schema=$root/compiler/capnp/stream.capnp
if [ ! -f "$schema" ]; then
	echo "missing $schema" >&2
	exit 1
fi
if ! grep -q '@0x86c366a91393f3f8;' "$schema"; then
	echo "stream schema is not the capnproto 1.6.1 definition" >&2
	exit 1
fi

awk '
function check(j, text) {
	if (index(text, "scripts/install-capnp.sh") == 0 || index(text, "install-capnp.sh 1.4.0") != 0) {
		print "job " j " does not install Cap\047n Proto 1.6.1" > "/dev/stderr"
		failed = 1
		exit 1
	}
	seen[j] = 1
}
block != "" {
	if ($0 ~ /^ *$/ || match($0, /[^ ]/) > blockind) {
		blocktext = blocktext "\n" $0
		next
	}
	check(block, blocktext)
	block = ""
}
/^  [A-Za-z0-9-]+:$/ {
	job = $1
	sub(/:$/, "", job)
}
$1 == "-" && $2 == "name:" && $3 == "Install" && ($4 == "capnproto" || $4 ~ /^Cap/) {
	pending = job
	next
}
pending != "" && $1 == "run:" {
	if ($2 == "|" && NF == 2) {
		block = pending
		blockind = match($0, /[^ ]/)
		blocktext = ""
	} else {
		check(pending, $0)
	}
	pending = ""
}
END {
	if (failed)
		exit 1
	if (block != "")
		check(block, blocktext)
	if (!seen["meson"] || !seen["sanitizers"]) {
		print "meson and sanitizer jobs must install Cap\047n Proto 1.6.1" > "/dev/stderr"
		exit 1
	}
}
' .github/workflows/ci.yml

command -v capnp >/dev/null || {
	echo "capnp CLI is required" >&2
	exit 1
}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/out"
capnp compile --src-prefix="$root/tests" -I"$root/compiler" -oc++:"$tmp/out" \
	"$root/tests/interface-field.capnp"
test -s "$tmp/out/interface-field.capnp.h"
