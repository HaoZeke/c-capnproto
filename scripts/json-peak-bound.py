#!/usr/bin/env python3
"""Peak of one JSON encode, from the allocator and the input message.

Usage: json-peak-bound.py <driver> <develop-lib-dir> <tip-lib-dir>

The driver is json-time.c linked with json-peak-hooks.c and
json-peak-walk.c. The walker prints the schema and the pointer graph
before the peak counters arm. This script replays the encoder's
allocation order on that graph. Path capacity comes from the live
struct count and the doubling rule. Pointer addresses are membership
only.

A table grows by allocating the next generation and seating the live
entries into it, then freeing the old generation. Both generations are
live at that malloc. Each generation is two blocks. k is
cap * sizeof(void*). A key table's second block is

    cap * (1 + sizeof(size_t) + 3 * sizeof(uint32_t) + sizeof(void*))

which is 29*cap on LP64. Names and the path set omit own and gen, so
the second block is

    cap * (1 + sizeof(unsigned) + 2 * sizeof(uint32_t))

which is 13*cap. The flatten memo stores the tag only, so its second
block is cap bytes. The first struct stays one pointer on the encode
state. A second struct allocates cap 8. A later insert doubles when
the live count is already five eighths. A leave drops one live slot
and keeps the capacity. The reset frees the two blocks. struct oa
stays 88 bytes on LP64.

The bound is the largest snapshot of those blocks plus the document
buffer and the pretty piece arrays. A row passes when the tip's live
blocks equal that snapshot. The measured document length is compared
afterwards. It is not an input to the snapshot.
"""
import os
import subprocess
import sys
from collections import Counter
import pathlib


PTR = 8
SIZE = 8
U32 = 4
PLAIN_REST = 1 + 4 + 2 * U32
MEMO_REST = 1
KEY_REST = 1 + SIZE + 3 * U32 + PTR
NO_DISC = 0xFFFF
(
    VOID, BOOL, INT8, INT16, INT32, INT64,
    UINT8, UINT16, UINT32, UINT64, FLOAT32, FLOAT64,
    TEXT, DATA, LIST, ENUM, STRUCT,
) = range(17)
SIGNED = {INT8: 8, INT16: 16, INT32: 32, INT64: 64}
UNSIGNED = {UINT8, UINT16, UINT32, UINT64, ENUM}


def align(n, a):
    return (n + a - 1) & ~(a - 1)


def oa_bytes():
    """LP64 size of struct oa, field by field, in source order."""
    off = 0
    layout = (8,) * 10 + (4, 4)
    for sz in layout:
        off = align(off, 8 if sz == 8 else 4)
        off += sz
    return align(off, 8)


OA = oa_bytes()


def hold(cap):
    return (cap >> 1) + (cap >> 3)


def sb_cap(n, start=16):
    """sb_reserve in lib/capn-json-plain.inc: the first block is 256
    bytes for the root document buffer and 16 bytes for piece buffers,
    doubling until it holds n and the NUL."""
    if n <= 0:
        return 0
    need = n + 1
    cap = start
    while cap < need:
        cap *= 2
    return cap


class Table:
    """One open-addressing generation. rest_per is 13 or 29."""

    def __init__(self, world, rest_per, k_bytes=PTR):
        self.world = world
        self.rest_per = rest_per
        self.k_bytes = k_bytes
        self.cap = 0
        self.n = 0
        self.old = []

    def blocks(self):
        out = []
        if self.cap:
            out.append(self.k_bytes * self.cap)
            if self.rest_per:
                out.append(self.rest_per * self.cap)
        out.extend(self.old)
        return out

    def grow(self):
        ncap = 8 if self.cap == 0 else self.cap * 2
        if self.cap:
            self.old = [self.k_bytes * self.cap]
            if self.rest_per:
                self.old.append(self.rest_per * self.cap)
        self.cap = ncap
        self.world.consider()
        self.old = []

    def enter(self):
        if self.cap == 0 or self.n >= hold(self.cap):
            self.grow()
        self.n += 1


class Keys:
    """Key log. The first key stays in kone only while the table is empty."""

    def __init__(self, world):
        self.t = Table(world, KEY_REST)
        self.one = False
        self.log = 0
        self.gen = 0
        self.stack = []

    def flush(self):
        if not self.one:
            return
        self.one = False
        self.t.enter()

    def push(self, joins):
        frame = {"gen": self.gen, "log": self.log, "joins": joins, "own": 0}
        if joins:
            self.flush()
            frame["own"] = self.t.n
            self.gen = self.gen + 1
            self.log = 1
        else:
            self.log = 0
        self.stack.append(frame)

    def note(self):
        if not self.log:
            return
        if self.t.cap == 0 and not self.one:
            self.one = True
            return
        if self.one:
            self.flush()
        self.t.enter()

    def pop(self):
        frame = self.stack.pop()
        if frame["joins"]:
            self.one = False
            self.t.n = frame["own"]
        self.gen = frame["gen"]
        self.log = frame["log"]


class Memo:
    """Flatten-schema table. The first schema stays in flat_one.
    The second block is the tag array, one byte per slot."""

    def __init__(self, world):
        self.t = Table(world, MEMO_REST)
        self.one = None
        self.seen = set()
        self.painted = set()

    def see(self, sch):
        if sch in self.seen:
            return
        self.seen.add(sch)
        if self.one is None and self.t.cap == 0:
            self.one = sch
            return
        if self.one is not None:
            first = self.one
            self.one = None
            self.t.enter()
            self.seen.add(first)
        self.t.enter()

    def walk(self, msg, sch_id, parent, stack):
        sch = msg.schemas.get(sch_id)
        if sch is None or sch_id == parent or sch_id in stack or sch_id in self.painted:
            return
        self.see(sch_id)
        stack.add(sch_id)
        for f in sch.fields:
            if f is not None and f.flat and f.st:
                self.walk(msg, f.st, parent, stack)
        stack.remove(sch_id)
        self.painted.add(sch_id)


class Path:
    """Ancestor set. The first struct stays a pointer on the encode
    state. A second struct allocates the name-sized block at cap 8 and
    seats both. Capacity follows the live count: an insert doubles when
    the live count is already five eighths. A leave drops one live slot
    and keeps the capacity. Membership is the pointer from the input
    message. The slot hash is not replayed."""

    def __init__(self, world):
        self.t = Table(world, PLAIN_REST)
        self.one = None
        self.members = set()

    def blocks(self):
        return self.t.blocks()

    def has(self, data):
        return data is not None and (data == self.one or data in self.members)

    def push(self, data):
        if data is None:
            return 0
        if data == self.one or data in self.members:
            return 1
        if self.t.cap == 0 and self.one is None:
            self.one = data
            return 0
        if self.t.cap == 0:
            first = self.one
            self.one = None
            self.members.add(first)
            self.t.enter()
        self.members.add(data)
        self.t.enter()
        return 0

    def leave(self, data):
        if data is None:
            return
        if self.one == data:
            self.one = None
            return
        if data not in self.members or self.t.cap == 0:
            return
        self.members.remove(data)
        if self.t.n > 0:
            self.t.n -= 1


class World:
    def __init__(self, spaced, plain, nest):
        self.spaced = spaced
        self.plain = plain
        self.nest = nest
        self.names = Table(self, PLAIN_REST)
        self.keys = Keys(self)
        self.memo = Memo(self)
        self.path = Path(self)
        self.name_set = set()
        self.extras = []
        self.doc = 0
        self.doc_len = 0
        self.best = []
        self.best_sum = -1
        self.bad = False
        self.colon = 2 if spaced else 1
        self.comma = 2 if spaced else 1

    def add_doc(self, n):
        if n <= 0:
            return
        self.doc_len += n
        cap = sb_cap(self.doc_len, 256)
        if cap != self.doc:
            self.doc = cap
            self.consider()

    def blocks(self):
        out = []
        out.extend(self.names.blocks())
        out.extend(self.keys.t.blocks())
        out.extend(self.memo.t.blocks())
        out.extend(self.path.blocks())
        if self.doc:
            out.append(self.doc)
        out.extend(self.extras)
        return out

    def consider(self):
        blocks = self.blocks()
        total = sum(blocks)
        if total > self.best_sum:
            self.best_sum = total
            self.best = list(blocks)

    def alloc(self, sz):
        if sz <= 0:
            return 0
        self.extras.append(sz)
        self.consider()
        return sz

    def free(self, sz):
        if sz <= 0:
            return
        self.extras.remove(sz)

    def note_names(self, sch, sch_id):
        """Every entered struct is stored on the memo.
        The first kept name stays outside the name table.
        A second distinct name places that table. Flatten targets
        still enter through the walk."""
        ann = not self.plain
        kept = []
        for f in sch.fields:
            if f is None:
                continue
            if ann and f.flat:
                continue
            kept.append(f.name)
        self.memo.see(sch_id)
        if len(kept) < 2:
            return
        if self.names.n:
            self.names.n = 0
            self.name_set.clear()
        seen_one = False
        for name in kept:
            if name in self.name_set:
                continue
            if not seen_one:
                seen_one = True
                self.name_set.add(name)
                continue
            self.name_set.add(name)
            if not self.names.n:
                self.names.enter()
            self.names.enter()


class Schema:
    def __init__(self, name, nf):
        self.name = name
        self.fields = [None] * nf
        self.uc = 0
        self.has_disc = 0


class Field:
    def __init__(self):
        self.name = ""
        self.kind = 0
        self.flat = 0
        self.group = 0
        self.disc = NO_DISC
        self.st = None
        self.ek = -1
        self.est = None
        self.pre = ""


class Msg:
    def __init__(self):
        self.spaced = 0
        self.plain = 0
        self.nest = 64
        self.root_sch = 0
        self.root = 0
        self.schemas = {}
        self.num = {}
        self.txt = {}
        self.ptr = {}
        self.lst = {}
        self.elm = {}
        self.byt = {}
        self.which = {}


def parse_walk(text):
    msg = Msg()
    for line in text.splitlines():
        if not line.startswith("W "):
            continue
        p = line.split()
        tag = p[1]
        if tag == "META":
            msg.spaced = int(p[2])
            msg.plain = int(p[3])
            msg.nest = int(p[4])
            msg.root_sch = int(p[5], 16)
            msg.root = int(p[6], 16)
        elif tag == "SCH":
            sch = Schema(p[3], int(p[4]))
            sch.uc = int(p[7])
            sch.has_disc = int(p[9]) if len(p) > 9 else 0
            msg.schemas[int(p[2], 16)] = sch
        elif tag == "FLD":
            sch = msg.schemas[int(p[2], 16)]
            f = Field()
            f.name = p[4]
            f.kind = int(p[5])
            f.flat = int(p[7])
            f.group = int(p[8])
            f.disc = int(p[9])
            st = int(p[10], 16)
            f.st = st or None
            f.ek = int(p[11])
            est = int(p[12], 16)
            f.est = est or None
            f.pre = "" if p[13] == "-" else p[13]
            sch.fields[int(p[3])] = f
        elif tag == "WH":
            msg.which[(int(p[2], 16), int(p[3], 16))] = int(p[4])
        elif tag == "NUM":
            msg.num[(int(p[2], 16), int(p[3], 16), int(p[4]))] = int(p[5])
        elif tag == "TXT":
            msg.txt[(int(p[2], 16), int(p[3], 16), int(p[4]))] = (
                int(p[5]), int(p[6]))
        elif tag == "PTR":
            msg.ptr[(int(p[2], 16), int(p[3], 16), int(p[4]))] = int(p[5], 16)
        elif tag == "LST":
            msg.lst[(int(p[2], 16), int(p[3], 16), int(p[4]))] = (
                int(p[5]), int(p[6]), int(p[7], 16))
        elif tag == "ELM":
            key = (int(p[2], 16), int(p[3], 16), int(p[4]))
            msg.elm.setdefault(key, []).append(int(p[6], 16))
        elif tag == "BYT":
            msg.byt[(int(p[2], 16), int(p[3], 16), int(p[4]))] = (
                int(p[5]), int(p[6]))
    return msg


def scalar_text(kind, bits):
    if kind == BOOL:
        return "true" if bits else "false"
    if kind in SIGNED:
        width = SIGNED[kind]
        if bits >= 1 << (width - 1):
            bits -= 1 << width
        return str(bits)
    if kind in UNSIGNED:
        return str(bits)
    return "0"


def key_len(prefix, name):
    extra = 0
    if prefix:
        extra = len(prefix)
    return 2 + extra + len(name)


class Piece:
    def __init__(self, n, multi, cap):
        self.n = n
        self.multi = multi
        self.cap = cap


def join_len(pieces, child_multi, indent, has_prefix):
    n = len(pieces)
    maxc = max((p.n for p in pieces), default=0)
    brk = n > 1 and (child_multi or maxc > 50)
    padn = (indent + 1) * 2
    if padn < 0:
        padn = 0
    total = 1
    for i, p in enumerate(pieces):
        if brk and i == 0:
            total += 1
            if has_prefix:
                total += padn
        elif i != 0:
            total += 2
            if brk:
                total += padn
        total += p.n
    if brk:
        total += 1
    total += 1
    multi = brk or child_multi
    return total, multi


def fields_of(msg, sch_id, data):
    sch = msg.schemas[sch_id]
    which = msg.which.get((data, sch_id), -1)
    out = []
    arms = []
    for i, f in enumerate(sch.fields):
        if f is None:
            continue
        if f.disc == NO_DISC:
            out.append((i, f))
        else:
            arms.append((i, f))
    if which >= 0:
        for i, f in arms:
            if f.disc == which:
                out.append((i, f))
    return out


def plan_fields(msg, sch_id, data, rem, prefix):
    """Piece count for one object, including flattened children."""
    items = []
    if sch_id not in msg.schemas or data == 0:
        return items
    for fi, f in fields_of(msg, sch_id, data):
        pre = prefix + f.pre
        if f.flat and f.group and f.st:
            if msg.plain:
                items.append((sch_id, data, fi, f, pre))
            else:
                items.extend(plan_fields(msg, f.st, data, rem, pre))
            continue
        if f.flat and f.kind == STRUCT and f.st and not msg.plain:
            child = msg.ptr.get((data, sch_id, fi), 0)
            if child and rem > 0:
                items.extend(plan_fields(msg, f.st, child, rem - 1, pre))
            continue
        if f.kind in (STRUCT, LIST, TEXT, DATA) and not f.group:
            if f.kind == TEXT and (data, sch_id, fi) not in msg.txt:
                continue
            if f.kind == DATA and (data, sch_id, fi) not in msg.lst:
                continue
            if f.kind in (STRUCT, LIST):
                child = msg.ptr.get((data, sch_id, fi), 0)
                if not child or rem <= 0:
                    continue
        if f.kind in (VOID,):
            continue
        items.append((sch_id, data, fi, f, pre))
    return items


def joins(msg, sch_id):
    if msg.plain:
        return False
    sch = msg.schemas[sch_id]
    for f in sch.fields:
        if f is not None and f.flat and f.st is not None and f.kind == STRUCT:
            return True
    return False


def emit_scalar(w, kind, bits, dest):
    text = scalar_text(kind, bits)
    if dest is None:
        cap = w.alloc(sb_cap(len(text)))
        return Piece(len(text), False, cap)
    dest(len(text))
    return None


def emit_text(w, length, extra, dest):
    n = length + extra + 2
    if dest is None:
        cap = w.alloc(sb_cap(n))
        return Piece(n, False, cap)
    dest(n)
    return None


def emit_bytes(w, count, digits, dest):
    if count <= 0:
        n = 2
    else:
        n = 2 + digits + (count - 1) * w.comma
    if dest is None:
        cap = w.alloc(sb_cap(n))
        return Piece(n, False, cap)
    dest(n)
    return None


def emit_struct(w, msg, sch_id, data, rem, dest, indent, has_prefix, top, root=False):
    """Encode one struct. dest is add_doc for compact, None for pretty."""
    if w.bad or data == 0 or sch_id not in msg.schemas:
        return None
    if top and w.path.has(data):
        w.bad = True
        if dest is not None:
            dest(2)
        return None
    if dest is not None:
        return emit_compact(w, msg, sch_id, data, rem, dest, top)
    return emit_pretty(w, msg, sch_id, data, rem, indent, has_prefix, top, root)


def emit_compact(w, msg, sch_id, data, rem, dest, top):
    if top:
        w.keys.push(joins(msg, sch_id))
    # The name table is built before the opening brace.
    w.note_names(msg.schemas[sch_id], sch_id)
    if top:
        dest(1)
    compact_fields(w, msg, sch_id, data, rem, dest, top, True, "", True)
    if top:
        dest(1)
        w.keys.pop()
    return None


def compact_fields(w, msg, sch_id, data, rem, dest, push_path, first, prefix,
                   skip_names=False):
    if w.bad:
        return first
    if not skip_names:
        w.note_names(msg.schemas[sch_id], sch_id)
    pushed = False
    if push_path and w.path.one != data and data not in w.path.members:
        if w.path.push(data) > 0:
            w.bad = True
            return first
        pushed = True
    for fi, f in fields_of(msg, sch_id, data):
        if w.bad:
            break
        first = emit_compact_field(
            w, msg, sch_id, data, fi, f, rem, dest, first, prefix)
    if pushed:
        w.path.leave(data)
    return first


def emit_compact_field(w, msg, sch_id, data, fi, f, rem, dest, first, prefix):
    pre = prefix + f.pre
    if f.flat and f.group and f.st and not msg.plain:
        w.memo.walk(msg, f.st, sch_id, set())
        return compact_fields(w, msg, f.st, data, rem, dest, False, first, pre)
    if f.flat and f.kind == STRUCT and f.st and not msg.plain:
        child = msg.ptr.get((data, sch_id, fi), 0)
        if not child or rem <= 0:
            return first
        w.memo.walk(msg, f.st, sch_id, set())
        return compact_fields(
            w, msg, f.st, child, rem - 1, dest, True, first, pre)
    if f.group and f.kind == STRUCT and f.st:
        if not first:
            dest(w.comma)
        w.keys.note()
        dest(key_len(pre, f.name))
        dest(w.colon)
        emit_compact(w, msg, f.st, data, rem, dest, True)
        return False
    if f.kind in (STRUCT, LIST, TEXT, DATA) and not (f.kind == TEXT or f.kind == DATA):
        child = msg.ptr.get((data, sch_id, fi), 0)
        if not child or rem <= 0:
            return first
    if f.kind == TEXT and (data, sch_id, fi) not in msg.txt:
        return first
    if f.kind == DATA and (data, sch_id, fi) not in msg.lst:
        return first
    if f.kind == VOID:
        return first
    if not first:
        dest(w.comma)
    w.keys.note()
    dest(key_len(pre, f.name))
    dest(w.colon)
    write_value(w, msg, sch_id, data, fi, f, rem, dest, 0, 1)
    return False


def write_value(w, msg, sch_id, data, fi, f, rem, dest, indent, has_prefix):
    if f.kind == TEXT:
        length, extra = msg.txt[(data, sch_id, fi)]
        return emit_text(w, length, extra, dest)
    if f.kind == DATA:
        count, digits = msg.byt.get((data, sch_id, fi), (0, 0))
        return emit_bytes(w, count, digits, dest)
    if f.kind == LIST:
        return emit_list(w, msg, sch_id, data, fi, f, rem, dest, indent, has_prefix)
    if f.kind == STRUCT and f.st:
        child = data if f.group else msg.ptr.get((data, sch_id, fi), 0)
        child_rem = rem if f.group else rem - 1
        return emit_struct(w, msg, f.st, child, child_rem, dest, indent, has_prefix, True)
    bits = msg.num.get((data, sch_id, fi), 0)
    return emit_scalar(w, f.kind, bits, dest)


def emit_list(w, msg, sch_id, data, fi, f, rem, dest, indent, has_prefix):
    info = msg.lst.get((data, sch_id, fi))
    if info is None:
        if dest is None:
            cap = w.alloc(sb_cap(2))
            return Piece(2, False, cap)
        dest(2)
        return None
    count, ek, est = info
    if ek == STRUCT and est:
        elems = msg.elm.get((data, sch_id, fi), [])
        if dest is not None:
            dest(1)
            for i, child in enumerate(elems):
                if w.bad:
                    break
                if i:
                    dest(w.comma)
                if rem - 1 <= 0:
                    break
                emit_struct(w, msg, est, child, rem - 2, dest, 0, 0, True)
            dest(1)
            return None
        n = len(elems)
        arr = w.alloc(n * 16) if n else 0
        pieces = []
        child_multi = False
        sub = indent + (n > 1)
        for child in elems:
            if w.bad:
                break
            if rem - 1 <= 0:
                break
            piece = emit_struct(w, msg, est, child, rem - 2, None, sub, 0, True)
            if piece is None:
                break
            pieces.append(piece)
            child_multi = child_multi or piece.multi
        total, multi = join_len(pieces, child_multi, indent, has_prefix)
        cap = w.alloc(sb_cap(total))
        for p in pieces:
            w.free(p.cap)
        w.free(arr)
        return Piece(total, multi, cap)
    count_b, digits = msg.byt.get((data, sch_id, fi), (count, count))
    return emit_bytes(w, count_b, digits, dest)


def count_flatten(w, msg, sch_id, data):
    """json_count_one calls flatten_cycles for a set pointer flatten
    and returns before json_pretty_struct allocates its piece array.
    That calloc is lib/capn-dyn.c's elems allocation, one struct piece
    per counted field. The flatten memo therefore reaches its peak,
    and frees the previous generation, before a one-field array of
    16 bytes exists. A group flatten is walked here for the same
    reason. A null pointer is not a flatten target."""
    sch = msg.schemas.get(sch_id)
    if sch is None or msg.plain or data == 0:
        return
    for fi, f in enumerate(sch.fields):
        if f is None or not f.flat or not f.st:
            continue
        if f.group:
            w.memo.walk(msg, f.st, sch_id, set())
            continue
        if f.kind != STRUCT:
            continue
        child = msg.ptr.get((data, sch_id, fi), 0)
        if child:
            w.memo.walk(msg, f.st, sch_id, set())


def emit_pretty(w, msg, sch_id, data, rem, indent, has_prefix, top, root=False):
    pushed = False
    if top and not w.path.has(data):
        if w.path.push(data) > 0:
            w.bad = True
            return None
        pushed = True
    count_flatten(w, msg, sch_id, data)
    items = plan_fields(msg, sch_id, data, rem, "")
    n = len(items)
    w.keys.push(joins(msg, sch_id))
    # The piece array is allocated after the count returns. It is not
    # live while the flatten memo holds both generations.
    arr = w.alloc(n * 16) if n else 0
    pieces, child_multi = pretty_fill(
        w, msg, sch_id, data, rem, indent + (n > 1), "")
    w.keys.pop()
    if w.bad:
        for p in pieces:
            w.free(p.cap)
        w.free(arr)
        if pushed:
            w.path.leave(data)
        return None
    total, multi = join_len(pieces, child_multi, indent, has_prefix)
    cap = w.alloc(sb_cap(total, 256 if root else 16))
    for p in pieces:
        w.free(p.cap)
    w.free(arr)
    if pushed:
        w.path.leave(data)
    return Piece(total, multi, cap)


def pretty_fill(w, msg, sch_id, data, rem, sub, prefix):
    w.note_names(msg.schemas[sch_id], sch_id)
    pieces = []
    child_multi = False
    for fi, f in fields_of(msg, sch_id, data):
        if w.bad:
            break
        got = pretty_field(w, msg, sch_id, data, fi, f, rem, sub, prefix)
        if got is None:
            continue
        for piece in got:
            pieces.append(piece)
            child_multi = child_multi or piece.multi
    return pieces, child_multi


def seal(w, prefix, name, val):
    n = key_len(prefix, name) + w.colon + val.n
    cap = w.alloc(sb_cap(n))
    w.free(val.cap)
    w.keys.note()
    return Piece(n, val.multi, cap)


def pretty_field(w, msg, sch_id, data, fi, f, rem, sub, prefix):
    pre = prefix + f.pre
    if f.flat and f.group and f.st and not msg.plain:
        w.memo.walk(msg, f.st, sch_id, set())
        pieces, _ = pretty_fill(w, msg, f.st, data, rem, sub, pre)
        return pieces
    if f.flat and f.kind == STRUCT and f.st and not msg.plain:
        child = msg.ptr.get((data, sch_id, fi), 0)
        if not child or rem <= 0:
            return None
        w.memo.walk(msg, f.st, sch_id, set())
        pieces, _ = pretty_fill(w, msg, f.st, child, rem - 1, sub, pre)
        return pieces
    if f.group and f.kind == STRUCT and f.st:
        val = emit_pretty(w, msg, f.st, data, rem, sub, 1, True)
        if val is None:
            return None
        return [seal(w, pre, f.name, val)]
    if f.kind in (STRUCT, LIST) and not f.group:
        child = msg.ptr.get((data, sch_id, fi), 0)
        if not child or rem <= 0:
            return None
    if f.kind == TEXT and (data, sch_id, fi) not in msg.txt:
        return None
    if f.kind == DATA and (data, sch_id, fi) not in msg.lst:
        return None
    if f.kind == VOID:
        return None
    val = write_value(w, msg, sch_id, data, fi, f, rem, None, sub, 1)
    if val is None:
        return None
    return [seal(w, pre, f.name, val)]


def predict(text):
    msg = parse_walk(text)
    if msg.root == 0 or msg.root_sch == 0:
        raise SystemExit("walker produced no root")
    w = World(msg.spaced, msg.plain, msg.nest)
    if msg.spaced:
        piece = emit_struct(
            w, msg, msg.root_sch, msg.root, msg.nest, None, 0, 0, True, True)
        length = 0 if w.bad or piece is None else piece.n
    else:
        emit_struct(
            w, msg, msg.root_sch, msg.root, msg.nest, w.add_doc, 0, 0, True)
        length = 0 if w.bad else w.doc_len
    return w.best, length, w.bad, msg.nest


def oracle_prefixed_cdag_throws():
    """The shipped 1.4.0 row for a prefixed flatten back-edge."""
    path = pathlib.Path(__file__).resolve().parents[1] / "tests" / "cpp14-oracle.out"
    for line in path.read_text(encoding="utf-8").splitlines():
        if (
            line.startswith("prefixed-cdag THROW")
            and "cyclic JSON flattening detected" in line
        ):
            return True
    return False


def drop_hold(text):
    """Bytes of the flatten memo and the path table while flatten_cycles
    walks a set pointer. Table.grow keeps both generations until
    consider returns, which is oa_blk_alloc's malloc of the new
    generation before the old one is freed. The root stays in
    path_one, so the path table stays empty on this walk."""
    msg = parse_walk(text)
    if msg.root == 0 or msg.root_sch == 0:
        raise SystemExit("walker produced no root")
    w = World(msg.spaced, msg.plain, msg.nest)
    peak = [0]

    def consider():
        live = sum(w.memo.t.blocks()) + sum(w.path.blocks())
        if live > peak[0]:
            peak[0] = live
        World.consider(w)

    w.consider = consider
    count_flatten(w, msg, msg.root_sch, msg.root)
    return peak[0]


ROWS = [
    ("chain", "2000", "0"),
    ("chain", "2000", "1"),
    ("fork", "2500", "0"),
    ("fork", "2500", "1"),
    ("segs", "600", "0"),
    ("segs", "600", "1"),
    ("gouter", "70", "0"),
    ("gouter", "70", "1"),
    ("box2", "70", "0"),
    ("box2", "70", "1"),
    ("nodek", "70", "0"),
    ("nodek", "70", "1"),
    ("gnest", "70", "0"),
    ("gnest", "70", "1"),
    ("fork", "70", "0"),
    ("fork", "70", "1"),
    ("link", "70", "0"),
    ("link", "70", "1"),
    ("wide", "0", "0"),
    ("wide", "0", "1"),
    ("diamond", "10", "0"),
    ("diamond", "10", "1"),
    ("fan", "100", "0"),
    ("fan", "100", "1"),
    ("flatnull", "1", "0"),
    ("flatnull", "1", "1"),
    ("flathvy", "16", "0"),
    ("flathvy", "16", "1"),
    ("flatdag", "8", "0"),
    ("flatdag", "8", "1"),
    ("types", "2048", "0"),
    ("types", "2048", "1"),
    ("layer", "30", "0"),
    ("layer", "30", "2"),
    ("wlist", "64", "0"),
    ("wlist", "64", "2"),
    ("wroot", "2048", "0"),
    ("fdag", "24", "0"),
    ("pdag", "4", "0"),
    ("pdag", "8", "0"),
    ("pdag", "12", "0"),
    ("star", "2048", "0"),
    ("star", "2048", "2"),
    ("wide65", "65", "0"),
    ("wide65", "65", "1"),
    ("twodag", "24", "0"),
    ("twodag", "24", "1"),
    ("jnest", "64", "0"),
    ("jnest", "64", "1"),
    ("kclose", "12", "0"),
    ("kclose", "12", "1"),
    ("kwide", "12", "0"),
    ("kwide", "12", "1"),
    ("kwide", "24", "0"),
    ("kwide", "24", "1"),
    ("kwide", "32", "0"),
    ("kwide", "32", "1"),
    ("kwide", "64", "0"),
    ("kwide", "64", "1"),
    # cdag builds a flatten back-edge. The driver prints CYCLE 1.
    # prefixed-cdag in tests/cpp14-oracle.out is the 1.4.0 THROW for
    # that class. The tip drops the document. The ceiling is the
    # develop peak plus the flatten memo and the path table of that
    # walk. ldag is the same schema with the last layer's flatten
    # edges removed, so the model comparison still applies.
    ("cdag", "24", "0"),
    ("cdag", "24", "1"),
    ("ldag", "24", "0"),
    ("ldag", "24", "1"),
    ("kforest", "1000", "0"),
    ("kforest", "1000", "1"),
    ("kforest", "1000", "0", "200"),
    ("kforest", "1000", "1", "200"),
    ("kforest", "1000", "0", "1000"),
    ("kforest", "1000", "1", "1000"),
    ("kwide", "64", "0", "200"),
    ("kwide", "64", "1", "200"),
    ("kwide", "64", "0", "1000"),
    ("kwide", "64", "1", "1000"),
]


def path_insert_bound(n_insert):
    """Largest path-set snapshot after n_insert table inserts.
    Both generations are live at a grow. The first struct of a walk
    is one of these inserts once a second struct promotes it."""
    best = [0]

    class Box:
        def consider(self):
            best[0] = max(best[0], sum(table.blocks()))

    box = Box()
    table = Table(box, PLAIN_REST)
    for _ in range(n_insert):
        table.enter()
    return best[0]


def self_check():
    if PLAIN_REST != 13 or KEY_REST != 29:
        raise SystemExit("rest formula drifted from oa_blk_alloc")
    if OA != 88:
        raise SystemExit("struct oa size drifted: %d" % OA)
    w = World(0, 0, 64)
    memo = Table(w, MEMO_REST)
    for _ in range(2):
        memo.enter()
    if sorted(x for x in memo.blocks() if x) != [8, 64]:
        raise SystemExit("memo cap 8 blocks drifted")
    plain = Table(w, PLAIN_REST)
    for _ in range(2):
        plain.enter()
    if sorted(x for x in plain.blocks() if x) != [64, 104]:
        raise SystemExit("plain cap 8 blocks drifted")
    key = Table(w, KEY_REST)
    for _ in range(2):
        key.enter()
    if sorted(x for x in key.blocks() if x) != [64, 232]:
        raise SystemExit("key cap 8 blocks drifted")
    grown = Table(w, KEY_REST)
    for _ in range(41):
        grown.enter()
    if grown.cap != 128 or grown.n != 41:
        raise SystemExit("five-eighths grow drifted")
    if hold(64) != 40 or hold(8) != 5:
        raise SystemExit("hold drifted")
    if path_insert_bound(2) != 8 * 8 + 13 * 8:
        raise SystemExit("path cap 8 blocks drifted: %d" % path_insert_bound(2))
    if path_insert_bound(64) != 8 * 64 + 13 * 64 + 8 * 128 + 13 * 128:
        raise SystemExit("path 64 bound drifted: %d" % path_insert_bound(64))
    leaf = Schema("L", 1)
    one = Field()
    one.name = "k"
    leaf.fields[0] = one
    w.note_names(leaf, 1)
    if w.memo.one != 1 or w.memo.t.cap:
        raise SystemExit("one-field struct missed the memo")
    # Two types on each of 24 layers, and the parent is not stored.
    # The 41st insert grows the memo from 64 to 128. Both generations
    # are live at that malloc: 512 + 64 + 1024 + 128.
    memo = Table(w, MEMO_REST)
    best = [0]

    def consider():
        best[0] = max(best[0], sum(memo.blocks()))

    w.consider = consider
    for _ in range(47):
        memo.enter()
    if best[0] != 8 * 128 + 128 + 8 * 64 + 64:
        raise SystemExit("flatten memo 47 drifted: %d" % best[0])


def run(driver, lib, spec):
    env = os.environ.copy()
    env["LD_LIBRARY_PATH"] = lib
    env.pop("LD_PRELOAD", None)
    env.pop("TSAN_OPTIONS", None)
    proc = subprocess.run(
        [driver, *spec],
        env=env,
        capture_output=True,
        text=True,
        timeout=300,
    )
    alloc = peak = over = None
    live = []
    doclen = None
    doc = None
    cycle = 0
    for line in proc.stdout.splitlines():
        if line.startswith("ALLOC "):
            alloc = int(line.split()[1])
        elif line.startswith("PEAK "):
            peak = int(line.split()[1])
        elif line.startswith("LIVE"):
            live = [int(x) for x in line.split()[1:]]
        elif line.startswith("OVER "):
            over = int(line.split()[1])
        elif line.startswith("DOC "):
            doc = line
            doclen = int(line.split()[1])
        elif line.startswith("CYCLE "):
            cycle = int(line.split()[1])
    if alloc is None or peak is None or over is None or proc.returncode not in (0, 2):
        raise SystemExit(
            "peak driver failed %s %s exit %s\n%s\n%s"
            % (spec, lib, proc.returncode, proc.stdout[-2000:], proc.stderr[-2000:])
        )
    return alloc, peak, live, over, doc, doclen, proc.stdout, cycle


def main(argv):
    self_check()
    if len(argv) == 3 and argv[1] == "--path":
        print(path_insert_bound(int(argv[2])))
        return 0
    if len(argv) == 3 and argv[1] == "--text":
        blocks, length, bad, nest = predict(open(argv[2]).read())
        print("nest", nest, "len", length, "bad", int(bad))
        print("BLOCKS", " ".join(str(x) for x in sorted(blocks)))
        print("SUM", sum(blocks))
        return 0
    if len(argv) != 4:
        raise SystemExit(
            "usage: json-peak-bound.py <driver> <develop-lib-dir> <tip-lib-dir>"
        )
    driver, base, tip = argv[1], argv[2], argv[3]
    cycle_class = oracle_prefixed_cdag_throws()
    failed = False
    for row in ROWS:
        spec = tuple(row)
        b_alloc, b_peak, b_live, b_over, b_doc, b_len, _b_out, b_cycle = run(
            driver, base, spec)
        t_alloc, t_peak, t_live, t_over, t_doc, t_len, t_out, t_cycle = run(
            driver, tip, spec)
        # The drop follows CYCLE 1 and the prefixed-cdag oracle row.
        # The shape name is not the key. The ceiling is the develop
        # peak plus the flatten memo and the path table.
        if t_cycle == 1 and b_cycle == 1 and cycle_class:
            def le(line):
                parts = (line or "").split()
                if len(parts) < 4:
                    return None
                return int(parts[1]), int(parts[3])

            b_le = le(b_doc)
            t_le = le(t_doc)
            over = b_over or t_over
            sums = sum(t_live) == t_peak and sum(b_live) == b_peak
            hold = drop_hold(t_out)
            ceiling = b_peak + hold
            ok = (
                b_le is not None and t_le is not None
                and t_le[0] == 0 and t_le[1] == 1
                and b_le[0] > 0 and b_le[1] == 0
                and not over and sums
                and t_peak <= ceiling
            )
            nest = 64
            if not ok:
                failed = True
            print(
                "%s %s %s nest %s dev %d %d tip %d %d %s"
                % (
                    row[0], row[1], row[2], nest,
                    b_alloc, b_peak, t_alloc, t_peak,
                    "OK" if ok else "FAIL",
                ),
                flush=True,
            )
            print("HOLD", hold, "CEIL", ceiling)
            if ok:
                print("DROP-PATH tip", t_doc, "develop", b_doc)
            else:
                print("DROP MISMATCH develop", b_doc)
                print("DROP MISMATCH tip", t_doc)
                if over:
                    print("OVER develop %d tip %d" % (b_over, t_over))
                if t_peak > ceiling:
                    print("CEILING tip %d ceil %d" % (t_peak, ceiling))
            continue
        pred, length, bad, nest = predict(t_out)
        doc_ok = b_doc == t_doc
        over = b_over or t_over
        same = Counter(t_live) == Counter(pred)
        sums = sum(t_live) == t_peak and sum(b_live) == b_peak
        length_ok = length == t_len
        ok = same and doc_ok and not over and sums and length_ok and t_len == b_len
        if not ok:
            failed = True
        print(
            "%s %s %s nest %s dev %d %d tip %d %d %s"
            % (
                row[0], row[1], row[2], nest,
                b_alloc, b_peak, t_alloc, t_peak,
                "OK" if ok else "FAIL",
            ),
            flush=True,
        )
        if not ok:
            if not same:
                got = Counter(t_live)
                want = Counter(pred)
                print("TIP ONLY " + " ".join(
                    "%dx%d" % (n, sz) for sz, n in sorted((got - want).items())
                ))
                print("MODEL ONLY " + " ".join(
                    "%dx%d" % (n, sz) for sz, n in sorted((want - got).items())
                ))
            if not length_ok:
                print("LEN model %d measured %d bad %d" % (length, t_len, int(bad)))
            if not doc_ok:
                print("DOC develop", b_doc)
                print("DOC tip", t_doc)
            if over:
                print("OVER develop %d tip %d" % (b_over, t_over))
            if not sums:
                print("SUM live %d peak %d develop live %d peak %d" % (
                    sum(t_live), t_peak, sum(b_live), b_peak))
    print("RESULT", "FAIL" if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
