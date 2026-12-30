#!/usr/bin/env python3
"""Develop's library on develop-generated descriptors, the tip library on
tip-generated descriptors, and C++ 1.4.0 JsonCodec.

Usage:
  json-taint-parity.py <repo> <develop-lib-dir> <develop-capnpc> \
      <tip-lib-dir> <tip-capnpc> <capnp> <include-dir>

scripts/json-taint-src.capnp is compiled by each capnpc. scripts/json-taint-rows.c
is linked with that output and that library. A row still running after
two seconds prints (hang). A killed row prints (crash). 1.4.0's
column is the converter's document, or the text it writes when it rejects
the schema. The converter has no traversal charge.
"""
import os
import subprocess
import sys
import tempfile

# schema, variant, capnp text. Wire rows are cycles the text form cannot
# name. 1.4.0 rejects the schema before it reads the message, so the text
# is only the stand-in passed to the converter.
ROWS = [
    ("Node", "null", "(k = 1)"),
    ("Node", "child", "(k = 1, child = (k = 2))"),
    ("Node", "d3", "(k = 1, child = (k = 2, child = (k = 3)))"),
    ("Node", "self", "(k = 1)"),
    ("TaintReachA", "set0", "(b = ())"),
    ("TaintReachAR", "set0", "(b = ())"),
    ("TaintReachB", "set0", "(a = ())"),
    ("TaintReachBR", "set0", "(a = ())"),
    ("TaintIn", "kset", "(k = 1, c = (k = 2))"),
    ("TaintInR", "kset", "(k = 1, c = (k = 2))"),
    ("TaintReach", "kset", "(k = 1, x = (k = 2))"),
    ("TaintReachR", "kset", "(k = 1, x = (k = 2))"),
    ("CycleA", "set0", "(fwd = ())"),
    ("CycleB", "set0", "(back = ())"),
    ("TaintIn", "set1", "(k = 0, c = (k = 0))"),
    ("TaintInR", "set1", "(k = 0, c = (k = 0))"),
    ("TaintInLoop", "set1", "(k = 0, back = ())"),
    ("TaintInLoopR", "set1", "(k = 0, back = ())"),
    ("TaintInBack", "set0", "(fwd = (k = 0))"),
    ("TaintInBackR", "set0", "(fwd = (k = 0))"),
    ("TaintReach", "set1", "(k = 0, x = (k = 0))"),
    ("TaintReachR", "set1", "(k = 0, x = (k = 0))"),
    ("TaintReachMid", "set1", "(k = 0, c = ())"),
    ("TaintReachMidR", "set1", "(k = 0, c = ())"),
    ("CycleA", "wire", "(fwd = ())"),
    ("TaintReachA", "wire", "(b = ())"),
    ("TaintIn", "wire", "(k = 1, c = (k = 2))"),
    ("FlatText", "set", '(t = "hi", k = 7)'),
]


def one_line(raw):
    text = raw.decode("utf-8", "replace").strip().replace("\n", " ")
    return " ".join(text.split())


def build(repo, capnpc, capnp, inc, libdir, td):
    os.makedirs(td, exist_ok=True)
    schema = os.path.join(repo, "scripts", "json-taint-src.capnp")
    local = os.path.join(td, "json-taint-src.capnp")
    with open(schema, "rb") as src, open(local, "wb") as dst:
        dst.write(src.read())
    compiler = os.path.abspath(os.path.join(repo, "compiler"))
    subprocess.run(
        [capnp, "compile", "-o", os.path.abspath(capnpc) + ":.",
         "-I", compiler, "-I", os.path.abspath(inc),
         "json-taint-src.capnp"],
        check=True, cwd=td,
    )
    src = os.path.join(repo, "scripts", "json-taint-rows.c")
    gen = os.path.join(td, "json-taint-src.capnp.c")
    binpath = os.path.join(td, "rows")
    cc = os.environ.get("CC", "cc")
    subprocess.run(
        [cc, "-O2", "-std=c99", "-I", os.path.abspath(os.path.join(repo, "lib")), "-I", td,
         src, gen, "-L", libdir, "-lcapnp_c", "-Wl,-rpath," + libdir, "-o", binpath],
        check=True,
    )
    return binpath


def run_library(binpath, label):
    print("library\t" + label)
    bits = subprocess.run([binpath, "bits", "-"], check=True, text=True, capture_output=True)
    sys.stdout.write(bits.stdout)
    for schema, variant, _text in ROWS:
        try:
            p = subprocess.run(
                [binpath, schema, variant], timeout=2, text=True, capture_output=True,
            )
        except subprocess.TimeoutExpired:
            print(f"{schema}\t{variant}\tcompact\t-\t-\t(hang)")
            print(f"{schema}\t{variant}\tspaced\t-\t-\t(hang)")
            continue
        if p.returncode != 0:
            print(f"{schema}\t{variant}\tcompact\t-\t-\t(crash)")
            print(f"{schema}\t{variant}\tspaced\t-\t-\t(crash)")
            if p.stdout:
                sys.stdout.write(p.stdout)
            continue
        sys.stdout.write(p.stdout)


def show_140(repo, capnp, inc):
    schema = os.path.join(repo, "scripts", "json-taint-src.capnp")
    compiler = os.path.join(repo, "compiler")
    print("library\t1.4.0")
    for name, variant, text in ROWS:
        enc = subprocess.run(
            [capnp, "encode", "-I", compiler, "-I", inc, schema, name],
            input=(text + "\n").encode(), capture_output=True,
        )
        if enc.returncode != 0:
            err = one_line(enc.stderr)
            print(f"{name}\t{variant}\tcompact\tthrow\tnone\t{err}")
            print(f"{name}\t{variant}\tspaced\tthrow\tnone\t{err}")
            continue
        for form, extra in (("compact", ["--short"]), ("spaced", [])):
            conv = subprocess.run(
                [capnp, "convert", "-I", compiler, "-I", inc, "binary:json",
                 *extra, schema, name],
                input=enc.stdout, capture_output=True,
            )
            if conv.returncode != 0:
                print(f"{name}\t{variant}\t{form}\tthrow\tnone\t{one_line(conv.stderr)}")
            else:
                print(f"{name}\t{variant}\t{form}\t0\tnone\t{conv.stdout.decode().strip()}")


def main():
    if len(sys.argv) != 8:
        print(
            "usage: json-taint-parity.py <repo> <develop-lib-dir> <develop-capnpc> "
            "<tip-lib-dir> <tip-capnpc> <capnp> <include-dir>",
            file=sys.stderr,
        )
        return 2
    repo, devlib, devcc, tiplib, tipcc, capnp, inc = sys.argv[1:]
    with tempfile.TemporaryDirectory() as td:
        devbin = build(repo, devcc, capnp, inc, devlib, os.path.join(td, "dev"))
        run_library(devbin, "develop")
    with tempfile.TemporaryDirectory() as td:
        tipbin = build(repo, tipcc, capnp, inc, tiplib, os.path.join(td, "tip"))
        run_library(tipbin, "tip")
    show_140(repo, capnp, inc)
    return 0


if __name__ == "__main__":
    sys.exit(main())
