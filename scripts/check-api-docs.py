#!/usr/bin/env python3
"""Fail when a CAPN_EXPORT function is absent from the API reference."""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADERS = [
    ROOT / "lib" / "capnp_c.h",
    ROOT / "lib" / "capn-rpc.h",
    ROOT / "lib" / "capn-dyn.h",
]
DOC = ROOT / "docs" / "orgmode" / "reference.org"
PARITY = ROOT / "docs" / "orgmode" / "parity.org"
MULTISEG = ROOT / "examples" / "doc" / "multiseg.c"
SENTENCES = (
    "A primitive list whose rounded body does not fit clears the pointer.",
    "The bytes already in that segment stay, and the overwrite returns 0.",
    "A struct, pointer-list or composite claim that runs past the end of its segment keeps that body.",
    "A null replacement of that claim returns -1 and leaves the pointer.",
    "A non-null replacement of an old body that starts outside the segment is stored.",
    "A same-segment far claim past the end returns -1 and the bytes stay.",
    "The claimed body keeps the bytes it held.",
    "C++ 1.4.0 faults with signal 11 when the bytes past that segment are unmapped.",
    "When those bytes are mapped, C++ 1.4.0 clears offsets 0 through 815 of a 100-word claim in a 32-byte segment.",
    "A 100-word far claim in an 816-byte segment clears offsets 16 through 815.",
    "Offset 816 stays the fill byte.",
    "A same-segment far pointer whose struct fits clears the far word and the landing pad.",
    "The following word keeps the bytes it held.",
    "C++ 1.4.0 =clear= zeros that fitting body.",
    "A composite list element set to itself keeps its bytes.",
    "C++ 1.4.0 =setWithCaveats= keeps those bytes.",
    "C++ 1.4.0 =set= leaves that text length 2 with both bytes 0.",
    "C++ 1.4.0 =set= leaves that data byte 0.",
    "C++ 1.4.0 =set= leaves that struct byte 0.",
    "A struct pointer set to the object it names is rewritten.",
    "The old body is cleared.",
    "The slot offset is the distance to where the copy lands.",
    "An 8-byte struct with nothing after it yields =0x0000000100000004=",
    "A 16-byte struct with nothing after it yields =0x0000000200000008=",
    "A one-word struct followed by an 8-byte sibling yields =0x0000000100000008=",
    "That sibling byte stays =0x22=.",
    "C++ 1.4.0 =initAsAnyStruct(1, 0)= with nothing after it writes =0x0000000100000000=.",
    "C++ 1.4.0 =initAsAnyStruct(2, 0)= with nothing after it writes =0x0000000200000000=.",
    "C++ 1.4.0 =set(asReader())= writes =0x0000000100000004= for that 8-byte struct.",
    "C++ 1.4.0 =set(asReader())= writes =0x0000000200000008= for that 16-byte struct.",
    "C++ 1.4.0 =initAsAnyStruct(1, 0)= with that sibling writes =0x0000000100000000=.",
    "C++ 1.4.0 =set(asReader())= writes =0x0000000100000008= for that 8-byte sibling.",
    "A two-word struct followed by a one-word sibling yields =0x000000020000000c=",
    "C++ 1.4.0 =initAsAnyStruct(2, 0)= with that sibling writes =0x0000000200000000=.",
    "C++ 1.4.0 =set(asReader())= writes =0x000000020000000c= for that one-word sibling.",
    "Pointer 0 of a 0-data 2-pointer struct yields =0x000000010000000c=",
    "That pointer-1 byte stays =0x22=.",
    "C++ 1.4.0 =initAsAnyStruct(1, 0)= on =Msg.unused= writes =0x0000000100000004=.",
    "C++ 1.4.0 =set(asReader())= writes =0x000000010000000c= for that pointer.",
    "C++ 1.4.0 =adoptOne= leaves =0x0000000100000004= for that 8-byte layout.",
    "C++ 1.4.0 =adoptOne= leaves =0x0000000200000004= for that 16-byte layout.",
    "An 8-byte struct with a gap struct in front yields =0x0000000100000008=",
    "A 16-byte struct with a gap struct in front yields =0x000000020000000c=",
    "The gap byte stays =0x11=.",
    "C++ 1.4.0 =Msg.setOne= writes =0x0000000100000008= for that 8-byte layout.",
    "C++ 1.4.0 =Msg.setOne= writes =0x000000020000000c= for that 16-byte layout.",
    "An empty struct's slot stays =0xfffffffc=",
    "A sibling leaves that empty slot =0xfffffffc=",
    "C++ 1.4.0 leaves that empty slot =0xfffffffc=",
    "C++ 1.4.0 =initAsAnyStruct(0, 0)= writes =0xfffffffc=.",
    "The far object's old body byte is 0.",
    "C++ 1.4.0 =set(asReader())= writes that near pointer.",
    "A far pointer set to its struct becomes the near pointer =0x0000000100000000= when the root segment has room.",
    "A full root segment of 501 words leaves the far pointer =0x0000000100000012=",
    "The filler is 4000 bytes.",
    "C++ 1.4.0 =initAsAnyStruct(1, 0)= on that full segment writes =0x0000000100000002=.",
    "C++ 1.4.0 =set(asReader())= writes =0x0000000100000012= for that full segment.",
    "A 1-word first segment writes =0x0000000200000002=.",
    "The self-set of that struct writes =0x0000000200000012=.",
    "C++ 1.4.0 =initAsAnyStruct(1, 0)= on a 1-word first segment writes =0x0000000200000002=.",
    "C++ 1.4.0 =set(asReader())= writes =0x0000000200000012=.",
    "A text element =hi= set to itself keeps length 2.",
    "Both bytes are 0.",
    "A data byte set to itself becomes 0.",
    "A pointer-list struct byte set to itself becomes 0.",
    "The body in =lib/capnp_c.h= is =return v=.",
    "=capn_flip8(0xab)= is =0xab=.",
    "a 70-byte host is sent with question id 0.",
    "A path of 9 steps is sent.",
    "=PipelineLongerThanEightOps= in =tests/rpc-client-test.cpp=",
    "=CAPN_RPC_MAX_ECHOES= in =lib/capn-rpc.h=",
    "those sections together pass 65535 words",
)
PARITY_SENTENCES = (
    "C++ 1.4.0 =Msg.setOne= writes =0x0000000100000008= for the 8-byte layout and =0x000000020000000c= for the 16-byte layout.",
    "C++ 1.4.0 faults with signal 11 when the bytes past that segment are unmapped.",
    "When those bytes are mapped, C++ 1.4.0 clears offsets 0 through 815 of a 100-word claim in a 32-byte segment.",
    "A 100-word far claim in an 816-byte segment clears offsets 16 through 815.",
    "Offset 816 stays the fill byte",
    "leaves =0x0000000100000012=.",
    "A 1-word first segment writes =0x0000000200000002=.",
    "The self-set of that struct writes =0x0000000200000012=.",
)


def declarations(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//.*", "", text)
    text = "\n".join(
        line for line in text.splitlines() if not line.strip().startswith("#define")
    )
    names = []
    for match in re.finditer(
        r"\bCAPN_EXPORT\b(.*?)\b([A-Za-z_][A-Za-z0-9_]*)\s*\(",
        text,
        flags=re.S,
    ):
        names.append(match.group(2))
    return names


def main():
    doc = DOC.read_text(encoding="utf-8")
    missing = []
    seen = []
    for header in HEADERS:
        for name in declarations(header.read_text(encoding="utf-8")):
            seen.append(name)
            if name not in doc:
                missing.append(f"{header.name}: {name}")
    if not seen:
        print("check-api-docs: found no CAPN_EXPORT functions", file=sys.stderr)
        return 1
    if missing:
        print("check-api-docs: reference is missing public functions:", file=sys.stderr)
        for item in missing:
            print(item, file=sys.stderr)
        return 1
    bad_counts = []
    parity = PARITY.read_text(encoding="utf-8")
    for label, text, sentences in (
        ("reference", doc, SENTENCES),
        ("parity", parity, PARITY_SENTENCES),
    ):
        for sentence in sentences:
            n = text.count(sentence)
            if n == 1:
                continue
            bad_counts.append(f"{label} {n}: {sentence}")
    if bad_counts:
        print("check-api-docs: pinned sentence count", file=sys.stderr)
        for item in bad_counts:
            print(item, file=sys.stderr)
        return 1
    multiseg = MULTISEG.read_text(encoding="utf-8")
    if "#include <string.h>" in multiseg:
        print("check-api-docs: multiseg includes string.h", file=sys.stderr)
        return 1
    print(f"check-api-docs: {len(seen)} public functions named in {DOC.name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
